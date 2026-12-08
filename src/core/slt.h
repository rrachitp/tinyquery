#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tq {

class Database;

std::string md5Hex(const std::string& data);

struct SltReport {
    std::string file;
    std::uint64_t statements = 0;
    std::uint64_t statementsPassed = 0;
    std::uint64_t queries = 0;
    std::uint64_t queriesPassed = 0;
    std::uint64_t skipped = 0;
    double seconds = 0;
    std::vector<std::string> failures;  // first few, with SQL and reason
    [[nodiscard]] std::uint64_t records() const { return statements + queries; }
    [[nodiscard]] std::uint64_t passed() const { return statementsPassed + queriesPassed; }
};

// Runs a sqllogictest file (https://sqlite.org/sqllogictest) against a fresh in-memory database.
// Directives "skipif sqlite" / "onlyif sqlite" are evaluated as if this engine were SQLite, because the
// expected results were produced by SQLite and tinyquery follows SQLite's semantics.
SltReport runSlt(const std::string& path, std::size_t maxFailures = 25, const std::function<bool()>& cancelled = {});

}  // namespace tq
