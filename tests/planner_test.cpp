#include <gtest/gtest.h>

#include <functional>

#include "core/database.h"

using namespace tq;

namespace {

bool planHas(const PlanNode& n, const std::string& op, const std::string& detailPart = {}) {
    if (n.op == op && (detailPart.empty() || n.detail.find(detailPart) != std::string::npos)) return true;
    for (const auto& c : n.children)
        if (planHas(c, op, detailPart)) return true;
    return false;
}

PlanNode plan(Database& db, const std::string& sql) {
    return *db.execute("EXPLAIN " + sql).plan;
}

std::unique_ptr<Database> sample(MemVfs& vfs) {
    auto db = Database::open("plan.tq", vfs);
    db->executeScript(
        "CREATE TABLE big(id INTEGER PRIMARY KEY, k INT, v TEXT); CREATE TABLE small(id INTEGER PRIMARY KEY, big_id INT, tag TEXT);");
    db->execute("BEGIN");
    for (int i = 1; i <= 3000; ++i)
        db->execute("INSERT INTO big VALUES(" + std::to_string(i) + ", " + std::to_string(i % 300) + ", 'v" + std::to_string(i) + "')");
    for (int i = 1; i <= 50; ++i) db->execute("INSERT INTO small VALUES(" + std::to_string(i) + ", " + std::to_string(i * 7) + ", 't')");
    db->execute("COMMIT");
    return db;
}

}  // namespace

TEST(Planner, UsesRowidAndSecondaryIndexes) {
    MemVfs vfs;
    auto db = sample(vfs);
    EXPECT_TRUE(planHas(plan(*db, "SELECT * FROM big WHERE id = 42"), "SEARCH", "USING ROWID"));
    EXPECT_TRUE(planHas(plan(*db, "SELECT * FROM big WHERE k = 7"), "SCAN"));
    db->execute("CREATE INDEX big_k ON big(k)");
    EXPECT_TRUE(planHas(plan(*db, "SELECT * FROM big WHERE k = 7"), "SEARCH", "USING INDEX big_k"));
    EXPECT_TRUE(planHas(plan(*db, "SELECT * FROM big WHERE k > 7 AND k < 10"), "SEARCH", "big_k"));
    EXPECT_EQ(db->execute("SELECT count(*) FROM big WHERE k > 7 AND k < 10").rows[0][0].intRef(), 20);
}

TEST(Planner, ChoosesJoinMethodsAndOrder) {
    MemVfs vfs;
    auto db = sample(vfs);
    // Joining on big's rowid: look rows up by rowid for each small row.
    const auto p1 = plan(*db, "SELECT * FROM big JOIN small ON small.big_id = big.id");
    EXPECT_TRUE(planHas(p1, "SEARCH", "USING ROWID"));
    // No usable index on big.k: a hash join is cheaper than a nested loop.
    const auto p2 = plan(*db, "SELECT * FROM big b1 JOIN big b2 ON b1.k = b2.k WHERE b1.id < 100");
    EXPECT_TRUE(planHas(p2, "HASH JOIN"));
    EXPECT_EQ(db->execute("SELECT count(*) FROM big b1 JOIN big b2 ON b1.k = b2.k WHERE b1.id < 100").rows[0][0].intRef(), 99 * 10);
}

TEST(Planner, ExplainAnalyzeReportsActualRows) {
    MemVfs vfs;
    auto db = sample(vfs);
    const auto r = db->execute("EXPLAIN ANALYZE SELECT count(*) FROM big WHERE k = 5");
    ASSERT_TRUE(r.plan.has_value());
    EXPECT_TRUE(r.analyzed);
    std::function<std::uint64_t(const PlanNode&)> scanRows = [&](const PlanNode& n) -> std::uint64_t {
        if (n.op == "SCAN") return n.rows;
        for (const auto& c : n.children)
            if (auto v = scanRows(c)) return v;
        return 0;
    };
    EXPECT_EQ(scanRows(*r.plan), 3000U);
}

TEST(Planner, AnalyzeStatisticsChangeEstimates) {
    MemVfs vfs;
    auto db = sample(vfs);
    db->execute("CREATE INDEX big_k ON big(k)");
    const auto before = plan(*db, "SELECT * FROM big WHERE k = 3");
    db->execute("ANALYZE");
    const auto after = plan(*db, "SELECT * FROM big WHERE k = 3");
    std::function<double(const PlanNode&)> searchRows = [&](const PlanNode& n) -> double {
        if (n.op == "SEARCH") return n.estRows;
        for (const auto& c : n.children)
            if (auto v = searchRows(c); v > 0) return v;
        return 0;
    };
    EXPECT_NE(searchRows(before), searchRows(after));
    EXPECT_DOUBLE_EQ(searchRows(after), 10.0);  // 3000 rows / 300 distinct keys
}
