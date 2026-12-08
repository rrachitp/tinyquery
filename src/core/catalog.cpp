#include "catalog.h"

#include <algorithm>
#include <cctype>
#include <sstream>

#include "btree.h"
#include "parser.h"

namespace tq {

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

int TableInfo::find(std::string_view column) const {
    const auto l = lower(column);
    for (std::size_t i = 0; i < columns.size(); ++i)
        if (lower(columns[i].name) == l) return static_cast<int>(i);
    return -1;
}

std::shared_ptr<TableInfo> Catalog::table(std::string_view name) const {
    auto it = tables_.find(lower(name));
    return it == tables_.end() ? nullptr : it->second;
}

std::shared_ptr<IndexInfo> Catalog::index(std::string_view name) const {
    auto it = indexes_.find(lower(name));
    return it == indexes_.end() ? nullptr : it->second;
}

std::shared_ptr<ViewInfo> Catalog::view(std::string_view name) const {
    auto it = views_.find(lower(name));
    return it == views_.end() ? nullptr : it->second;
}

void Catalog::load(Txn& txn) {
    const auto h = txn.header();
    if (h.schemaCookie == cookie_) return;
    tables_.clear();
    indexes_.clear();
    views_.clear();
    struct Entry {
        std::string type, name, table, sql;
        PageNo root;
    };
    std::vector<Entry> entries;
    Cursor c(txn, h.schemaRoot, TreeKind::Table);
    for (c.first(); c.valid(); c.next()) {
        const auto row = decodeRecord(c.payload());
        if (row.size() < 5) throw StorageError("corrupt schema row");
        entries.push_back({row[0].asText(), row[1].asText(), row[2].asText(), row[4].asText(), static_cast<PageNo>(row[3].asInt())});
    }
    for (const auto& e : entries) {
        if (e.type != "table") continue;
        const auto st = parseStatement(e.sql);
        auto t = std::make_shared<TableInfo>();
        t->name = e.name;
        t->root = e.root;
        t->sql = e.sql;
        int pkCount = 0;
        for (const auto& d : st.columnDefs) pkCount += d.primaryKey ? 1 : 0;
        for (const auto& d : st.columnDefs) {
            Column col;
            col.name = d.name;
            col.type = d.type;
            col.affinity = affinityOf(d.type);
            col.notNull = d.notNull;
            col.primaryKey = d.primaryKey;
            col.defaultValue = d.defaultValue;
            t->columns.push_back(std::move(col));
        }
        for (const auto& pk : st.tablePrimaryKey) {
            const int i = t->find(pk);
            if (i >= 0) t->columns[static_cast<std::size_t>(i)].primaryKey = true;
        }
        if (st.tablePrimaryKey.size() == 1) pkCount = 1;
        if (pkCount == 1) {
            for (std::size_t i = 0; i < t->columns.size(); ++i) {
                if (t->columns[i].primaryKey && lower(t->columns[i].type) == "integer") t->rowidAlias = static_cast<int>(i);
            }
        }
        tables_[lower(e.name)] = t;
    }
    for (const auto& e : entries) {
        if (e.type == "index") {
            auto t = table(e.table);
            if (!t) continue;
            const auto st = parseStatement(e.sql);
            auto ix = std::make_shared<IndexInfo>();
            ix->name = e.name;
            ix->table = t->name;
            ix->unique = st.unique;
            ix->root = e.root;
            ix->sql = e.sql;
            ix->automatic = e.name.rfind("tq_autoindex_", 0) == 0;
            for (const auto& col : st.columns) ix->columns.push_back(t->find(col));
            t->indexes.push_back(ix);
            indexes_[lower(e.name)] = ix;
        } else if (e.type == "view") {
            const auto st = parseStatement(e.sql);
            auto v = std::make_shared<ViewInfo>();
            v->name = e.name;
            v->select = st.select;
            v->columns = st.columns;
            v->sql = e.sql;
            views_[lower(e.name)] = v;
        }
    }
    // Optimizer statistics written by ANALYZE.
    if (auto stat = table("tq_stat1")) {
        Cursor s(txn, stat->root, TreeKind::Table);
        for (s.first(); s.valid(); s.next()) {
            const auto row = decodeRecord(s.payload());
            if (row.size() < 3) continue;
            auto t = table(row[0].asText());
            if (!t) continue;
            std::istringstream in(row[2].asText());
            std::vector<double> nums;
            double v = 0;
            while (in >> v) nums.push_back(v);
            if (nums.empty()) continue;
            if (row[1].isNull()) {
                t->analyzedRows = nums[0];
            } else if (auto ix = index(row[1].asText())) {
                t->analyzedRows = nums[0];
                ix->avgRowsPerKey.assign(nums.begin() + 1, nums.end());
            }
        }
    }
    cookie_ = h.schemaCookie;
}

void Catalog::addEntry(Txn& txn, const std::string& type, const std::string& name, const std::string& table, PageNo root,
                       const std::string& sql) {
    const auto h = txn.header();
    BTree schema(txn, h.schemaRoot, TreeKind::Table);
    const auto max = schema.maxRowid();
    const std::int64_t rowid = max ? *max + 1 : 1;
    schema.insert(rowid, encodeRecord({Value::text(type), Value::text(name), Value::text(table), Value::integer(root), Value::text(sql)}));
    bumpCookie(txn);
}

void Catalog::removeEntries(Txn& txn, const std::string& name, bool includeIndexesOfTable) {
    const auto h = txn.header();
    std::vector<std::int64_t> doomed;
    {
        Cursor c(txn, h.schemaRoot, TreeKind::Table);
        for (c.first(); c.valid(); c.next()) {
            const auto row = decodeRecord(c.payload());
            const bool same = lower(row[1].asText()) == lower(name);
            const bool child = includeIndexesOfTable && row[0].asText() == "index" && lower(row[2].asText()) == lower(name);
            if (same || child) doomed.push_back(c.rowid());
        }
    }
    BTree schema(txn, h.schemaRoot, TreeKind::Table);
    for (auto r : doomed) schema.erase(r);
    bumpCookie(txn);
}

void Catalog::setRoot(Txn& txn, const std::string& name, PageNo root) {
    const auto h = txn.header();
    std::vector<std::pair<std::int64_t, Row>> updates;
    {
        Cursor c(txn, h.schemaRoot, TreeKind::Table);
        for (c.first(); c.valid(); c.next()) {
            auto row = decodeRecord(c.payload());
            if (lower(row[1].asText()) == lower(name)) {
                row[3] = Value::integer(root);
                updates.emplace_back(c.rowid(), row);
            }
        }
    }
    BTree schema(txn, h.schemaRoot, TreeKind::Table);
    for (auto& [r, row] : updates) schema.insert(r, encodeRecord(row), true);
    bumpCookie(txn);
}

void Catalog::bumpCookie(Txn& txn) {
    auto h = txn.header();
    ++h.schemaCookie;
    txn.setHeader(h);
}

}  // namespace tq
