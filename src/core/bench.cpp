#include "bench.h"

#include <chrono>
#include <filesystem>
#include <random>

#include "database.h"

namespace tq {

namespace {

double nowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

std::vector<BenchResult> runBenchmarks(std::size_t rows, const std::string& file, const std::function<void(const BenchResult&)>& progress) {
    namespace fs = std::filesystem;
    const std::string path =
        file.empty() ? (fs::temp_directory_path() / ("tinyquery-bench-" + std::to_string(std::random_device{}()) + ".tq")).string() : file;
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(path + "-wal", ec);
    std::vector<BenchResult> out;
    auto record = [&](const std::string& name, double ops, double ms) {
        BenchResult b{name, ops, ms, ms > 0 ? ops / (ms / 1000.0) : 0};
        out.push_back(b);
        if (progress) progress(b);
    };
    {
        auto db = Database::open(path);
        db->execute("CREATE TABLE users(id INTEGER PRIMARY KEY, name TEXT, age INTEGER, city TEXT, score REAL)");
        db->execute("CREATE TABLE orders(id INTEGER PRIMARY KEY, user_id INTEGER, amount REAL, status TEXT)");
        std::mt19937 rng(7);
        static const char* cities[] = {"Mumbai", "Pune", "Delhi", "Bengaluru", "Chennai", "Kolkata", "Hyderabad", "Jaipur"};
        double t0 = nowMs();
        db->execute("BEGIN");
        for (std::size_t i = 1; i <= rows; ++i) {
            db->execute("INSERT INTO users VALUES(" + std::to_string(i) + ", 'user" + std::to_string(i) + "', " +
                        std::to_string(18 + rng() % 60) + ", '" + cities[rng() % 8] + "', " +
                        std::to_string(static_cast<double>(rng() % 10000) / 100.0) + ")");
        }
        db->execute("COMMIT");
        record("insert rows (one transaction)", static_cast<double>(rows), nowMs() - t0);

        t0 = nowMs();
        db->execute("BEGIN");
        for (std::size_t i = 1; i <= rows; ++i) {
            db->execute("INSERT INTO orders VALUES(" + std::to_string(i) + ", " + std::to_string(1 + rng() % rows) + ", " +
                        std::to_string(static_cast<double>(rng() % 100000) / 100.0) + ", '" + (rng() % 4 == 0 ? "open" : "paid") + "')");
        }
        db->execute("COMMIT");
        record("insert orders (one transaction)", static_cast<double>(rows), nowMs() - t0);

        const std::size_t commits = 500;
        t0 = nowMs();
        for (std::size_t i = 0; i < commits; ++i)
            db->execute("UPDATE users SET score = score + 1 WHERE id = " + std::to_string(1 + rng() % rows));
        record("autocommit updates (fsync each)", static_cast<double>(commits), nowMs() - t0);

        const std::size_t lookups = std::max<std::size_t>(1000, rows / 10);
        t0 = nowMs();
        for (std::size_t i = 0; i < lookups; ++i) db->execute("SELECT name FROM users WHERE id = " + std::to_string(1 + rng() % rows));
        record("point lookup by rowid", static_cast<double>(lookups), nowMs() - t0);

        t0 = nowMs();
        db->execute("CREATE INDEX users_name ON users(name)");
        db->execute("CREATE INDEX orders_user ON orders(user_id)");
        record("build 2 indexes", static_cast<double>(2 * rows), nowMs() - t0);

        t0 = nowMs();
        for (std::size_t i = 0; i < lookups; ++i)
            db->execute("SELECT age FROM users WHERE name = 'user" + std::to_string(1 + rng() % rows) + "'");
        record("point lookup by secondary index", static_cast<double>(lookups), nowMs() - t0);

        t0 = nowMs();
        auto r = db->execute("SELECT city, count(*), avg(score) FROM users GROUP BY city");
        record("full scan + GROUP BY", static_cast<double>(rows), nowMs() - t0);

        t0 = nowMs();
        const std::size_t ranges = 200;
        for (std::size_t i = 0; i < ranges; ++i) {
            const auto lo = 1 + rng() % rows;
            db->execute("SELECT sum(score) FROM users WHERE id BETWEEN " + std::to_string(lo) + " AND " + std::to_string(lo + 1000));
        }
        record("rowid range scans (1000 rows)", static_cast<double>(ranges), nowMs() - t0);

        t0 = nowMs();
        r = db->execute(
            "SELECT u.city, sum(o.amount) FROM users u JOIN orders o ON o.user_id = u.id WHERE o.status = 'open' GROUP BY u.city");
        record("join + GROUP BY (planner's choice)", static_cast<double>(rows), nowMs() - t0);

        t0 = nowMs();
        db->execute("ANALYZE");
        record("ANALYZE", static_cast<double>(rows * 2), nowMs() - t0);
    }
    if (file.empty()) {
        fs::remove(path, ec);
        fs::remove(path + "-wal", ec);
    }
    return out;
}

}  // namespace tq
