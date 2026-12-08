#include "database.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>
#include <mutex>
#include <sstream>

#include "parser.h"
#include "planner.h"

namespace tq {

namespace {

std::mutex registryMutex;
std::map<std::string, std::weak_ptr<Storage>>& registry() {
    static std::map<std::string, std::weak_ptr<Storage>> r;
    return r;
}

std::string quoteIdent(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

struct Timer {
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    [[nodiscard]] double ms() const { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
};

std::vector<Value> indexValues(const IndexInfo& ix, const Row& rec) {
    std::vector<Value> v;
    v.reserve(ix.columns.size() + 1);
    for (int c : ix.columns) v.push_back(rec[static_cast<std::size_t>(c)]);
    return v;
}

Bytes indexKey(const IndexInfo& ix, const Row& rec, std::int64_t rowid) {
    auto v = indexValues(ix, rec);
    v.push_back(Value::integer(rowid));
    return encodeRecord(v);
}

std::string uniqueMessage(const TableInfo& t, const IndexInfo* ix) {
    std::string cols;
    if (ix == nullptr) {
        cols = t.name + "." + (t.rowidAlias >= 0 ? t.columns[static_cast<std::size_t>(t.rowidAlias)].name : std::string("rowid"));
    } else {
        for (std::size_t i = 0; i < ix->columns.size(); ++i)
            cols += (i > 0 ? ", " : "") + t.name + "." + t.columns[static_cast<std::size_t>(ix->columns[i])].name;
    }
    return "UNIQUE constraint failed: " + cols;
}

enum class Conflict { Abort, Replace, Ignore };

class Writer {
public:
    Writer(Txn& txn, Catalog& cat) : txn_(txn), cat_(cat) {}

    void deleteRow(const TableInfo& t, std::int64_t rowid) {
        BTree table(txn_, t.root, TreeKind::Table);
        const auto payload = table.find(rowid);
        if (!payload) return;
        const auto rec = decodeRecord(*payload);
        for (const auto& ix : t.indexes) BTree(txn_, ix->root, TreeKind::Index).eraseKey(indexKey(*ix, rec, rowid));
        table.erase(rowid);
    }

    // Returns false when the row was skipped (OR IGNORE).
    bool writeRow(const TableInfo& t, std::int64_t rowid, Row rec, Conflict mode, std::optional<std::int64_t> replacing) {
        if (rec.size() < t.columns.size()) rec.resize(t.columns.size());
        for (std::size_t i = 0; i < t.columns.size(); ++i) {
            if (t.columns[i].notNull && rec[i].isNull() && static_cast<int>(i) != t.rowidAlias) {
                if (mode == Conflict::Ignore) return false;
                throw ExecError("NOT NULL constraint failed: " + t.name + "." + t.columns[i].name);
            }
        }
        BTree table(txn_, t.root, TreeKind::Table);
        if (!replacing || *replacing != rowid) {
            if (table.find(rowid)) {
                if (mode == Conflict::Ignore) return false;
                if (mode == Conflict::Abort) throw ExecError(uniqueMessage(t, nullptr));
                deleteRow(t, rowid);
            }
        }
        for (const auto& ix : t.indexes) {
            if (!ix->unique) continue;
            auto vals = indexValues(*ix, rec);
            if (std::any_of(vals.begin(), vals.end(), [](const Value& v) { return v.isNull(); })) continue;
            const auto prefix = encodeRecord(vals);
            Cursor c(txn_, ix->root, TreeKind::Index);
            c.seekKey(prefix);
            std::vector<std::int64_t> clash;
            while (c.valid()) {
                const auto key = c.key();
                if (compareRecords(key, prefix, vals.size()) != 0) break;
                const auto other = decodeRecord(key).back().asInt();
                if (other != rowid && (!replacing || other != *replacing)) clash.push_back(other);
                c.next();
            }
            if (clash.empty()) continue;
            if (mode == Conflict::Ignore) return false;
            if (mode == Conflict::Abort) throw ExecError(uniqueMessage(t, ix.get()));
            for (auto r : clash) deleteRow(t, r);
        }
        table.insert(rowid, encodeRecord(rec), true);
        for (const auto& ix : t.indexes) BTree(txn_, ix->root, TreeKind::Index).insertKey(indexKey(*ix, rec, rowid));
        return true;
    }

    std::int64_t nextRowid(const TableInfo& t) {
        const auto max = BTree(txn_, t.root, TreeKind::Table).maxRowid();
        if (!max) return 1;
        if (*max == INT64_MAX) throw ExecError("database or disk is full (rowid space exhausted)");
        return *max + 1;
    }

    void populateIndex(const TableInfo& t, const IndexInfo& ix) {
        BTree tree(txn_, ix.root, TreeKind::Index);
        Cursor c(txn_, t.root, TreeKind::Table);
        for (c.first(); c.valid(); c.next()) {
            auto rec = decodeRecord(c.payload());
            rec.resize(t.columns.size());
            if (t.rowidAlias >= 0) rec[static_cast<std::size_t>(t.rowidAlias)] = Value::integer(c.rowid());
            if (ix.unique) {
                auto vals = indexValues(ix, rec);
                if (std::none_of(vals.begin(), vals.end(), [](const Value& v) { return v.isNull(); }) &&
                    tree.containsPrefix(encodeRecord(vals)))
                    throw ExecError(uniqueMessage(t, &ix));
            }
            tree.insertKey(indexKey(ix, rec, c.rowid()));
        }
    }

private:
    Txn& txn_;
    Catalog& cat_;
};

std::string typeForAffinity(int a) {
    switch (a) {
        case static_cast<int>(Affinity::Integer): return "INT";
        case static_cast<int>(Affinity::Real): return "REAL";
        case static_cast<int>(Affinity::Text): return "TEXT";
        case static_cast<int>(Affinity::Numeric): return "NUM";
        default: return "";
    }
}

}  // namespace

std::unique_ptr<Database> Database::open(const std::string& path, Vfs& vfs) {
    std::shared_ptr<Storage> storage;
    {
        std::lock_guard lock(registryMutex);
        std::string key = path;
        if (dynamic_cast<OsVfs*>(&vfs) != nullptr) {
            std::error_code ec;
            const auto canon = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
            if (!ec) key = canon.string();
        } else {
            key = "mem:" + std::to_string(reinterpret_cast<std::uintptr_t>(&vfs)) + ":" + path;
        }
        auto& slot = registry()[key];
        storage = slot.lock();
        if (!storage) {
            storage = std::make_shared<Storage>(vfs, path);
            slot = storage;
        }
    }
    Txn::initialise(*storage);
    return std::unique_ptr<Database>(new Database(std::move(storage)));
}

void Database::dropSharedStorage() {
    std::lock_guard lock(registryMutex);
    for (auto it = registry().begin(); it != registry().end();) {
        if (it->second.expired())
            it = registry().erase(it);
        else
            ++it;
    }
}

Database::Database(std::shared_ptr<Storage> storage) : storage_(std::move(storage)) {}

Database::~Database() {
    txn_.reset();
}

std::vector<Result> Database::executeScript(std::string_view script) {
    std::vector<Result> out;
    for (const auto& stmt : splitStatements(script)) out.push_back(execute(stmt));
    return out;
}

Result Database::execute(std::string_view sql) {
    interrupt_.store(false);
    const Statement st = parseStatement(sql);
    return run(st);
}

void Database::writeStatement(const std::function<void(Txn&)>& body) {
    if (txn_) {
        auto sp = txn_->savepoint();
        try {
            catalog_.load(*txn_);
            body(*txn_);
        } catch (...) {
            txn_->restore(sp);
            catalog_ = Catalog();  // the schema may have been modified by the failed statement
            throw;
        }
        return;
    }
    Txn t(*storage_, true);
    try {
        catalog_.load(t);
        body(t);
        t.commit();
    } catch (...) {
        t.rollback();
        catalog_ = Catalog();
        throw;
    }
}

Result Database::run(const Statement& st) {
    Timer timer;
    Result r;
    switch (st.kind) {
        case StmtKind::Begin: {
            if (txn_) throw ExecError("cannot start a transaction within a transaction");
            txn_ = std::make_unique<Txn>(*storage_, true);
            r.kind = Result::Kind::Transaction;
            r.message = "Transaction started";
            r.ms = timer.ms();
            return r;
        }
        case StmtKind::Commit: {
            if (!txn_) throw ExecError("cannot commit - no transaction is active");
            auto t = std::move(txn_);
            t->commit();
            r.kind = Result::Kind::Transaction;
            r.message = "Committed";
            r.ms = timer.ms();
            return r;
        }
        case StmtKind::Rollback: {
            if (!txn_) throw ExecError("cannot rollback - no transaction is active");
            txn_->rollback();
            txn_.reset();
            catalog_ = Catalog();
            r.kind = Result::Kind::Transaction;
            r.message = "Rolled back";
            r.ms = timer.ms();
            return r;
        }
        case StmtKind::Checkpoint: {
            if (txn_) throw ExecError("cannot checkpoint inside a transaction");
            const bool ok = storage_->checkpoint();
            r.kind = Result::Kind::Other;
            r.message = ok ? "Checkpoint complete: the WAL was copied into the database file" : "Checkpoint skipped: readers are active";
            r.ms = timer.ms();
            return r;
        }
        case StmtKind::Select: {
            std::unique_ptr<Txn> own;
            Txn* t = txn_.get();
            if (t == nullptr) {
                own = std::make_unique<Txn>(*storage_, false);
                t = own.get();
            }
            catalog_.load(*t);
            Planner planner(catalog_, *t);
            auto planned = planner.select(*st.select, nullptr);
            ExecCtx ctx;
            ctx.txn = t;
            ctx.catalog = &catalog_;
            ctx.analyze = st.explainAnalyze;
            ctx.interrupt = &interrupt_;
            if (st.explain && !st.explainAnalyze) {
                r.kind = Result::Kind::Explain;
                r.plan = planned.op->describe();
                r.columns = {"plan"};
                std::istringstream lines(r.plan->text(false));
                std::string line;
                while (std::getline(lines, line)) r.rows.push_back({Value::text(line)});
                if (own) own->commit();
                r.ms = timer.ms();
                return r;
            }
            planned.op->open(ctx);
            Row row;
            std::vector<Row> rows;
            while (planned.op->next(ctx, row)) rows.push_back(row);
            planned.op->close();
            if (own) own->commit();
            r.rowsRead = ctx.rowsRead;
            if (st.explain) {
                r.kind = Result::Kind::Explain;
                r.analyzed = true;
                r.plan = planned.op->describe();
                r.columns = {"plan"};
                std::istringstream lines(r.plan->text(true));
                std::string line;
                while (std::getline(lines, line)) r.rows.push_back({Value::text(line)});
                r.message = std::to_string(rows.size()) + " rows";
            } else {
                r.kind = Result::Kind::Query;
                r.columns = planned.names;
                r.rows = std::move(rows);
                r.plan = planned.op->describe();
            }
            r.ms = timer.ms();
            return r;
        }
        default: break;
    }
    if (st.explain) throw ExecError("EXPLAIN is supported for SELECT statements");

    writeStatement([&](Txn& txn) {
        Planner planner(catalog_, txn);
        Writer writer(txn, catalog_);
        ExecCtx ctx;
        ctx.txn = &txn;
        ctx.catalog = &catalog_;
        ctx.interrupt = &interrupt_;
        static const Row empty;
        switch (st.kind) {
            case StmtKind::Insert: {
                auto t = catalog_.table(st.table);
                if (!t) {
                    if (catalog_.view(st.table)) throw ExecError("cannot modify " + st.table + " because it is a view");
                    throw ExecError("no such table: " + st.table);
                }
                std::vector<int> cols;
                if (st.columns.empty()) {
                    for (std::size_t i = 0; i < t->columns.size(); ++i) cols.push_back(static_cast<int>(i));
                } else {
                    for (const auto& c : st.columns) {
                        const int i = t->find(c);
                        if (i < 0) {
                            if (lower(c) == "rowid" || lower(c) == "oid" || lower(c) == "_rowid_") {
                                cols.push_back(-1);
                                continue;
                            }
                            throw ExecError("table " + t->name + " has no column named " + c);
                        }
                        cols.push_back(i);
                    }
                }
                std::vector<Row> source;
                if (st.select) {
                    auto planned = planner.select(*st.select, nullptr);
                    planned.op->open(ctx);
                    Row row;
                    while (planned.op->next(ctx, row)) source.push_back(row);
                    planned.op->close();
                } else {
                    Scope none;
                    for (const auto& vals : st.values) {
                        Row row;
                        for (const auto& e : vals) row.push_back(eval(*planner.bind(e, none), empty, ctx));
                        source.push_back(std::move(row));
                    }
                }
                const Conflict mode = st.orReplace ? Conflict::Replace : (st.orIgnore ? Conflict::Ignore : Conflict::Abort);
                for (auto& src : source) {
                    if (!(st.values.size() == 1 && st.values[0].empty()) && src.size() != cols.size())
                        throw ExecError("table " + t->name + " has " + std::to_string(t->columns.size()) + " columns but " +
                                        std::to_string(src.size()) + " values were supplied");
                    Row rec(t->columns.size());
                    std::vector<bool> given(t->columns.size(), false);
                    std::optional<Value> explicitRowid;
                    for (std::size_t k = 0; k < src.size() && k < cols.size(); ++k) {
                        if (cols[k] < 0) {
                            explicitRowid = src[k];
                            continue;
                        }
                        rec[static_cast<std::size_t>(cols[k])] = src[k];
                        given[static_cast<std::size_t>(cols[k])] = true;
                    }
                    for (std::size_t i = 0; i < t->columns.size(); ++i) {
                        if (!given[i] && t->columns[i].defaultValue) {
                            Scope none;
                            rec[i] = eval(*planner.bind(t->columns[i].defaultValue, none), empty, ctx);
                        }
                        rec[i] = applyAffinity(rec[i], t->columns[i].affinity);
                    }
                    std::int64_t rowid = 0;
                    std::optional<Value> rid = explicitRowid;
                    if (t->rowidAlias >= 0 && !rec[static_cast<std::size_t>(t->rowidAlias)].isNull())
                        rid = rec[static_cast<std::size_t>(t->rowidAlias)];
                    if (rid && !rid->isNull()) {
                        const Value v = applyAffinity(*rid, Affinity::Integer);
                        if (v.type() != Type::Integer) throw ExecError("datatype mismatch");
                        rowid = v.intRef();
                    } else {
                        rowid = writer.nextRowid(*t);
                    }
                    if (t->rowidAlias >= 0) rec[static_cast<std::size_t>(t->rowidAlias)] = Value::integer(rowid);
                    if (writer.writeRow(*t, rowid, rec, mode, std::nullopt)) ++r.changes;
                    if ((r.changes & 1023) == 0) ctx.check();
                }
                r.kind = Result::Kind::Change;
                r.message = std::to_string(r.changes) + (r.changes == 1 ? " row inserted" : " rows inserted");
                break;
            }
            case StmtKind::Update: {
                auto t = catalog_.table(st.table);
                if (!t) throw ExecError("no such table: " + st.table);
                auto planned = planner.tableRows(t, st.where);
                std::vector<Row> rows;
                planned.op->open(ctx);
                Row row;
                while (planned.op->next(ctx, row)) rows.push_back(row);
                planned.op->close();
                Scope scope = Planner::tableScope(*t);
                std::vector<std::pair<int, ExprPtr>> sets;
                for (const auto& [col, expr] : st.assignments) {
                    const int i = t->find(col);
                    if (i < 0) {
                        if (lower(col) == "rowid") {
                            sets.emplace_back(-1, planner.bind(expr, scope));
                            continue;
                        }
                        throw ExecError("no such column: " + col);
                    }
                    sets.emplace_back(i, planner.bind(expr, scope));
                }
                const Conflict mode = st.orReplace ? Conflict::Replace : (st.orIgnore ? Conflict::Ignore : Conflict::Abort);
                const auto ncols = t->columns.size();
                for (const auto& old : rows) {
                    const auto oldRowid = old[ncols].asInt();
                    Row rec(old.begin(), old.begin() + static_cast<std::ptrdiff_t>(ncols));
                    std::optional<Value> newRid;
                    for (const auto& [i, e] : sets) {
                        Value v = eval(*e, old, ctx);
                        if (i < 0)
                            newRid = v;
                        else
                            rec[static_cast<std::size_t>(i)] = applyAffinity(v, t->columns[static_cast<std::size_t>(i)].affinity);
                    }
                    std::int64_t rowid = oldRowid;
                    if (t->rowidAlias >= 0) newRid = rec[static_cast<std::size_t>(t->rowidAlias)];
                    if (newRid) {
                        const Value v = applyAffinity(*newRid, Affinity::Integer);
                        if (v.type() != Type::Integer) throw ExecError("datatype mismatch");
                        rowid = v.intRef();
                        if (t->rowidAlias >= 0) rec[static_cast<std::size_t>(t->rowidAlias)] = v;
                    }
                    // Remove the old index entries (and the old row if the rowid moves), then write.
                    const Row oldRec(old.begin(), old.begin() + static_cast<std::ptrdiff_t>(ncols));
                    for (const auto& ix : t->indexes) BTree(txn, ix->root, TreeKind::Index).eraseKey(indexKey(*ix, oldRec, oldRowid));
                    if (rowid != oldRowid) BTree(txn, t->root, TreeKind::Table).erase(oldRowid);
                    if (!writer.writeRow(*t, rowid, rec, mode, oldRowid)) {
                        // Ignored: restore the old row.
                        writer.writeRow(*t, oldRowid, oldRec, Conflict::Replace, oldRowid);
                        continue;
                    }
                    ++r.changes;
                }
                r.kind = Result::Kind::Change;
                r.message = std::to_string(r.changes) + (r.changes == 1 ? " row updated" : " rows updated");
                break;
            }
            case StmtKind::Delete: {
                auto t = catalog_.table(st.table);
                if (!t) throw ExecError("no such table: " + st.table);
                if (!st.where) {
                    Cursor c(txn, t->root, TreeKind::Table);
                    for (c.first(); c.valid(); c.next()) ++r.changes;
                    BTree(txn, t->root, TreeKind::Table).clear();
                    for (const auto& ix : t->indexes) BTree(txn, ix->root, TreeKind::Index).clear();
                } else {
                    auto planned = planner.tableRows(t, st.where);
                    std::vector<std::int64_t> ids;
                    planned.op->open(ctx);
                    Row row;
                    while (planned.op->next(ctx, row)) ids.push_back(row.back().asInt());
                    planned.op->close();
                    for (auto id : ids) writer.deleteRow(*t, id);
                    r.changes = static_cast<std::int64_t>(ids.size());
                }
                r.kind = Result::Kind::Change;
                r.message = std::to_string(r.changes) + (r.changes == 1 ? " row deleted" : " rows deleted");
                break;
            }
            case StmtKind::CreateTable: {
                if (catalog_.table(st.name) || catalog_.view(st.name) || catalog_.index(st.name)) {
                    if (st.ifNotExists) {
                        r.message = "Table already exists";
                        break;
                    }
                    throw ExecError("table " + st.name + " already exists");
                }
                std::string sql = st.sql;
                std::vector<Row> rows;
                if (st.select) {
                    auto planned = planner.select(*st.select, nullptr);
                    planned.op->open(ctx);
                    Row row;
                    while (planned.op->next(ctx, row)) rows.push_back(row);
                    planned.op->close();
                    sql = "CREATE TABLE " + quoteIdent(st.name) + "(";
                    for (std::size_t i = 0; i < planned.names.size(); ++i) {
                        sql += (i > 0 ? ", " : "") + quoteIdent(planned.names[i]);
                        const auto ty = typeForAffinity(planned.affinities[i]);
                        if (!ty.empty()) sql += " " + ty;
                    }
                    sql += ")";
                }
                // Validate the definition by parsing it the way the catalog will.
                const auto def = parseStatement(sql);
                std::vector<std::string> seen;
                for (const auto& c : def.columnDefs) {
                    if (std::find(seen.begin(), seen.end(), lower(c.name)) != seen.end())
                        throw ExecError("duplicate column name: " + c.name);
                    seen.push_back(lower(c.name));
                }
                int pkCols = 0;
                for (const auto& c : def.columnDefs) pkCols += c.primaryKey ? 1 : 0;
                if (pkCols > 1 || (pkCols == 1 && !def.tablePrimaryKey.empty()))
                    throw ExecError("table " + st.name + " has more than one primary key");
                for (const auto& pk : def.tablePrimaryKey)
                    if (std::find(seen.begin(), seen.end(), lower(pk)) == seen.end()) throw ExecError("no such column: " + pk);
                const PageNo root = BTree::create(txn, TreeKind::Table);
                Catalog::addEntry(txn, "table", st.name, st.name, root, sql);
                // Automatic unique indexes for PRIMARY KEY (unless it is the rowid) and UNIQUE.
                std::vector<std::vector<std::string>> uniques;
                std::vector<std::string> pk = def.tablePrimaryKey;
                for (const auto& c : def.columnDefs)
                    if (c.primaryKey) pk.push_back(c.name);
                bool pkIsRowid = false;
                if (pk.size() == 1) {
                    for (const auto& c : def.columnDefs)
                        if (lower(c.name) == lower(pk[0]) && lower(c.type) == "integer") pkIsRowid = true;
                }
                if (!pk.empty() && !pkIsRowid) uniques.push_back(pk);
                for (const auto& c : def.columnDefs)
                    if (c.unique) uniques.push_back({c.name});
                for (const auto& u : def.tableUnique) uniques.push_back(u);
                int n = 1;
                for (const auto& u : uniques) {
                    const std::string ixName = "tq_autoindex_" + st.name + "_" + std::to_string(n++);
                    std::string isql = "CREATE UNIQUE INDEX " + quoteIdent(ixName) + " ON " + quoteIdent(st.name) + "(";
                    for (std::size_t i = 0; i < u.size(); ++i) isql += (i > 0 ? ", " : "") + quoteIdent(u[i]);
                    isql += ")";
                    Catalog::addEntry(txn, "index", ixName, st.name, BTree::create(txn, TreeKind::Index), isql);
                }
                if (!rows.empty()) {
                    catalog_.load(txn);
                    auto t = catalog_.table(st.name);
                    for (auto& row : rows) {
                        for (std::size_t i = 0; i < row.size() && i < t->columns.size(); ++i)
                            row[i] = applyAffinity(row[i], t->columns[i].affinity);
                        writer.writeRow(*t, writer.nextRowid(*t), row, Conflict::Abort, std::nullopt);
                    }
                }
                r.kind = Result::Kind::Schema;
                r.message = "Table " + st.name + " created";
                break;
            }
            case StmtKind::CreateIndex: {
                auto t = catalog_.table(st.table);
                if (!t) throw ExecError("no such table: " + st.table);
                if (catalog_.index(st.name) || catalog_.table(st.name) || catalog_.view(st.name)) {
                    if (st.ifNotExists) {
                        r.message = "Index already exists";
                        break;
                    }
                    throw ExecError("index " + st.name + " already exists");
                }
                IndexInfo ix;
                ix.name = st.name;
                ix.unique = st.unique;
                for (const auto& c : st.columns) {
                    const int i = t->find(c);
                    if (i < 0) throw ExecError("no such column: " + c);
                    ix.columns.push_back(i);
                }
                ix.root = BTree::create(txn, TreeKind::Index);
                writer.populateIndex(*t, ix);
                Catalog::addEntry(txn, "index", st.name, t->name, ix.root, st.sql);
                r.kind = Result::Kind::Schema;
                r.message = "Index " + st.name + " created";
                break;
            }
            case StmtKind::CreateView: {
                if (catalog_.table(st.name) || catalog_.view(st.name) || catalog_.index(st.name)) {
                    if (st.ifNotExists) break;
                    throw ExecError("view " + st.name + " already exists");
                }
                planner.select(*st.select, nullptr);  // validate
                Catalog::addEntry(txn, "view", st.name, st.name, 0, st.sql);
                r.kind = Result::Kind::Schema;
                r.message = "View " + st.name + " created";
                break;
            }
            case StmtKind::Drop: {
                if (st.dropKind == "TABLE") {
                    auto t = catalog_.table(st.name);
                    if (!t) {
                        if (st.ifExists) break;
                        throw ExecError("no such table: " + st.name);
                    }
                    for (const auto& ix : t->indexes) BTree(txn, ix->root, TreeKind::Index).destroy();
                    BTree(txn, t->root, TreeKind::Table).destroy();
                    Catalog::removeEntries(txn, t->name, true);
                } else if (st.dropKind == "INDEX") {
                    auto ix = catalog_.index(st.name);
                    if (!ix) {
                        if (st.ifExists) break;
                        throw ExecError("no such index: " + st.name);
                    }
                    if (ix->automatic) throw ExecError("index associated with UNIQUE or PRIMARY KEY constraint cannot be dropped");
                    BTree(txn, ix->root, TreeKind::Index).destroy();
                    Catalog::removeEntries(txn, ix->name, false);
                } else {
                    auto v = catalog_.view(st.name);
                    if (!v) {
                        if (st.ifExists) break;
                        throw ExecError("no such view: " + st.name);
                    }
                    Catalog::removeEntries(txn, v->name, false);
                }
                r.kind = Result::Kind::Schema;
                r.message = "Dropped " + lower(st.dropKind) + " " + st.name;
                break;
            }
            case StmtKind::Reindex: {
                if (!st.name.empty() && !catalog_.table(st.name) && !catalog_.index(st.name))
                    throw ExecError("unable to identify the object to be reindexed");
                for (const auto& [name, t] : catalog_.tables()) {
                    for (const auto& ix : t->indexes) {
                        if (!st.name.empty() && lower(st.name) != lower(ix->name) && lower(st.name) != lower(t->name)) continue;
                        BTree(txn, ix->root, TreeKind::Index).clear();
                        writer.populateIndex(*t, *ix);
                    }
                }
                r.kind = Result::Kind::Schema;
                r.message = "Indexes rebuilt";
                break;
            }
            case StmtKind::Analyze: {
                if (!catalog_.table("tq_stat1")) {
                    const std::string sql = "CREATE TABLE tq_stat1(tbl, idx, stat)";
                    Catalog::addEntry(txn, "table", "tq_stat1", "tq_stat1", BTree::create(txn, TreeKind::Table), sql);
                    catalog_.load(txn);
                }
                auto stat = catalog_.table("tq_stat1");
                BTree statTree(txn, stat->root, TreeKind::Table);
                statTree.clear();
                std::int64_t rid = 1;
                int analysed = 0;
                for (const auto& [name, t] : catalog_.tables()) {
                    if (lower(t->name) == "tq_stat1") continue;
                    if (!st.name.empty() && lower(st.name) != lower(t->name)) continue;
                    std::uint64_t count = 0;
                    Cursor c(txn, t->root, TreeKind::Table);
                    for (c.first(); c.valid(); c.next()) ++count;
                    statTree.insert(rid++, encodeRecord({Value::text(t->name), Value::null(), Value::text(std::to_string(count))}));
                    for (const auto& ix : t->indexes) {
                        std::vector<std::uint64_t> distinct(ix->columns.size(), 0);
                        Row prev;
                        Cursor ic(txn, ix->root, TreeKind::Index);
                        for (ic.first(); ic.valid(); ic.next()) {
                            auto key = decodeRecord(ic.key());
                            std::size_t same = 0;
                            if (!prev.empty())
                                while (same < ix->columns.size() && Value::compare(key[same], prev[same]) == 0) ++same;
                            for (std::size_t k = same; k < ix->columns.size(); ++k) ++distinct[k];
                            prev = std::move(key);
                        }
                        std::string s = std::to_string(count);
                        for (auto d : distinct) {
                            const auto avg = d == 0 ? 1.0 : std::ceil(static_cast<double>(count) / static_cast<double>(d));
                            s += " " + std::to_string(static_cast<std::uint64_t>(avg));
                        }
                        statTree.insert(rid++, encodeRecord({Value::text(t->name), Value::text(ix->name), Value::text(s)}));
                    }
                    ++analysed;
                }
                Catalog::bumpCookie(txn);
                r.kind = Result::Kind::Schema;
                r.message = "Analyzed " + std::to_string(analysed) + (analysed == 1 ? " table" : " tables");
                break;
            }
            default: throw ExecError("unsupported statement");
        }
    });
    r.ms = timer.ms();
    return r;
}

std::vector<std::string> Database::tableNames() {
    Txn t(*storage_, false);
    catalog_.load(t);
    std::vector<std::string> out;
    for (const auto& [k, v] : catalog_.tables()) out.push_back(v->name);
    for (const auto& [k, v] : catalog_.views()) out.push_back(v->name);
    t.commit();
    return out;
}

std::vector<std::string> Database::columnNames(const std::string& table) {
    Txn t(*storage_, false);
    catalog_.load(t);
    std::vector<std::string> out;
    if (auto tab = catalog_.table(table))
        for (const auto& c : tab->columns) out.push_back(c.name);
    t.commit();
    return out;
}

std::vector<TableSummary> Database::schema(bool withStats) {
    std::unique_ptr<Txn> own;
    Txn* t = txn_.get();
    if (t == nullptr) {
        own = std::make_unique<Txn>(*storage_, false);
        t = own.get();
    }
    catalog_.load(*t);
    std::vector<TableSummary> out;
    for (const auto& [k, tab] : catalog_.tables()) {
        TableSummary s;
        s.name = tab->name;
        s.kind = "table";
        s.table = tab->name;
        s.sql = tab->sql;
        if (withStats) {
            s.tree = BTree(*t, tab->root, TreeKind::Table).stats();
            s.entries = s.tree.cells;
        }
        out.push_back(s);
        for (const auto& ix : tab->indexes) {
            TableSummary is;
            is.name = ix->name;
            is.kind = "index";
            is.table = tab->name;
            is.sql = ix->sql;
            if (withStats) {
                is.tree = BTree(*t, ix->root, TreeKind::Index).stats();
                is.entries = is.tree.cells;
            }
            out.push_back(is);
        }
    }
    for (const auto& [k, v] : catalog_.views()) {
        TableSummary s;
        s.name = v->name;
        s.kind = "view";
        s.sql = v->sql;
        out.push_back(s);
    }
    if (own) own->commit();
    return out;
}

std::vector<PageInfo> Database::pageMap() {
    std::unique_ptr<Txn> own;
    Txn* t = txn_.get();
    if (t == nullptr) {
        own = std::make_unique<Txn>(*storage_, false);
        t = own.get();
    }
    catalog_.load(*t);
    const auto h = t->header();
    std::vector<PageInfo> pages(h.pageCount + 1);
    pages[1] = {PageType::Free, "header", 0.02};
    auto mark = [&pages](const std::string& owner) {
        return [&pages, owner](PageNo p, PageType type, std::size_t used) {
            if (p < pages.size()) pages[p] = {type, owner, static_cast<double>(used) / kPageSize};
        };
    };
    BTree(*t, h.schemaRoot, TreeKind::Table).visit(mark("schema"));
    for (const auto& [k, tab] : catalog_.tables()) {
        BTree(*t, tab->root, TreeKind::Table).visit(mark(tab->name));
        for (const auto& ix : tab->indexes) BTree(*t, ix->root, TreeKind::Index).visit(mark(ix->name));
    }
    PageNo f = h.freeHead;
    std::size_t guard = 0;
    while (f != 0 && f < pages.size() && guard++ < pages.size()) {
        pages[f] = {PageType::Free, "free", 0};
        f = get32(t->read(f)->data());
    }
    if (own) own->commit();
    pages.erase(pages.begin());
    return pages;
}

}  // namespace tq
