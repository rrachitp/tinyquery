#pragma once

#include <functional>
#include <string>
#include <vector>

namespace tq {

struct BenchResult {
    std::string name;
    double ops = 0;
    double ms = 0;
    double opsPerSecond = 0;
};

// Runs the standard workload: bulk insert, autocommit inserts, point lookups (rowid and index),
// a full scan with aggregation, a range scan and a two-table join. `file` empty = a temporary file.
std::vector<BenchResult> runBenchmarks(std::size_t rows, const std::string& file,
                                       const std::function<void(const BenchResult&)>& progress = {});

}  // namespace tq
