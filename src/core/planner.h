#pragma once

#include "exec.h"

namespace tq {

struct Scope {
    struct Col {
        std::string table;  // reference name (alias or table name)
        std::string name;
        bool hidden = false;    // the rowid pseudo-column
        bool usingDup = false;  // right-hand column merged by USING/NATURAL
        int affinity = -1;
    };
    std::vector<Col> cols;
    Scope* outer = nullptr;
    Scope* flagParent = nullptr;  // derived tables mark the query that contains them as correlated
    bool usesOuter = false;
    const std::vector<std::pair<std::string, ExprPtr>>* aliases = nullptr;
};

struct Planned {
    OpPtr op;
    std::vector<std::string> names;
    std::vector<int> affinities;
    bool correlated = false;  // refers to columns of an enclosing query
};

class Planner {
public:
    Planner(Catalog& catalog, Txn& txn) : catalog_(catalog), txn_(txn) {}

    Planned select(const Select& s, Scope* outer, Scope* flagParent = nullptr);
    ExprPtr bind(const ExprPtr& e, Scope& scope);
    // Rows of one table as [columns..., rowid], filtered by `where` (uses indexes when possible).
    Planned tableRows(const std::shared_ptr<TableInfo>& t, const ExprPtr& where);
    static Scope tableScope(const TableInfo& t);
    double estimateRows(const TableInfo& t);

private:
    Planned core(const SelectCore& c, Scope* outer, Scope* flagParent, const std::vector<OrderTerm>* orderBy, const ExprPtr& limit,
                 const ExprPtr& offset);
    ExprPtr resolve(const Expr& col, Scope& scope);

    Catalog& catalog_;
    Txn& txn_;
    int aliasDepth_ = 0;
};

}  // namespace tq
