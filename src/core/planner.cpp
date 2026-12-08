#include "planner.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

#include "parser.h"

namespace tq {

namespace {

bool numericAff(int a) {
    return a == static_cast<int>(Affinity::Integer) || a == static_cast<int>(Affinity::Real) || a == static_cast<int>(Affinity::Numeric);
}

ExprPtr andAll(const std::vector<ExprPtr>& parts) {
    ExprPtr out;
    for (const auto& p : parts) out = out ? makeBinary("AND", out, p) : p;
    return out;
}

void splitAnd(const ExprPtr& e, std::vector<ExprPtr>& out) {
    if (!e) return;
    if (e->kind == ExprKind::Binary && e->name == "AND") {
        splitAnd(e->args[0], out);
        splitAnd(e->args[1], out);
        return;
    }
    out.push_back(e);
}

bool containsAggregate(const Expr& e) {
    if (e.kind == ExprKind::Function && isAggregateName(e.name, e.args.size())) return true;
    for (const auto& a : e.args)
        if (a && containsAggregate(*a)) return true;
    return false;
}

ExprPtr slotExpr(int slot, int depth, int affinity) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::Slot;
    e->slot = slot;
    e->depth = depth;
    e->affinity = affinity;
    return e;
}

struct Source {
    std::string ref;
    std::shared_ptr<TableInfo> table;
    Planned sub;
    int offset = 0;
    int width = 0;
    JoinType join = JoinType::Inner;
    double rows = 1;
};

struct Conj {
    ExprPtr e;
    std::uint64_t mask = 0;
    int owner = -1;  // LEFT JOIN source whose ON clause this came from
    bool applied = false;
    bool consumed = false;
};

int sourceOfSlot(const std::vector<Source>& src, int slot) {
    for (std::size_t i = 0; i < src.size(); ++i)
        if (slot >= src[i].offset && slot < src[i].offset + src[i].width) return static_cast<int>(i);
    return -1;
}

void maskOf(const Expr& e, const std::vector<Source>& src, std::uint64_t& mask, bool& correlatedSub) {
    if (e.kind == ExprKind::Slot && e.depth == 0) {
        const int s = sourceOfSlot(src, e.slot);
        if (s >= 0) mask |= (1ULL << s);
    }
    if (e.sub && e.sub->correlated) correlatedSub = true;
    for (const auto& a : e.args)
        if (a) maskOf(*a, src, mask, correlatedSub);
}

std::uint64_t exprMask(const Expr& e, const std::vector<Source>& src, bool* corr = nullptr) {
    std::uint64_t m = 0;
    bool c = false;
    maskOf(e, src, m, c);
    if (corr != nullptr) *corr = c;
    if (c) m = src.size() >= 64 ? ~0ULL : ((1ULL << src.size()) - 1);  // conservative: evaluate after all joins
    return m;
}

double conjSelectivity(const Expr& e) {
    if (e.kind == ExprKind::Binary) {
        if (e.name == "=" || e.name == "IS") return 0.1;
        if (e.name == "<" || e.name == "<=" || e.name == ">" || e.name == ">=") return 0.33;
        if (e.name == "OR") return 0.6;
    }
    if (e.kind == ExprKind::Between) return 0.25;
    if (e.kind == ExprKind::InList) return std::min(0.9, 0.1 * static_cast<double>(e.args.size() - 1));
    return 0.5;
}

std::string flip(const std::string& op) {
    if (op == "<") return ">";
    if (op == "<=") return ">=";
    if (op == ">") return "<";
    if (op == ">=") return "<=";
    return op;
}

// A conjunct that constrains one column of a source with an expression over other sources.
struct Use {
    int conj = -1;
    int column = -1;  // column index within the source; == ncols for the rowid
    std::string op;   // =, <, <=, >, >=
    ExprPtr other;
};

}  // namespace

Scope Planner::tableScope(const TableInfo& t) {
    Scope s;
    for (const auto& c : t.columns) s.cols.push_back({t.name, c.name, false, false, static_cast<int>(c.affinity)});
    s.cols.push_back({t.name, "rowid", true, false, static_cast<int>(Affinity::Integer)});
    return s;
}

double Planner::estimateRows(const TableInfo& t) {
    if (t.analyzedRows >= 0) return std::max(1.0, t.analyzedRows);
    BTree b(txn_, t.root, TreeKind::Table);
    return std::max(1.0, b.estimateEntries());
}

ExprPtr Planner::resolve(const Expr& col, Scope& scope) {
    const auto name = lower(col.name);
    const auto table = lower(col.table);
    const bool rowidName = name == "rowid" || name == "oid" || name == "_rowid_";
    Scope* cur = &scope;
    int depth = 0;
    while (cur != nullptr) {
        int found = -1;
        int count = 0;
        bool tableSeen = false;
        for (std::size_t i = 0; i < cur->cols.size(); ++i) {
            const auto& c = cur->cols[i];
            if (!table.empty() && lower(c.table) != table) continue;
            tableSeen = true;
            bool match = false;
            if (c.hidden)
                match = rowidName;
            else
                match = lower(c.name) == name;
            if (!match) continue;
            if (table.empty() && c.usingDup) continue;
            if (c.hidden && found >= 0 && !cur->cols[static_cast<std::size_t>(found)].hidden) continue;  // real column named rowid wins
            if (found >= 0 && cur->cols[static_cast<std::size_t>(found)].hidden && !c.hidden) {
                found = static_cast<int>(i);
                continue;
            }
            if (found < 0) found = static_cast<int>(i);
            ++count;
        }
        (void)tableSeen;
        if (count > 1 && table.empty()) throw SqlError("ambiguous column name: " + col.name);
        if (found >= 0) {
            for (Scope* x = &scope; x != nullptr && x != cur; x = x->outer) {
                x->usesOuter = true;
                if (x->flagParent != nullptr) x->flagParent->usesOuter = true;
            }
            return slotExpr(found, depth, cur->cols[static_cast<std::size_t>(found)].affinity);
        }
        if (depth == 0 && table.empty() && cur->aliases != nullptr && aliasDepth_ < 8) {
            for (const auto& [alias, expr] : *cur->aliases) {
                if (lower(alias) != name || !expr) continue;
                if (expr->kind == ExprKind::Column && lower(expr->name) == name && expr->table.empty()) break;  // self reference
                ++aliasDepth_;
                auto bound = bind(expr, scope);
                --aliasDepth_;
                return bound;
            }
        }
        cur = cur->outer;
        ++depth;
    }
    throw SqlError("no such column: " + (col.table.empty() ? col.name : col.table + "." + col.name));
}

