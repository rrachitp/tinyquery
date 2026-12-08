// tinyquery command-line tool: shell, one-off queries, sqllogictest runner and benchmarks.
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

#include "core/bench.h"
#include "core/database.h"
#include "core/parser.h"
#include "core/slt.h"

namespace {

void printResult(const tq::Result& r, bool machine) {
    if (machine) {
        for (const auto& row : r.rows) {
            for (std::size_t i = 0; i < row.size(); ++i) {
                if (i > 0) std::cout << '\t';
                const auto& v = row[i];
                std::cout << (v.isNull() ? std::string("\\N") : v.type() == tq::Type::Real ? tq::formatReal(v.realRef()) : v.asText());
            }
            std::cout << '\n';
        }
        std::cout << "\x1e\n";
        return;
    }
    if (!r.columns.empty()) {
        std::vector<std::size_t> w(r.columns.size());
        for (std::size_t i = 0; i < r.columns.size(); ++i) w[i] = r.columns[i].size();
        const std::size_t shown = std::min<std::size_t>(r.rows.size(), 200);
        for (std::size_t k = 0; k < shown; ++k)
            for (std::size_t i = 0; i < r.rows[k].size() && i < w.size(); ++i)
                w[i] = std::max(w[i], std::min<std::size_t>(40, r.rows[k][i].display().size()));
        for (std::size_t i = 0; i < r.columns.size(); ++i) std::cout << std::left << std::setw(static_cast<int>(w[i]) + 2) << r.columns[i];
        std::cout << '\n';
        for (std::size_t i = 0; i < r.columns.size(); ++i) std::cout << std::string(w[i], '-') << "  ";
        std::cout << '\n';
        for (std::size_t k = 0; k < shown; ++k) {
            for (std::size_t i = 0; i < r.rows[k].size() && i < w.size(); ++i) {
                auto s = r.rows[k][i].display();
                if (s.size() > 40) s = s.substr(0, 39) + "~";
                std::cout << std::left << std::setw(static_cast<int>(w[i]) + 2) << s;
            }
            std::cout << '\n';
        }
        if (r.rows.size() > shown) std::cout << "... " << (r.rows.size() - shown) << " more rows\n";
    }
    if (!r.message.empty()) std::cout << r.message << '\n';
    std::cout << "(" << r.rows.size() << " rows, " << std::fixed << std::setprecision(2) << r.ms << " ms)\n";
}

int usage() {
    std::cout << "tinyquery " << TINYQUERY_VERSION << " - a SQL database engine written from scratch\n\n"
              << "usage:\n"
              << "  tinyquery-cli shell <file.tq>            interactive SQL shell\n"
              << "  tinyquery-cli exec <file.tq> \"<sql>\"     run SQL (several statements allowed)\n"
              << "  tinyquery-cli batch <file.tq>            read statements from stdin, tab-separated output\n"
              << "  tinyquery-cli slt <file.test>...         run sqllogictest files\n"
              << "  tinyquery-cli bench [rows] [file]        storage and query benchmarks\n";
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    try {
        if (cmd == "slt") {
            std::uint64_t records = 0;
            std::uint64_t passed = 0;
            std::uint64_t skipped = 0;
            double secs = 0;
            bool verbose = false;
            for (int i = 2; i < argc; ++i) {
                if (std::strcmp(argv[i], "-v") == 0) {
                    verbose = true;
                    continue;
                }
                const auto rep = tq::runSlt(argv[i], verbose ? 50 : 3);
                std::cout << rep.file << ": " << rep.passed() << "/" << rep.records() << " passed (" << rep.queriesPassed << "/"
                          << rep.queries << " queries, " << rep.statementsPassed << "/" << rep.statements << " statements, " << rep.skipped
                          << " skipped) in " << std::fixed << std::setprecision(1) << rep.seconds << " s\n";
                for (const auto& f : rep.failures) std::cout << "  FAIL " << f << "\n";
                records += rep.records();
                passed += rep.passed();
                skipped += rep.skipped;
                secs += rep.seconds;
            }
            std::cout << "TOTAL " << passed << "/" << records << " records passed (" << std::setprecision(2)
                      << (records > 0 ? 100.0 * static_cast<double>(passed) / static_cast<double>(records) : 0.0) << "%), " << skipped
                      << " skipped, " << std::setprecision(1) << secs << " s\n";
            return passed == records ? 0 : 1;
        }
        if (cmd == "bench") {
            const std::size_t rows = argc > 2 ? static_cast<std::size_t>(std::stoull(argv[2])) : 100000;
            const std::string file = argc > 3 ? argv[3] : "";
            const auto results = tq::runBenchmarks(rows, file, [](const tq::BenchResult& b) {
                std::cout << std::left << std::setw(44) << b.name << std::right << std::setw(12) << std::fixed << std::setprecision(1)
                          << b.opsPerSecond << " ops/s  " << std::setw(9) << std::setprecision(1) << b.ms << " ms\n";
            });
            (void)results;
            return 0;
        }
        if (argc < 3) return usage();
        auto db = tq::Database::open(argv[2]);
        if (cmd == "exec") {
            if (argc < 4) return usage();
            for (const auto& r : db->executeScript(argv[3])) printResult(r, false);
            return 0;
        }
        if (cmd == "batch") {
            std::stringstream all;
            all << std::cin.rdbuf();
            for (const auto& stmt : tq::splitStatements(all.str())) {
                try {
                    printResult(db->execute(stmt), true);
                } catch (const std::exception& e) {
                    std::cout << "!ERROR " << e.what() << "\n\x1e\n";
                }
            }
            return 0;
        }
        if (cmd == "shell") {
            std::cout << "tinyquery " << TINYQUERY_VERSION << " shell. End statements with ';'. Type .quit to exit.\n";
            std::string buffer;
            std::string line;
            while (true) {
                std::cout << (buffer.empty() ? "tq> " : "...> ") << std::flush;
                if (!std::getline(std::cin, line)) break;
                if (buffer.empty() && (line == ".quit" || line == ".exit")) break;
                if (buffer.empty() && line == ".tables") {
                    for (const auto& t : db->tableNames()) std::cout << t << '\n';
                    continue;
                }
                buffer += line + "\n";
                if (line.find(';') == std::string::npos) continue;
                try {
                    for (const auto& r : db->executeScript(buffer)) printResult(r, false);
                } catch (const std::exception& e) {
                    std::cout << "Error: " << e.what() << '\n';
                }
                buffer.clear();
            }
            return 0;
        }
        return usage();
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
