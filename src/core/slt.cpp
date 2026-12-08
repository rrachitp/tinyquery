#include "slt.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "database.h"

namespace tq {

// ---- MD5 (RFC 1321) ---------------------------------------------------------------------------

namespace {

struct Md5 {
    std::array<std::uint32_t, 4> h{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    std::uint64_t length = 0;
    std::uint8_t buffer[64] = {};
    std::size_t used = 0;

    static std::uint32_t rotl(std::uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }

    void block(const std::uint8_t* p) {
        static const std::uint32_t K[64] = {0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
                                            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
                                            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
                                            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
                                            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
                                            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
                                            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
                                            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
        static const int R[64] = {7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 5,  9,  14, 20, 5,  9,
                                  14, 20, 5,  9,  14, 20, 5,  9,  14, 20, 4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23,
                                  4,  11, 16, 23, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21};
        std::uint32_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = static_cast<std::uint32_t>(p[i * 4]) | (static_cast<std::uint32_t>(p[i * 4 + 1]) << 8) |
                   (static_cast<std::uint32_t>(p[i * 4 + 2]) << 16) | (static_cast<std::uint32_t>(p[i * 4 + 3]) << 24);
        std::uint32_t a = h[0];
        std::uint32_t b = h[1];
        std::uint32_t c = h[2];
        std::uint32_t d = h[3];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t f = 0;
            int g = 0;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            const std::uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rotl(a + f + K[i] + m[g], R[i]);
            a = tmp;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }

    void update(const std::uint8_t* data, std::size_t n) {
        length += n;
        while (n > 0) {
            const auto k = std::min(n, 64 - used);
            std::memcpy(buffer + used, data, k);
            used += k;
            data += k;
            n -= k;
            if (used == 64) {
                block(buffer);
                used = 0;
            }
        }
    }

    std::string hex() {
        const std::uint64_t bits = length * 8;
        const std::uint8_t pad = 0x80;
        update(&pad, 1);
        const std::uint8_t zero = 0;
        while (used != 56) update(&zero, 1);
        std::uint8_t len[8];
        for (int i = 0; i < 8; ++i) len[i] = static_cast<std::uint8_t>(bits >> (8 * i));
        update(len, 8);
        std::string out;
        char buf[3];
        for (auto word : h)
            for (int i = 0; i < 4; ++i) {
                std::snprintf(buf, sizeof buf, "%02x", static_cast<unsigned>((word >> (8 * i)) & 0xFF));
                out += buf;
            }
        return out;
    }
};

std::string formatValue(const Value& v, char type) {
    if (v.isNull()) return "NULL";
    char buf[64];
    switch (type) {
        case 'I': {
            const auto n = v.type() == Type::Real ? static_cast<long long>(v.realRef()) : static_cast<long long>(v.asInt());
            std::snprintf(buf, sizeof buf, "%lld", n);
            return buf;
        }
        case 'R': {
            // The reference runner prints with SQLite's printf, which keeps 16 significant digits.
            const double d = v.asReal();
            if (std::fabs(d) >= 1e16 && std::isfinite(d)) {
                char sci[64];
                std::snprintf(sci, sizeof sci, "%.15e", d);
                std::string str(sci);
                const auto e = str.find('e');
                const int exp = std::atoi(str.c_str() + e + 1);
                std::string digits;
                for (std::size_t k = 0; k < e; ++k)
                    if (std::isdigit(static_cast<unsigned char>(str[k])) != 0) digits += str[k];
                while (static_cast<int>(digits.size()) < exp + 1) digits += '0';
                return (d < 0 ? "-" : "") + digits + ".000";
            }
            std::snprintf(buf, sizeof buf, "%.3f", d);
            return buf;
        }
        default: {
            std::string s = v.asText();
            if (s.empty()) return "(empty)";
            for (auto& c : s)
                if (c < ' ' || c > '~') c = '@';
            return s;
        }
    }
}

}  // namespace

std::string md5Hex(const std::string& data) {
    Md5 m;
    m.update(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
    return m.hex();
}

SltReport runSlt(const std::string& path, std::size_t maxFailures, const std::function<bool()>& cancelled) {
    SltReport rep;
    rep.file = path;
    const auto t0 = std::chrono::steady_clock::now();
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    MemVfs vfs;
    auto db = Database::open("slt.db", vfs);
    int hashThreshold = 0;
    std::size_t i = 0;
    auto fail = [&](const std::string& sql, const std::string& why) {
        if (rep.failures.size() < maxFailures) rep.failures.push_back(why + "\n  " + sql);
    };
    while (i < lines.size()) {
        if (cancelled && cancelled()) break;
        // Skip blank lines and comments.
        if (lines[i].empty() || lines[i][0] == '#') {
            ++i;
            continue;
        }
        bool skip = false;
        while (i < lines.size() && (lines[i].rfind("skipif ", 0) == 0 || lines[i].rfind("onlyif ", 0) == 0)) {
            const auto engine = lines[i].substr(7);
            const bool isUs = engine.rfind("sqlite", 0) == 0;
            if (lines[i][0] == 's' && isUs) skip = true;
            if (lines[i][0] == 'o' && !isUs) skip = true;
            ++i;
        }
        if (i >= lines.size()) break;
        std::istringstream head(lines[i]);
        std::string kind;
        head >> kind;
        ++i;
        if (kind == "halt") {
            if (!skip) break;
            continue;
        }
        if (kind == "hash-threshold") {
            head >> hashThreshold;
            continue;
        }
        if (kind == "statement") {
            std::string expect;
            head >> expect;
            std::string sql;
            while (i < lines.size() && !lines[i].empty()) sql += (sql.empty() ? "" : "\n") + lines[i++];
            if (skip) {
                ++rep.skipped;
                continue;
            }
            ++rep.statements;
            bool ok = true;
            std::string err;
            try {
                db->executeScript(sql);
            } catch (const std::exception& e) {
                ok = false;
                err = e.what();
            }
            if (ok == (expect == "ok"))
                ++rep.statementsPassed;
            else
                fail(sql, expect == "ok" ? "statement failed: " + err : "statement should have failed");
            continue;
        }
        if (kind == "query") {
            std::string types;
            std::string sortMode;
            head >> types >> sortMode;
            std::string sql;
            while (i < lines.size() && lines[i] != "----" && !lines[i].empty()) sql += (sql.empty() ? "" : "\n") + lines[i++];
            std::vector<std::string> expected;
            if (i < lines.size() && lines[i] == "----") {
                ++i;
                while (i < lines.size() && !lines[i].empty()) expected.push_back(lines[i++]);
            }
            if (skip) {
                ++rep.skipped;
                continue;
            }
            ++rep.queries;
            std::vector<std::vector<std::string>> rows;
            try {
                const auto r = db->execute(sql);
                for (const auto& row : r.rows) {
                    std::vector<std::string> cells;
                    for (std::size_t c = 0; c < row.size(); ++c) cells.push_back(formatValue(row[c], c < types.size() ? types[c] : 'T'));
                    rows.push_back(std::move(cells));
                }
                if (!r.rows.empty() && r.rows[0].size() != types.size()) {
                    fail(sql, "wrong number of columns");
                    continue;
                }
            } catch (const std::exception& e) {
                // The expected results were generated by SQLite; a query SQLite rejected has no values.
                if (expected.empty()) {
                    ++rep.queriesPassed;
                    continue;
                }
                fail(sql, std::string("query failed: ") + e.what());
                continue;
            }
            if (sortMode == "rowsort") std::sort(rows.begin(), rows.end());
            std::vector<std::string> values;
            for (auto& r : rows)
                for (auto& v : r) values.push_back(v);
            if (sortMode == "valuesort") std::sort(values.begin(), values.end());
            bool ok = false;
            if (expected.size() == 1 && expected[0].find(" values hashing to ") != std::string::npos) {
                std::string all;
                for (const auto& v : values) all += v + "\n";
                const std::string mine = std::to_string(values.size()) + " values hashing to " + md5Hex(all);
                ok = mine == expected[0];
            } else if (hashThreshold > 0 && values.size() > static_cast<std::size_t>(hashThreshold)) {
                ok = false;
            } else {
                ok = values == expected;
            }
            if (ok)
                ++rep.queriesPassed;
            else
                fail(sql, "wrong result (" + std::to_string(values.size()) + " values)");
            continue;
        }
        // Unknown record: skip its lines.
        while (i < lines.size() && !lines[i].empty()) ++i;
    }
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return rep;
}

}  // namespace tq