ExprPtr Planner::bind(const ExprPtr& e, Scope& s) {
    if (!e) return nullptr;
    switch (e->kind) {
        case ExprKind::Literal:
        case ExprKind::Slot: return e;
        case ExprKind::Column: return resolve(*e, s);
        case ExprKind::InSelect:
        case ExprKind::Exists:
        case ExprKind::Subquery: {
            auto out = std::make_shared<Expr>(*e);
            out->args.clear();
            for (const auto& a : e->args) out->args.push_back(bind(a, s));
            auto planned = select(*e->select, &s);
            if (e->kind != ExprKind::Exists && planned.names.size() != 1)
                throw SqlError("sub-select returns " + std::to_string(planned.names.size()) + " columns - expected 1");
            auto sp = std::make_shared<SubPlan>();
            sp->root = std::move(planned.op);
            sp->correlated = planned.correlated;
            out->sub = sp;
            if (e->kind == ExprKind::Subquery && !planned.affinities.empty()) out->affinity = planned.affinities[0];
            return out;
        }
        default: {
            auto out = std::make_shared<Expr>(*e);
            for (auto& a : out->args) a = bind(a, s);
            if (e->kind == ExprKind::Cast) out->affinity = static_cast<int>(affinityOf(e->name));
            return out;
        }
    }
}

Planned Planner::select(const Select& s, Scope* outer, Scope* flagParent) {
    if (s.cores.size() == 1) return core(s.cores[0], outer, flagParent, &s.orderBy, s.limit, s.offset);
    Planned first = core(s.cores[0], outer, flagParent, nullptr, nullptr, nullptr);
    OpPtr cur = std::move(first.op);
    bool correlated = first.correlated;
    for (std::size_t i = 1; i < s.cores.size(); ++i) {
        Planned p = core(s.cores[i], outer, flagParent, nullptr, nullptr, nullptr);
        if (p.names.size() != first.names.size())
            throw SqlError("SELECTs to the left and right of a compound operator do not have the same number of result columns");
        correlated = correlated || p.correlated;
        cur = std::make_unique<SetOp>(std::move(cur), std::move(p.op), s.ops[i - 1]);
    }
    if (!s.orderBy.empty()) {
        std::vector<SortKey> keys;
        for (const auto& t : s.orderBy) {
            int col = -1;
            const auto& u = *t.expr;
            if (u.kind == ExprKind::Literal && u.value.type() == Type::Integer) {
                col = static_cast<int>(u.value.intRef()) - 1;
                if (col < 0 || col >= static_cast<int>(first.names.size()))
                    throw SqlError("ORDER BY term out of range - should be between 1 and " + std::to_string(first.names.size()));
            } else if (u.kind == ExprKind::Column) {
                for (std::size_t j = 0; j < first.names.size(); ++j)
                    if (lower(first.names[j]) == lower(u.name)) {
                        col = static_cast<int>(j);
                        break;
                    }
            }
            if (col < 0) throw SqlError("ORDER BY term does not match any column in the result set");
            keys.push_back({col, t.desc});
        }
        cur = std::make_unique<Sort>(std::move(cur), std::move(keys));
    }
    if (s.limit) {
        Scope empty;
        empty.outer = outer;
        cur = std::make_unique<Limit>(std::move(cur), bind(s.limit, empty), s.offset ? bind(s.offset, empty) : nullptr);
    }
    Planned out;
    out.op = std::move(cur);
    out.names = std::move(first.names);
    out.affinities = std::move(first.affinities);
    out.correlated = correlated;
    return out;
}

Planned Planner::tableRows(const std::shared_ptr<TableInfo>& t, const ExprPtr& where) {
    SelectCore c;
    for (const auto& col : t->columns) {
        ResultColumn rc;
        rc.expr = makeColumn(t->name, col.name);
        c.columns.push_back(rc);
    }
    ResultColumn rid;
    rid.expr = makeColumn(t->name, "rowid");
    c.columns.push_back(rid);
    FromItem f;
    f.table = t->name;
    c.from.push_back(f);
    c.where = where;
    return core(c, nullptr, nullptr, nullptr, nullptr, nullptr);
}

