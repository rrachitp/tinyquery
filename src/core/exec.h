#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast.h"
#include "btree.h"
#include "catalog.h"

namespace tq {

struct PlanNode {
    std::string op;
    std::string detail;
    double estRows = 0;
    double estCost = 0;
    std::uint64_t rows = 0;   // actual rows (EXPLAIN ANALYZE)
    std::uint64_t loops = 0;  // times the operator was (re)opened
    double ms = 0;            // inclusive time
    std::vector<PlanNode> children;
    [[nodiscard]] std::string text(bool analyze, int indent = 0) const;
};

struct ExecCtx {
    Txn* txn = nullptr;
    Catalog* catalog = nullptr;
    std::vector<const Row*> outer;  // rows of enclosing queries; back() is depth 1
    bool analyze = false;
    const std::atomic<bool>* interrupt = nullptr;
    std::uint64_t rowsRead = 0;
    std::uint64_t pageSteps = 0;
    void check() const;
};

struct ExecError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Op {
public:
    virtual ~Op() = default;
    void open(ExecCtx& ctx, const Row* params = nullptr);
    bool next(ExecCtx& ctx, Row& out);
    virtual void close() {
        for (auto& k : kids) k->close();
    }
    [[nodiscard]] PlanNode describe() const;

    std::string name;
    std::string detail;
    double estRows = 0;
    double estCost = 0;
    std::uint64_t rows = 0;
    std::uint64_t loops = 0;
    double ns = 0;
    int width = 0;  // columns in the rows this operator produces
    std::vector<std::unique_ptr<Op>> kids;

protected:
    virtual void doOpen(ExecCtx& ctx, const Row* params) = 0;
    virtual bool doNext(ExecCtx& ctx, Row& out) = 0;
};

using OpPtr = std::unique_ptr<Op>;

struct ValueHash {
    std::size_t operator()(const Value& v) const { return v.hash(); }
};
struct ValueEq {
    bool operator()(const Value& a, const Value& b) const { return Value::compare(a, b) == 0; }
};

// A compiled subquery used inside an expression.
struct SubPlan {
    OpPtr root;
    bool correlated = false;
    bool cached = false;
    Value scalar;
    bool exists = false;
    std::unordered_set<Value, ValueHash, ValueEq> set;
    bool setHasNull = false;
};

Value eval(const Expr& e, const Row& row, ExecCtx& ctx);
bool isTrue(const Expr& e, const Row& row, ExecCtx& ctx);
bool isAggregateName(std::string_view name, std::size_t argc);
bool likeMatch(std::string_view pattern, std::string_view text, bool glob, int escape);
Value castTo(const Value& v, const std::string& type);

// ---- Operators -------------------------------------------------------------------------------

struct SeekBound {
    ExprPtr expr;
    bool inclusive = true;
};

class TableScan : public Op {
public:
    TableScan(std::shared_ptr<TableInfo> t, int offset, int width);
    // Optional rowid constraints, evaluated against the parameter row.
    ExprPtr rowidEq;
    SeekBound lo, hi;

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    std::shared_ptr<TableInfo> table_;
    int offset_;
    std::unique_ptr<Cursor> cursor_;
    bool done_ = false;
    bool single_ = false;
    std::int64_t hiValue_ = 0;
    bool hasHi_ = false;
    bool hiInclusive_ = true;
};

class IndexScan : public Op {
public:
    IndexScan(std::shared_ptr<TableInfo> t, std::shared_ptr<IndexInfo> ix, int offset, int width);
    std::vector<ExprPtr> eq;  // values for the first index columns
    SeekBound lo, hi;         // range on the next column

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    std::shared_ptr<TableInfo> table_;
    std::shared_ptr<IndexInfo> index_;
    int offset_;
    std::unique_ptr<Cursor> cursor_;
    Row prefix_;
    Value hiValue_;
    bool hasHi_ = false;
    bool hasLo_ = false;
    bool done_ = false;
};

class SubqueryScan : public Op {  // FROM (SELECT ...) / views: places child rows at an offset
public:
    SubqueryScan(OpPtr child, int offset, int width);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    int offset_;
    std::vector<Row> rows_;
    std::size_t pos_ = 0;
};

class SingleRow : public Op {  // SELECT without FROM
public:
    explicit SingleRow(int width);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    bool done_ = false;
};

class ValuesOp : public Op {
public:
    explicit ValuesOp(std::vector<std::vector<ExprPtr>> values);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    std::vector<std::vector<ExprPtr>> rows_;
    std::size_t pos_ = 0;
};

class Filter : public Op {
public:
    Filter(OpPtr child, ExprPtr cond);
    ExprPtr cond;

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;
};

class NestedLoopJoin : public Op {
public:
    NestedLoopJoin(OpPtr left, OpPtr right, ExprPtr cond, bool leftJoin, bool parameterized, int rightOffset, int rightWidth);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    ExprPtr cond_;
    bool leftJoin_;
    bool parameterized_;
    int rOff_;
    int rWidth_;
    const Row* params_ = nullptr;
    std::vector<Row> inner_;  // materialised right side (non-parameterized)
    std::size_t innerPos_ = 0;
    Row left_;
    bool haveLeft_ = false;
    bool matched_ = false;
};

class HashJoin : public Op {
public:
    HashJoin(OpPtr left, OpPtr right, std::vector<ExprPtr> leftKeys, std::vector<ExprPtr> rightKeys, ExprPtr residual, bool leftJoin,
             int rightOffset, int rightWidth);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    std::vector<ExprPtr> lk_, rk_;
    ExprPtr residual_;
    bool leftJoin_;
    int rOff_;
    int rWidth_;
    std::unordered_map<Row, std::vector<Row>, RowHash, RowEq> table_;
    Row left_;
    bool haveLeft_ = false;
    bool matched_ = false;
    const std::vector<Row>* bucket_ = nullptr;
    std::size_t bucketPos_ = 0;
};

struct AggSpec {
    std::string fn;  // count, sum, total, avg, min, max, group_concat, any
    ExprPtr arg;     // null for count(*)
    ExprPtr sep;     // group_concat separator
    bool distinct = false;
};

class HashAggregate : public Op {
public:
    HashAggregate(OpPtr child, std::vector<ExprPtr> groupBy, std::vector<AggSpec> aggs);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    std::vector<ExprPtr> groupBy_;
    std::vector<AggSpec> aggs_;
    std::vector<Row> results_;
    std::size_t pos_ = 0;
};

class Project : public Op {
public:
    Project(OpPtr child, std::vector<ExprPtr> exprs);
    std::vector<ExprPtr> exprs;

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    Row in_;
};

class Distinct : public Op {
public:
    Distinct(OpPtr child, int keyWidth);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    int keyWidth_;
    std::unordered_set<Row, RowHash, RowEq> seen_;
};

struct SortKey {
    int column;
    bool desc;
};

class Sort : public Op {
public:
    Sort(OpPtr child, std::vector<SortKey> keys);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    std::vector<SortKey> keys_;
    std::vector<Row> rows_;
    std::size_t pos_ = 0;
};

class Limit : public Op {
public:
    Limit(OpPtr child, ExprPtr limit, ExprPtr offset);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    ExprPtr limit_, offset_;
    std::int64_t remaining_ = -1;
    std::int64_t skip_ = 0;
};

class Trim : public Op {
public:
    Trim(OpPtr child, int keep);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;
};

class SetOp : public Op {  // UNION [ALL], INTERSECT, EXCEPT
public:
    SetOp(OpPtr left, OpPtr right, CompoundOp op);

protected:
    void doOpen(ExecCtx& ctx, const Row* params) override;
    bool doNext(ExecCtx& ctx, Row& out) override;

private:
    CompoundOp op_;
    std::vector<Row> out_;
    std::size_t pos_ = 0;
    int stage_ = 0;
    std::unordered_set<Row, RowHash, RowEq> seen_;
};

}  // namespace tq
