#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "value.h"

namespace tq {

struct Select;
struct Expr;
struct SubPlan;
using ExprPtr = std::shared_ptr<Expr>;
using SelectPtr = std::shared_ptr<Select>;

enum class ExprKind {
    Literal,
    Column,    // [table.]name
    Unary,     // op: "-", "+", "~", "NOT"
    Binary,    // op: arithmetic, comparison, AND, OR, ||, IS, IS NOT
    Between,   // args: value, low, high
    InList,    // args[0] value, args[1..] list
    InSelect,  // args[0] value, select
    Exists,    // select
    Subquery,  // scalar select
    Function,  // name(args), aggregates included
    Case,      // args: [base?] when/then pairs ... [else?]; flags tell which are present
    Cast,      // args[0], typeName
    IsNull,    // args[0]; negated for NOTNULL
    Like,      // args: value, pattern [, escape]; glob for GLOB
    // Produced by the planner only:
    Slot,    // value at position `slot` of the row at scope depth `depth`
    AggRef,  // result of aggregate number `slot`
};

struct Expr {
    ExprKind kind = ExprKind::Literal;
    Value value;        // Literal
    std::string table;  // Column qualifier
    std::string name;   // Column name, function name, operator, cast type
    std::vector<ExprPtr> args;
    SelectPtr select;       // InSelect, Exists, Subquery
    bool negated = false;   // NOT IN, NOT BETWEEN, NOT LIKE, NOT EXISTS, NOTNULL
    bool distinct = false;  // COUNT(DISTINCT x)
    bool star = false;      // COUNT(*)
    bool hasBase = false;   // CASE x WHEN ...
    bool hasElse = false;
    bool glob = false;
    int slot = -1;                 // Slot / AggRef
    int depth = 0;                 // Slot: 0 = current row, 1 = enclosing query, ...
    int affinity = -1;             // Slot from a table column / CAST: the column affinity (see value.h)
    std::shared_ptr<SubPlan> sub;  // compiled subquery (planner)
    [[nodiscard]] std::string toString() const;
};

ExprPtr makeLiteral(Value v);
ExprPtr makeColumn(std::string table, std::string name);
ExprPtr makeBinary(std::string op, ExprPtr l, ExprPtr r);
ExprPtr makeUnary(std::string op, ExprPtr e);
bool sameExpr(const Expr& a, const Expr& b);

struct ResultColumn {
    ExprPtr expr;  // null for * / table.*
    std::string alias;
    bool star = false;
    std::string starTable;  // for t.*
};

enum class JoinType { Inner, Left, Cross };

struct FromItem {
    std::string table;  // empty for subqueries
    std::string alias;
    SelectPtr subquery;
    JoinType join = JoinType::Inner;  // how this item joins the items before it
    ExprPtr on;
    std::vector<std::string> usingCols;
    bool natural = false;
    [[nodiscard]] std::string refName() const { return alias.empty() ? table : alias; }
};

struct SelectCore {
    bool distinct = false;
    std::vector<ResultColumn> columns;
    std::vector<FromItem> from;
    ExprPtr where;
    std::vector<ExprPtr> groupBy;
    ExprPtr having;
    std::vector<std::vector<ExprPtr>> values;  // VALUES (...), (...)
};

enum class CompoundOp { Union, UnionAll, Intersect, Except };

struct OrderTerm {
    ExprPtr expr;
    bool desc = false;
};

struct Select {
    std::vector<SelectCore> cores;
    std::vector<CompoundOp> ops;  // between cores
    std::vector<OrderTerm> orderBy;
    ExprPtr limit;
    ExprPtr offset;
};

struct ColumnDef {
    std::string name;
    std::string type;
    bool primaryKey = false;
    bool notNull = false;
    bool unique = false;
    bool autoincrement = false;
    ExprPtr defaultValue;
};

enum class StmtKind {
    Select,
    Insert,
    Update,
    Delete,
    CreateTable,
    CreateIndex,
    CreateView,
    Drop,
    Begin,
    Commit,
    Rollback,
    Analyze,
    Checkpoint,
    Reindex,
};

struct Statement {
    StmtKind kind = StmtKind::Select;
    bool explain = false;
    bool explainAnalyze = false;
    SelectPtr select;  // SELECT, INSERT ... SELECT, CREATE VIEW AS, CREATE TABLE AS
    // INSERT / UPDATE / DELETE / CREATE
    std::string table;
    std::vector<std::string> columns;          // INSERT column list, CREATE INDEX columns
    std::vector<std::vector<ExprPtr>> values;  // INSERT VALUES
    bool orReplace = false;
    bool orIgnore = false;
    std::vector<std::pair<std::string, ExprPtr>> assignments;  // UPDATE
    ExprPtr where;
    // CREATE
    std::string name;
    std::vector<ColumnDef> columnDefs;
    std::vector<std::string> tablePrimaryKey;
    std::vector<std::vector<std::string>> tableUnique;
    bool ifNotExists = false;
    bool ifExists = false;
    bool unique = false;
    std::string dropKind;  // TABLE, INDEX, VIEW
    std::string sql;       // original text (stored in the catalog)
};

}  // namespace tq