Planned Planner::core(const SelectCore& c, Scope* outer, Scope* flagParent, const std::vector<OrderTerm>* orderBy, const ExprPtr& limit,
                      const ExprPtr& offset) {
    Scope scope;
    scope.outer = outer;
    scope.flagParent = flagParent;

    // ---- VALUES ----
    if (!c.values.empty()) {
        std::vector<std::vector<ExprPtr>> rows;
        const auto n = c.values[0].size();
        for (const auto& r : c.values) {
            if (r.size() != n) throw SqlError("all VALUES must have the same number of terms");
            std::vector<ExprPtr> b;
            b.reserve(r.size());
            for (const auto& e : r) b.push_back(bind(e, scope));
            rows.push_back(std::move(b));
        }
        Planned p;
        p.op = std::make_unique<ValuesOp>(std::move(rows));
        for (std::size_t i = 0; i < n; ++i) {
            p.names.push_back("column" + std::to_string(i + 1));
            p.affinities.push_back(-1);
        }
        if (orderBy != nullptr && !orderBy->empty()) {
            std::vector<SortKey> keys;
            for (const auto& t : *orderBy) {
                if (t.expr->kind != ExprKind::Literal || t.expr->value.type() != Type::Integer)
                    throw SqlError("ORDER BY on VALUES must use column numbers");
                keys.push_back({static_cast<int>(t.expr->value.intRef()) - 1, t.desc});
            }
            p.op = std::make_unique<Sort>(std::move(p.op), std::move(keys));
        }
        if (limit) p.op = std::make_unique<Limit>(std::move(p.op), bind(limit, scope), offset ? bind(offset, scope) : nullptr);
        p.correlated = scope.usesOuter;
        return p;
    }

    // ---- FROM: sources and the row layout ----
    std::vector<Source> sources;
    int width = 0;
    std::vector<Conj> conjs;
    for (std::size_t i = 0; i < c.from.size(); ++i) {
        const auto& item = c.from[i];
        Source s;
        s.ref = item.refName();
        s.join = i == 0 ? JoinType::Inner : item.join;
        std::vector<Scope::Col> cols;
        SelectPtr subSelect = item.subquery;
        std::vector<std::string> viewColumns;
        if (!subSelect) {
            if (auto v = catalog_.view(item.table)) {
                subSelect = v->select;
                viewColumns = v->columns;
                if (item.alias.empty()) s.ref = v->name;
            }
        }
        if (subSelect) {
            s.sub = select(*subSelect, outer, &scope);
            if (!viewColumns.empty()) {
                if (viewColumns.size() != s.sub.names.size()) throw SqlError("view column count does not match its SELECT");
                s.sub.names = viewColumns;
            }
            s.width = static_cast<int>(s.sub.names.size());
            for (std::size_t k = 0; k < s.sub.names.size(); ++k) cols.push_back({s.ref, s.sub.names[k], false, false, s.sub.affinities[k]});
            s.rows = 100;
        } else {
            s.table = catalog_.table(item.table);
            if (!s.table) throw SqlError("no such table: " + item.table);
            for (const auto& col : s.table->columns) cols.push_back({s.ref, col.name, false, false, static_cast<int>(col.affinity)});
            cols.push_back({s.ref, "rowid", true, false, static_cast<int>(Affinity::Integer)});
            s.width = static_cast<int>(cols.size());
            s.rows = estimateRows(*s.table);
        }
        for (std::size_t j = 0; j < sources.size(); ++j)
            if (lower(sources[j].ref) == lower(s.ref)) throw SqlError("ambiguous table name in FROM: " + s.ref);
        s.offset = width;
        width += s.width;
        // USING / NATURAL: equality with the first earlier column of the same name.
        std::vector<std::string> usingCols = item.usingCols;
        if (item.natural) {
            for (const auto& col : cols) {
                if (col.hidden) continue;
                for (const auto& prev : scope.cols)
                    if (!prev.hidden && !prev.usingDup && lower(prev.name) == lower(col.name)) {
                        usingCols.push_back(col.name);
                        break;
                    }
            }
        }
        const auto base = scope.cols.size();
        for (auto& col : cols) scope.cols.push_back(col);
        for (const auto& u : usingCols) {
            int left = -1;
            for (std::size_t k = 0; k < base; ++k)
                if (!scope.cols[k].hidden && !scope.cols[k].usingDup && lower(scope.cols[k].name) == lower(u)) {
                    left = static_cast<int>(k);
                    break;
                }
            int right = -1;
            for (std::size_t k = base; k < scope.cols.size(); ++k)
                if (!scope.cols[k].hidden && lower(scope.cols[k].name) == lower(u)) right = static_cast<int>(k);
            if (left < 0 || right < 0) throw SqlError("cannot join using column " + u + " - column not present in both tables");
            scope.cols[static_cast<std::size_t>(right)].usingDup = true;
            Conj cj;
            cj.e = makeBinary("=", slotExpr(left, 0, scope.cols[static_cast<std::size_t>(left)].affinity),
                              slotExpr(right, 0, scope.cols[static_cast<std::size_t>(right)].affinity));
            cj.owner = s.join == JoinType::Left ? static_cast<int>(i) : -1;
            conjs.push_back(cj);
        }
        sources.push_back(std::move(s));
    }
    if (sources.size() > 64) throw SqlError("at most 64 tables in a join");

    // Aliases may be used in WHERE / GROUP BY / HAVING / ORDER BY (SQLite extension).
    std::vector<std::pair<std::string, ExprPtr>> aliases;
    for (const auto& rc : c.columns)
        if (!rc.alias.empty() && rc.expr) aliases.emplace_back(rc.alias, rc.expr);
    scope.aliases = &aliases;

    // ---- bind ----
    std::vector<ExprPtr> parts;
    splitAnd(bind(c.where, scope), parts);
    for (auto& p : parts) conjs.push_back({p, 0, -1});
    for (std::size_t i = 0; i < c.from.size(); ++i) {
        if (!c.from[i].on) continue;
        std::vector<ExprPtr> on;
        splitAnd(bind(c.from[i].on, scope), on);
        for (auto& p : on) conjs.push_back({p, 0, sources[i].join == JoinType::Left ? static_cast<int>(i) : -1});
    }
    for (auto& cj : conjs) cj.mask = exprMask(*cj.e, sources);

    std::vector<ExprPtr> selects;
    std::vector<std::string> names;
    for (const auto& rc : c.columns) {
        if (rc.star) {
            bool any = false;
            for (std::size_t k = 0; k < scope.cols.size(); ++k) {
                const auto& col = scope.cols[k];
                if (col.hidden || col.usingDup) continue;
                if (!rc.starTable.empty() && lower(col.table) != lower(rc.starTable)) continue;
                selects.push_back(slotExpr(static_cast<int>(k), 0, col.affinity));
                names.push_back(col.name);
                any = true;
            }
            if (!any && !rc.starTable.empty()) throw SqlError("no such table: " + rc.starTable);
            if (!any && sources.empty()) throw SqlError("no tables specified");
            continue;
        }
        selects.push_back(bind(rc.expr, scope));
        if (!rc.alias.empty())
            names.push_back(rc.alias);
        else if (rc.expr->kind == ExprKind::Column)
            names.push_back(rc.expr->name);
        else
            names.push_back(rc.expr->toString());
    }
    const auto visible = selects.size();

    std::vector<ExprPtr> groupBy;
    for (const auto& g : c.groupBy) {
        if (g->kind == ExprKind::Literal && g->value.type() == Type::Integer) {
            const auto k = g->value.intRef();
            if (k < 1 || k > static_cast<std::int64_t>(visible)) throw SqlError("GROUP BY term out of range");
            groupBy.push_back(selects[static_cast<std::size_t>(k - 1)]);
            continue;
        }
        groupBy.push_back(bind(g, scope));
    }
    ExprPtr having = bind(c.having, scope);

    bool hasAgg = !groupBy.empty() || having != nullptr;
    for (const auto& rc : c.columns)
        if (rc.expr && containsAggregate(*rc.expr)) hasAgg = true;
    if (orderBy != nullptr)
        for (const auto& t : *orderBy)
            if (containsAggregate(*t.expr)) hasAgg = true;
    for (const auto& g : groupBy)
        if (containsAggregate(*g)) throw SqlError("aggregate functions are not allowed in the GROUP BY clause");
    for (const auto& cj : conjs)
        if (containsAggregate(*cj.e)) throw SqlError("misuse of aggregate function in WHERE");

    // Resolve ORDER BY terms (output column, alias, or a new hidden sort key).
    struct OrderKey {
        int column = -1;
        ExprPtr expr;
        bool desc = false;
    };
    std::vector<OrderKey> orderKeys;
    if (orderBy != nullptr) {
        for (const auto& t : *orderBy) {
            OrderKey k;
            k.desc = t.desc;
            const auto& u = *t.expr;
            if (u.kind == ExprKind::Literal && u.value.type() == Type::Integer) {
                const auto n = u.value.intRef();
                if (n < 1 || n > static_cast<std::int64_t>(visible))
                    throw SqlError("ORDER BY term out of range - should be between 1 and " + std::to_string(visible));
                k.column = static_cast<int>(n - 1);
            } else {
                if (u.kind == ExprKind::Column && u.table.empty()) {
                    for (std::size_t j = 0; j < c.columns.size() && j < visible; ++j)
                        if (!c.columns[j].alias.empty() && lower(c.columns[j].alias) == lower(u.name)) {
                            k.column = static_cast<int>(j);
                            break;
                        }
                }
                if (k.column < 0) k.expr = bind(t.expr, scope);
            }
            orderKeys.push_back(std::move(k));
        }
    }

    // ---- aggregation rewrite ----
    std::vector<AggSpec> aggs;
    std::vector<int> aggAffinity;
    std::function<ExprPtr(const ExprPtr&)> rewrite = [&](const ExprPtr& e) -> ExprPtr {
        if (!e) return e;
        for (std::size_t k = 0; k < groupBy.size(); ++k)
            if (sameExpr(*e, *groupBy[k])) return slotExpr(static_cast<int>(k), 0, groupBy[k]->affinity);
        if (e->kind == ExprKind::Function && isAggregateName(e->name, e->args.size())) {
            AggSpec spec;
            spec.fn = e->name;
            spec.distinct = e->distinct;
            if (!e->star) {
                if (e->args.empty()) throw SqlError("wrong number of arguments to function " + e->name + "()");
                spec.arg = e->args[0];
                if (spec.distinct && e->args.size() != 1) throw SqlError("DISTINCT aggregates must have exactly one argument");
                if (spec.fn == "group_concat" && e->args.size() > 1) spec.sep = e->args[1];
                for (const auto& a : e->args)
                    if (containsAggregate(*a)) throw SqlError("misuse of aggregate function " + e->name + "()");
            } else if (spec.fn != "count") {
                throw SqlError("wrong number of arguments to function " + e->name + "()");
            }
            for (std::size_t k = 0; k < aggs.size(); ++k) {
                const auto& a = aggs[k];
                if (a.fn == spec.fn && a.distinct == spec.distinct &&
                    ((!a.arg && !spec.arg) || (a.arg && spec.arg && sameExpr(*a.arg, *spec.arg))) &&
                    ((!a.sep && !spec.sep) || (a.sep && spec.sep && sameExpr(*a.sep, *spec.sep))))
                    return slotExpr(static_cast<int>(groupBy.size() + k), 0, aggAffinity[k]);
            }
            const int aff = (spec.fn == "min" || spec.fn == "max") && spec.arg ? spec.arg->affinity : -1;
            aggs.push_back(spec);
            aggAffinity.push_back(aff);
            return slotExpr(static_cast<int>(groupBy.size() + aggs.size() - 1), 0, aff);
        }
        if (e->kind == ExprKind::Slot && e->depth == 0) {
            // Bare column in an aggregate query: SQLite returns the value from one of the rows.
            for (std::size_t k = 0; k < aggs.size(); ++k)
                if (aggs[k].fn == "any" && sameExpr(*aggs[k].arg, *e))
                    return slotExpr(static_cast<int>(groupBy.size() + k), 0, e->affinity);
            AggSpec spec;
            spec.fn = "any";
            spec.arg = e;
            aggs.push_back(spec);
            aggAffinity.push_back(e->affinity);
            return slotExpr(static_cast<int>(groupBy.size() + aggs.size() - 1), 0, e->affinity);
        }
        if (e->kind == ExprKind::Literal || e->kind == ExprKind::Slot) return e;
        auto out = std::make_shared<Expr>(*e);
        for (auto& a : out->args) a = rewrite(a);
        return out;
    };
    if (hasAgg) {
        for (auto& s : selects) s = rewrite(s);
        if (having) having = rewrite(having);
        for (auto& k : orderKeys)
            if (k.expr) k.expr = rewrite(k.expr);
    }
    // ORDER BY expressions that match a result column reuse it; others become hidden columns.
    for (auto& k : orderKeys) {
        if (k.column >= 0) continue;
        for (std::size_t j = 0; j < visible; ++j)
            if (sameExpr(*k.expr, *selects[j])) {
                k.column = static_cast<int>(j);
                break;
            }
        if (k.column < 0) {
            k.column = static_cast<int>(selects.size());
            selects.push_back(k.expr);
        }
    }

    // ---- join planning ----
    const int n = static_cast<int>(sources.size());
    auto bit = [](int s) { return 1ULL << s; };

    struct Access {
        OpPtr op;
        double rows = 1;
        double cost = 1;
        std::vector<int> consumed;
        bool param = false;
    };

    auto usesFor = [&](int s, std::uint64_t avail) {
        std::vector<Use> uses;
        const auto& src = sources[static_cast<std::size_t>(s)];
        if (!src.table) return uses;
        const int ncols = static_cast<int>(src.table->columns.size());
        for (std::size_t i = 0; i < conjs.size(); ++i) {
            const auto& cj = conjs[i];
            if (cj.applied) continue;
            if (src.join == JoinType::Left ? cj.owner != s : cj.owner != -1) continue;
            if ((cj.mask & bit(s)) == 0 || (cj.mask & ~(avail | bit(s))) != 0) continue;
            const auto& e = *cj.e;
            auto colOf = [&](const Expr& x) {
                if (x.kind != ExprKind::Slot || x.depth != 0) return -1;
                if (x.slot < src.offset || x.slot >= src.offset + src.width) return -1;
                int col = x.slot - src.offset;
                if (src.table->rowidAlias >= 0 && col == src.table->rowidAlias) col = ncols;
                return col;
            };
            auto otherOk = [&](const Expr& other, int col) {
                bool corr = false;
                const auto m = exprMask(other, sources, &corr);
                if (corr || (m & bit(s)) != 0 || (m & ~avail) != 0) return false;
                const int colAff = col == ncols ? static_cast<int>(Affinity::Integer)
                                                : static_cast<int>(src.table->columns[static_cast<std::size_t>(col)].affinity);
                const int oa = other.affinity;
                return oa < 0 || oa == colAff || (numericAff(oa) && numericAff(colAff));
            };
            if (e.kind == ExprKind::Binary && (e.name == "=" || e.name == "<" || e.name == "<=" || e.name == ">" || e.name == ">=")) {
                const int l = colOf(*e.args[0]);
                const int r = colOf(*e.args[1]);
                if (l >= 0 && otherOk(*e.args[1], l))
                    uses.push_back({static_cast<int>(i), l, e.name, e.args[1]});
                else if (r >= 0 && otherOk(*e.args[0], r))
                    uses.push_back({static_cast<int>(i), r, flip(e.name), e.args[0]});
            } else if (e.kind == ExprKind::Between && !e.negated) {
                const int l = colOf(*e.args[0]);
                if (l >= 0 && otherOk(*e.args[1], l) && otherOk(*e.args[2], l)) {
                    uses.push_back({static_cast<int>(i), l, ">=", e.args[1]});
                    uses.push_back({static_cast<int>(i), l, "<=", e.args[2]});
                }
            }
        }
        return uses;
    };

    auto planAccess = [&](int s, std::uint64_t avail, bool build) {
        Access best;
        const auto& src = sources[static_cast<std::size_t>(s)];
        const double N = src.rows;
        if (!src.table) {
            best.rows = N;
            best.cost = N;
            if (build) best.op = std::make_unique<SubqueryScan>(std::move(sources[static_cast<std::size_t>(s)].sub.op), src.offset, width);
            if (build && best.op) {
                best.op->estRows = N;
                best.op->estCost = N;
                best.op->detail = src.ref;
            }
            return best;
        }
        const auto uses = usesFor(s, avail);
        const int ncols = static_cast<int>(src.table->columns.size());
        const double logN = std::log2(N + 1);
        best.rows = N;
        best.cost = N;
        enum class Kind { Scan, RowidEq, RowidRange, Index } kind = Kind::Scan;
        const Use* rowEq = nullptr;
        const Use* rowLo = nullptr;
        const Use* rowHi = nullptr;
        std::shared_ptr<IndexInfo> bestIndex;
        std::vector<const Use*> bestEq;
        const Use* bestLo = nullptr;
        const Use* bestHi = nullptr;
        for (const auto& u : uses) {
            if (u.column != ncols) continue;
            if (u.op == "=")
                rowEq = &u;
            else if ((u.op == ">" || u.op == ">=") && !rowLo)
                rowLo = &u;
            else if ((u.op == "<" || u.op == "<=") && !rowHi)
                rowHi = &u;
        }
        if (rowEq != nullptr) {
            kind = Kind::RowidEq;
            best.rows = 1;
            best.cost = logN;
        } else if (rowLo != nullptr || rowHi != nullptr) {
            const double sel = (rowLo != nullptr && rowHi != nullptr) ? 1.0 / 9 : 1.0 / 3;
            best.rows = std::max(1.0, N * sel);
            best.cost = logN + best.rows;
            kind = Kind::RowidRange;
        }
        for (const auto& ix : src.table->indexes) {
            std::vector<const Use*> eqs;
            for (std::size_t k = 0; k < ix->columns.size(); ++k) {
                const Use* found = nullptr;
                for (const auto& u : uses)
                    if (u.column == ix->columns[k] && u.op == "=") {
                        found = &u;
                        break;
                    }
                if (found == nullptr) break;
                eqs.push_back(found);
            }
            const Use* lo = nullptr;
            const Use* hi = nullptr;
            if (eqs.size() < ix->columns.size()) {
                const int next = ix->columns[eqs.size()];
                for (const auto& u : uses) {
                    if (u.column != next) continue;
                    if ((u.op == ">" || u.op == ">=") && lo == nullptr) lo = &u;
                    if ((u.op == "<" || u.op == "<=") && hi == nullptr) hi = &u;
                }
            }
            if (eqs.empty() && lo == nullptr && hi == nullptr) continue;
            double rows = N;
            if (!eqs.empty()) {
                if (ix->avgRowsPerKey.size() >= eqs.size())
                    rows = ix->avgRowsPerKey[eqs.size() - 1];
                else if (ix->unique && eqs.size() == ix->columns.size())
                    rows = 1;
                else
                    rows = N / std::pow(10.0, static_cast<double>(eqs.size()));
            }
            if (lo != nullptr) rows /= 3;
            if (hi != nullptr) rows /= 3;
            rows = std::max(1.0, rows);
            const double cost = logN + rows * (1 + 0.5 * logN);
            if (cost < best.cost) {
                best.cost = cost;
                best.rows = rows;
                kind = Kind::Index;
                bestIndex = ix;
                bestEq = eqs;
                bestLo = lo;
                bestHi = hi;
            }
        }
        auto consume = [&](const Use* u, bool exact) {
            if (u == nullptr) return;
            if (avail != 0 || u->other) {
                bool corr = false;
                if ((exprMask(*u->other, sources, &corr) & ~0ULL) != 0) best.param = true;
            }
            if (exact) best.consumed.push_back(u->conj);
        };
        switch (kind) {
            case Kind::Scan: break;
            case Kind::RowidEq: consume(rowEq, true); break;
            case Kind::RowidRange:
                consume(rowLo, false);
                consume(rowHi, false);
                break;
            case Kind::Index:
                for (const auto* u : bestEq) consume(u, true);
                consume(bestLo, false);
                consume(bestHi, false);
                break;
        }
        if (!build) return best;
        auto describeUse = [&](const Use* u) {
            const auto cname = u->column == ncols ? std::string("rowid") : src.table->columns[static_cast<std::size_t>(u->column)].name;
            return cname + u->op + u->other->toString();
        };
        if (kind == Kind::Index) {
            auto op = std::make_unique<IndexScan>(src.table, bestIndex, src.offset, width);
            std::string d = src.table->name + " USING INDEX " + bestIndex->name + " (";
            bool firstPart = true;
            for (const auto* u : bestEq) {
                op->eq.push_back(u->other);
                d += (firstPart ? "" : " AND ") + describeUse(u);
                firstPart = false;
            }
            if (bestLo != nullptr) {
                op->lo = {bestLo->other, bestLo->op == ">="};
                d += (firstPart ? "" : " AND ") + describeUse(bestLo);
                firstPart = false;
            }
            if (bestHi != nullptr) {
                op->hi = {bestHi->other, bestHi->op == "<="};
                d += (firstPart ? "" : " AND ") + describeUse(bestHi);
            }
            op->detail = d + ")";
            best.op = std::move(op);
        } else {
            auto op = std::make_unique<TableScan>(src.table, src.offset, width);
            if (kind == Kind::RowidEq) {
                op->rowidEq = rowEq->other;
                op->name = "SEARCH";
                op->detail = src.table->name + " USING ROWID (" + describeUse(rowEq) + ")";
            } else if (kind == Kind::RowidRange) {
                std::string d = src.table->name + " USING ROWID RANGE (";
                if (rowLo != nullptr) {
                    op->lo = {rowLo->other, rowLo->op == ">="};
                    d += describeUse(rowLo);
                }
                if (rowHi != nullptr) {
                    op->hi = {rowHi->other, rowHi->op == "<="};
                    d += std::string(rowLo != nullptr ? " AND " : "") + describeUse(rowHi);
                }
                op->name = "SEARCH";
                op->detail = d + ")";
            } else {
                op->detail = src.table->name + (src.ref != src.table->name ? " AS " + src.ref : "");
            }
            best.op = std::move(op);
        }
        best.op->estRows = best.rows;
        best.op->estCost = best.cost;
        return best;
    };

    // Equality on the leading column of an analysed index: use its statistics instead of a guess.
    auto selectivityOf = [&](const Expr& e) {
        if (e.kind == ExprKind::Binary && e.name == "=") {
            for (int side = 0; side < 2; ++side) {
                const auto& col = *e.args[static_cast<std::size_t>(side)];
                const auto& other = *e.args[static_cast<std::size_t>(1 - side)];
                if (col.kind != ExprKind::Slot || col.depth != 0 || exprMask(other, sources) != 0) continue;
                const int si = sourceOfSlot(sources, col.slot);
                if (si < 0) continue;
                const auto& src = sources[static_cast<std::size_t>(si)];
                if (!src.table) continue;
                const int column = col.slot - src.offset;
                for (const auto& ix : src.table->indexes)
                    if (!ix->columns.empty() && ix->columns[0] == column && !ix->avgRowsPerKey.empty() && src.rows > 0)
                        return std::clamp(ix->avgRowsPerKey[0] / src.rows, 1e-6, 1.0);
            }
        }
        return conjSelectivity(e);
    };

    // Selectivity of the conjuncts that become applicable when s joins `avail`.
    auto stepSelectivity = [&](int s, std::uint64_t avail, const std::vector<int>& consumed) {
        double sel = 1;
        for (std::size_t i = 0; i < conjs.size(); ++i) {
            const auto& cj = conjs[i];
            if (cj.applied) continue;
            if (std::find(consumed.begin(), consumed.end(), static_cast<int>(i)) != consumed.end()) continue;
            if ((cj.mask & bit(s)) == 0 || (cj.mask & ~(avail | bit(s))) != 0) continue;
            if (cj.owner >= 0 && cj.owner != s) continue;
            sel *= selectivityOf(*cj.e);
        }
        return sel;
    };

    struct EquiKey {
        int conj;
        ExprPtr leftExpr;   // over already joined sources
        ExprPtr rightExpr;  // over the new source
    };
    auto equiKeys = [&](int s, std::uint64_t avail) {
        std::vector<EquiKey> keys;
        const auto& src = sources[static_cast<std::size_t>(s)];
        for (std::size_t i = 0; i < conjs.size(); ++i) {
            const auto& cj = conjs[i];
            if (cj.applied) continue;
            if (src.join == JoinType::Left ? cj.owner != s : cj.owner != -1) continue;
            const auto& e = *cj.e;
            if (e.kind != ExprKind::Binary || e.name != "=") continue;
            bool c1 = false;
            bool c2 = false;
            const auto m0 = exprMask(*e.args[0], sources, &c1);
            const auto m1 = exprMask(*e.args[1], sources, &c2);
            if (c1 || c2) continue;
            ExprPtr l;
            ExprPtr r;
            if (m0 == bit(s) && m1 != 0 && (m1 & ~avail) == 0) {
                r = e.args[0];
                l = e.args[1];
            } else if (m1 == bit(s) && m0 != 0 && (m0 & ~avail) == 0) {
                r = e.args[1];
                l = e.args[0];
            } else {
                continue;
            }
            // Hash equality must agree with SQL comparison: require matching affinity classes.
            const int la = l->affinity;
            const int ra = r->affinity;
            const bool ok = (numericAff(la) && numericAff(ra)) || (la == static_cast<int>(Affinity::Text) && ra == la);
            if (!ok) continue;
            keys.push_back({static_cast<int>(i), l, r});
        }
        return keys;
    };

    enum class Method { First, Param, Hash, Loop };
    struct StepPlan {
        Method method = Method::First;
        double cost = 0;
        double rows = 0;
    };
    auto evalStep = [&](int s, std::uint64_t avail, double leftRows) {
        StepPlan best;
        if (avail == 0) {
            auto a = planAccess(s, 0, false);
            best.method = Method::First;
            best.rows = std::max(1.0, a.rows * stepSelectivity(s, 0, a.consumed));
            best.cost = a.cost + best.rows;
            return best;
        }
        best.cost = std::numeric_limits<double>::max();
        auto p = planAccess(s, avail, false);
        if (p.param) {
            best.method = Method::Param;
            best.cost = leftRows * p.cost;
            best.rows = std::max(1.0, leftRows * p.rows * stepSelectivity(s, avail, p.consumed));
        }
        auto own = planAccess(s, 0, false);
        const double ownRows = std::max(1.0, own.rows * stepSelectivity(s, 0, own.consumed));
        if (!equiKeys(s, avail).empty()) {
            const double cost = own.cost + leftRows * 1.5 + ownRows;
            if (cost < best.cost) {
                best.method = Method::Hash;
                best.cost = cost;
                best.rows = std::max(leftRows, ownRows);  // key/foreign-key joins return about the larger side
            }
        }
        const double loopRows =
            std::max(1.0, leftRows * ownRows * (stepSelectivity(s, avail, {}) / std::max(1e-9, stepSelectivity(s, 0, {}))));
        const double loopCost = own.cost + leftRows * ownRows * 0.05;
        // Every row a step produces costs work later, so output rows are part of the cost.
        if (best.method != Method::First) best.cost += best.rows;
        if (loopCost + loopRows < best.cost) {
            best.method = Method::Loop;
            best.cost = loopCost + loopRows;
            best.rows = loopRows;
        }
        return best;
    };

    std::vector<int> order;
    bool fixedOrder = false;
    for (const auto& s : sources)
        if (s.join == JoinType::Left) fixedOrder = true;
    if (n <= 1 || fixedOrder) {
        for (int i = 0; i < n; ++i) order.push_back(i);
    } else if (n <= 10) {
        const std::size_t full = (1ULL << n);
        std::vector<double> cost(full, std::numeric_limits<double>::max());
        std::vector<double> rows(full, 0);
        std::vector<int> last(full, -1);
        std::vector<std::uint64_t> prev(full, 0);
        for (int s = 0; s < n; ++s) {
            const auto st = evalStep(s, 0, 1);
            cost[bit(s)] = st.cost;
            rows[bit(s)] = st.rows;
            last[bit(s)] = s;
        }
        for (std::uint64_t m = 1; m < full; ++m) {
            if (cost[m] == std::numeric_limits<double>::max()) continue;
            for (int s = 0; s < n; ++s) {
                if ((m & bit(s)) != 0) continue;
                const auto st = evalStep(s, m, rows[m]);
                const auto nm = m | bit(s);
                if (cost[m] + st.cost < cost[nm]) {
                    cost[nm] = cost[m] + st.cost;
                    rows[nm] = st.rows;
                    last[nm] = s;
                    prev[nm] = m;
                }
            }
        }
        std::uint64_t m = full - 1;
        while (m != 0) {
            order.push_back(last[m]);
            m = prev[m];
        }
        std::reverse(order.begin(), order.end());
    } else {
        std::uint64_t used = 0;
        double leftRows = 1;
        for (int step = 0; step < n; ++step) {
            int bestS = -1;
            StepPlan bestP;
            bestP.cost = std::numeric_limits<double>::max();
            for (int s = 0; s < n; ++s) {
                if ((used & bit(s)) != 0) continue;
                const auto st = evalStep(s, used, leftRows);
                if (st.cost < bestP.cost) {
                    bestP = st;
                    bestS = s;
                }
            }
            order.push_back(bestS);
            used |= bit(bestS);
            leftRows = bestP.rows;
        }
    }

    // ---- build the join tree ----
    OpPtr cur;
    std::uint64_t joined = 0;
    double curRows = 1;
    double totalCost = 0;
    auto newlyApplicable = [&](int s, std::uint64_t avail, bool ownOnly) {
        std::vector<int> out;
        for (std::size_t i = 0; i < conjs.size(); ++i) {
            const auto& cj = conjs[i];
            if (cj.applied || cj.consumed) continue;
            if (ownOnly ? cj.owner != s : cj.owner != -1) continue;
            if ((cj.mask & ~(avail | bit(s))) != 0) continue;
            if (!ownOnly && (cj.mask & bit(s)) == 0 && avail != 0) continue;
            out.push_back(static_cast<int>(i));
        }
        return out;
    };
    auto exprsOf = [&](const std::vector<int>& ids) {
        std::vector<ExprPtr> v;
        for (int id : ids) {
            conjs[static_cast<std::size_t>(id)].applied = true;
            v.push_back(conjs[static_cast<std::size_t>(id)].e);
        }
        return v;
    };
    for (std::size_t step = 0; step < order.size(); ++step) {
        const int s = order[step];
        const auto& src = sources[static_cast<std::size_t>(s)];
        if (step == 0) {
            auto a = planAccess(s, 0, true);
            for (int id : a.consumed) conjs[static_cast<std::size_t>(id)].consumed = true;
            cur = std::move(a.op);
            totalCost += a.cost;
            // Constant conjuncts and those on this source only.
            std::vector<int> ids;
            for (std::size_t i = 0; i < conjs.size(); ++i) {
                const auto& cj = conjs[i];
                if (cj.applied || cj.consumed || cj.owner != -1) continue;
                if ((cj.mask & ~bit(s)) == 0) ids.push_back(static_cast<int>(i));
            }
            curRows = std::max(1.0, a.rows * stepSelectivity(s, 0, a.consumed));
            if (!ids.empty()) {
                cur = std::make_unique<Filter>(std::move(cur), andAll(exprsOf(ids)));
                cur->estRows = curRows;
                cur->estCost = totalCost;
            }
            joined |= bit(s);
            continue;
        }
        const auto st = evalStep(s, joined, curRows);
        const bool left = src.join == JoinType::Left;
        OpPtr right;
        std::vector<int> joinIds;
        std::vector<int> postIds;
        if (st.method == Method::Param) {
            auto a = planAccess(s, joined, true);
            for (int id : a.consumed) conjs[static_cast<std::size_t>(id)].consumed = true;
            right = std::move(a.op);
        } else {
            auto a = planAccess(s, 0, true);
            for (int id : a.consumed) conjs[static_cast<std::size_t>(id)].consumed = true;
            right = std::move(a.op);
            // Conditions on this table alone are applied before the join (smaller hash table, visible in the plan).
            std::vector<int> own;
            for (std::size_t i = 0; i < conjs.size(); ++i) {
                const auto& cj = conjs[i];
                if (cj.applied || cj.consumed || cj.mask != bit(s)) continue;
                if (left ? cj.owner != s : cj.owner != -1) continue;
                own.push_back(static_cast<int>(i));
            }
            if (!own.empty()) {
                const double est = right->estRows * stepSelectivity(s, 0, a.consumed);
                right = std::make_unique<Filter>(std::move(right), andAll(exprsOf(own)));
                right->estRows = std::max(1.0, est);
                right->estCost = a.cost;
            }
        }
        if (left) {
            joinIds = newlyApplicable(s, joined, true);
            postIds = newlyApplicable(s, joined, false);
        } else {
            joinIds = newlyApplicable(s, joined, false);
        }
        const double stepCost = st.cost;
        totalCost += stepCost;
        if (st.method == Method::Hash) {
            auto keys = equiKeys(s, joined);
            std::vector<ExprPtr> lk;
            std::vector<ExprPtr> rk;
            std::vector<int> residual;
            for (const auto& k : keys) {
                lk.push_back(k.leftExpr);
                rk.push_back(k.rightExpr);
                conjs[static_cast<std::size_t>(k.conj)].applied = true;
            }
            for (int id : joinIds)
                if (!conjs[static_cast<std::size_t>(id)].applied) residual.push_back(id);
            cur = std::make_unique<HashJoin>(std::move(cur), std::move(right), lk, rk, andAll(exprsOf(residual)), left, src.offset,
                                             src.width);
        } else {
            cur = std::make_unique<NestedLoopJoin>(std::move(cur), std::move(right), andAll(exprsOf(joinIds)), left,
                                                   st.method == Method::Param, src.offset, src.width);
        }
        curRows = st.rows;
        cur->estRows = curRows;
        cur->estCost = totalCost;
        if (!postIds.empty()) {
            cur = std::make_unique<Filter>(std::move(cur), andAll(exprsOf(postIds)));
            cur->estRows = curRows;
            cur->estCost = totalCost;
        }
        joined |= bit(s);
    }
    if (!cur) {
        cur = std::make_unique<SingleRow>(width);
        cur->estRows = 1;
    }
    {
        std::vector<int> rest;
        for (std::size_t i = 0; i < conjs.size(); ++i)
            if (!conjs[i].applied && !conjs[i].consumed) rest.push_back(static_cast<int>(i));
        if (!rest.empty()) {
            cur = std::make_unique<Filter>(std::move(cur), andAll(exprsOf(rest)));
            cur->estRows = curRows;
            cur->estCost = totalCost;
        }
    }

    // ---- aggregate, project, distinct, sort, limit ----
    if (hasAgg) {
        const double groups = groupBy.empty() ? 1 : std::max(1.0, curRows / 10);
        cur = std::make_unique<HashAggregate>(std::move(cur), groupBy, aggs);
        totalCost += curRows;
        curRows = groups;
        cur->estRows = curRows;
        cur->estCost = totalCost;
        if (having) {
            cur = std::make_unique<Filter>(std::move(cur), having);
            curRows = std::max(1.0, curRows * 0.5);
            cur->estRows = curRows;
            cur->estCost = totalCost;
        }
    }
    cur = std::make_unique<Project>(std::move(cur), selects);
    cur->estRows = curRows;
    cur->estCost = totalCost;
    if (c.distinct) {
        cur = std::make_unique<Distinct>(std::move(cur), static_cast<int>(visible));
        cur->estRows = curRows;
        cur->estCost = totalCost;
    }
    if (!orderKeys.empty()) {
        std::vector<SortKey> keys;
        keys.reserve(orderKeys.size());
        for (const auto& k : orderKeys) keys.push_back({k.column, k.desc});
        cur = std::make_unique<Sort>(std::move(cur), std::move(keys));
        totalCost += curRows * std::log2(curRows + 1);
        cur->estRows = curRows;
        cur->estCost = totalCost;
    }
    if (selects.size() > visible) cur = std::make_unique<Trim>(std::move(cur), static_cast<int>(visible));
    if (limit) {
        Scope empty;
        empty.outer = outer;
        cur = std::make_unique<Limit>(std::move(cur), bind(limit, empty), offset ? bind(offset, empty) : nullptr);
        cur->estRows = curRows;
        cur->estCost = totalCost;
    }

    Planned p;
    p.op = std::move(cur);
    p.names = std::move(names);
    for (std::size_t i = 0; i < visible; ++i) p.affinities.push_back(selects[i]->kind == ExprKind::Slot ? selects[i]->affinity : -1);
    p.correlated = scope.usesOuter;
    return p;
}

}  // namespace tq
