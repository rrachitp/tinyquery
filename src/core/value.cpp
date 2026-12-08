#include "value.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>

namespace tq {

namespace {

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// Parses the longest numeric prefix of s. Returns false when no digits were found.
bool numericPrefix(std::string_view s, Value& out, bool& whole) {
    std::size_t i = 0;
    while (i < s.size() && isSpace(s[i])) ++i;
    const std::size_t start = i;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
    const std::size_t digitsStart = i;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) ++i;
    bool isReal = false;
    std::size_t intDigits = i - digitsStart;
    std::size_t fracDigits = 0;
    if (i < s.size() && s[i] == '.') {
        std::size_t j = i + 1;
        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) != 0) ++j;
        fracDigits = j - i - 1;
        if (intDigits > 0 || fracDigits > 0) {
            isReal = true;
            i = j;
        }
    }
    if (intDigits == 0 && fracDigits == 0) {
        whole = false;
        return false;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        std::size_t j = i + 1;
        if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
        const std::size_t expStart = j;
        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) != 0) ++j;
        if (j > expStart) {
            isReal = true;
            i = j;
        }
    }
    const std::string token(s.substr(start, i - start));
    std::size_t k = i;
    while (k < s.size() && isSpace(s[k])) ++k;
    whole = k == s.size();
    if (!isReal) {
        errno = 0;
        char* end = nullptr;
        const long long v = std::strtoll(token.c_str(), &end, 10);
        if (errno == ERANGE) {
            out = Value::real(std::strtod(token.c_str(), nullptr));
        } else {
            out = Value::integer(v);
        }
        return true;
    }
    out = Value::real(std::strtod(token.c_str(), nullptr));
    return true;
}

int typeRank(Type t) {
    switch (t) {
        case Type::Null: return 0;
        case Type::Integer:
        case Type::Real: return 1;
        case Type::Text: return 2;
        case Type::Blob: return 3;
    }
    return 0;
}

int compareNumbers(const Value& a, const Value& b) {
    if (a.type() == Type::Integer && b.type() == Type::Integer) {
        const auto x = a.intRef();
        const auto y = b.intRef();
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (a.type() == Type::Integer && b.type() == Type::Real) return -compareNumbers(b, a);
    if (a.type() == Type::Real && b.type() == Type::Integer) {
        const double x = a.realRef();
        const auto y = b.intRef();
        if (std::isnan(x)) return -1;
        if (x < -9.2233720368547758e18) return -1;
        if (x >= 9.2233720368547758e18) return 1;
        const auto xi = static_cast<std::int64_t>(x);
        if (xi < y) return -1;
        if (xi > y) return 1;
        const double frac = x - static_cast<double>(xi);
        return frac < 0 ? -1 : (frac > 0 ? 1 : 0);
    }
    const double x = a.realRef();
    const double y = b.realRef();
    return x < y ? -1 : (x > y ? 1 : 0);
}

constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();

bool addOverflow(std::int64_t a, std::int64_t b, std::int64_t& r) {
    if ((b > 0 && a > kMax - b) || (b < 0 && a < kMin - b)) return true;
    r = a + b;
    return false;
}
bool subOverflow(std::int64_t a, std::int64_t b, std::int64_t& r) {
    if ((b < 0 && a > kMax + b) || (b > 0 && a < kMin + b)) return true;
    r = a - b;
    return false;
}
bool mulOverflow(std::int64_t a, std::int64_t b, std::int64_t& r) {
    if (a == 0 || b == 0) {
        r = 0;
        return false;
    }
    if (a > 0) {
        if (b > 0 ? a > kMax / b : b < kMin / a) return true;
    } else {
        if (b > 0 ? a < kMin / b : (a < -kMax || b < kMax / a)) return true;
    }
    r = a * b;
    return false;
}

}  // namespace

bool parseNumber(std::string_view s, Value& out) {
    bool whole = false;
    Value v;
    if (!numericPrefix(s, v, whole) || !whole) return false;
    out = v;
    return true;
}

std::string formatReal(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "Inf" : "-Inf";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.15g", v);
    std::string s(buf);
    // Round-trip check like SQLite: use more digits only when needed.
    if (std::strtod(s.c_str(), nullptr) != v) {
        std::snprintf(buf, sizeof buf, "%.17g", v);
        s = buf;
    }
    const auto e = s.find_first_of("eE");
    if (e == std::string::npos) {
        if (s.find('.') == std::string::npos) s += ".0";
    } else if (s.find('.') == std::string::npos) {
        s.insert(e, ".0");
    }
    return s;
}

std::int64_t Value::asInt() const {
    switch (type()) {
        case Type::Null: return 0;
        case Type::Integer: return intRef();
        case Type::Real: {
            const double d = realRef();
            if (std::isnan(d)) return 0;
            if (d <= -9.2233720368547758e18) return std::numeric_limits<std::int64_t>::min();
            if (d >= 9.2233720368547758e18) return std::numeric_limits<std::int64_t>::max();
            return static_cast<std::int64_t>(d);
        }
        case Type::Text: {
            Value v;
            bool whole = false;
            if (!numericPrefix(textRef(), v, whole)) return 0;
            return v.asInt();
        }
        case Type::Blob: {
            const auto& b = blobRef().bytes;
            return Value::text(std::string(b.begin(), b.end())).asInt();
        }
    }
    return 0;
}

double Value::asReal() const {
    switch (type()) {
        case Type::Null: return 0;
        case Type::Integer: return static_cast<double>(intRef());
        case Type::Real: return realRef();
        case Type::Text: {
            Value v;
            bool whole = false;
            if (!numericPrefix(textRef(), v, whole)) return 0;
            return v.asReal();
        }
        case Type::Blob: {
            const auto& b = blobRef().bytes;
            return Value::text(std::string(b.begin(), b.end())).asReal();
        }
    }
    return 0;
}

std::string Value::asText() const {
    switch (type()) {
        case Type::Null: return {};
        case Type::Integer: return std::to_string(intRef());
        case Type::Real: return formatReal(realRef());
        case Type::Text: return textRef();
        case Type::Blob: {
            const auto& b = blobRef().bytes;
            return {b.begin(), b.end()};
        }
    }
    return {};
}

std::string Value::display() const {
    if (isNull()) return "NULL";
    if (type() == Type::Blob) {
        static const char* hex = "0123456789ABCDEF";
        std::string s = "x'";
        for (auto byte : blobRef().bytes) {
            s += hex[byte >> 4];
            s += hex[byte & 15];
        }
        return s + "'";
    }
    return asText();
}

std::string Value::typeName() const {
    switch (type()) {
        case Type::Null: return "null";
        case Type::Integer: return "integer";
        case Type::Real: return "real";
        case Type::Text: return "text";
        case Type::Blob: return "blob";
    }
    return "null";
}

int Value::truth() const {
    switch (type()) {
        case Type::Null: return -1;
        case Type::Integer: return intRef() != 0 ? 1 : 0;
        case Type::Real: return realRef() != 0.0 ? 1 : 0;
        default: return asReal() != 0.0 ? 1 : 0;
    }
}

std::size_t Value::hash() const {
    switch (type()) {
        case Type::Null: return 0x9e3779b9U;
        case Type::Integer: return std::hash<double>()(static_cast<double>(intRef()));
        case Type::Real: {
            const double d = realRef();
            return std::hash<double>()(d == 0.0 ? 0.0 : d);
        }
        case Type::Text: return std::hash<std::string>()(textRef()) ^ 0x51ed27U;
        case Type::Blob: {
            const auto& b = blobRef().bytes;
            return std::hash<std::string>()(std::string(b.begin(), b.end())) ^ 0x2545F491U;
        }
    }
    return 0;
}

int Value::compare(const Value& a, const Value& b) {
    const int ra = typeRank(a.type());
    const int rb = typeRank(b.type());
    if (ra != rb) return ra < rb ? -1 : 1;
    switch (a.type()) {
        case Type::Null: return 0;
        case Type::Integer:
        case Type::Real: return compareNumbers(a, b);
        case Type::Text: {
            const int c = a.textRef().compare(b.textRef());
            return c < 0 ? -1 : (c > 0 ? 1 : 0);
        }
        case Type::Blob: {
            const auto& x = a.blobRef().bytes;
            const auto& y = b.blobRef().bytes;
            if (x < y) return -1;
            return x == y ? 0 : 1;
        }
    }
    return 0;
}

std::size_t RowHash::operator()(const Row& r) const {
    std::size_t h = 1469598103934665603ULL;
    for (const auto& v : r) h = (h ^ v.hash()) * 1099511628211ULL;
    return h;
}

bool RowEq::operator()(const Row& a, const Row& b) const {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (Value::compare(a[i], b[i]) != 0) return false;
    return true;
}

Affinity affinityOf(std::string_view declared) {
    std::string t(declared);
    std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (t.find("INT") != std::string::npos) return Affinity::Integer;
    if (t.find("CHAR") != std::string::npos || t.find("CLOB") != std::string::npos || t.find("TEXT") != std::string::npos)
        return Affinity::Text;
    if (t.empty() || t.find("BLOB") != std::string::npos) return Affinity::Blob;
    if (t.find("REAL") != std::string::npos || t.find("FLOA") != std::string::npos || t.find("DOUB") != std::string::npos)
        return Affinity::Real;
    return Affinity::Numeric;
}

Value applyAffinity(Value v, Affinity a) {
    switch (a) {
        case Affinity::Blob: return v;
        case Affinity::Text:
            if (v.isNumeric()) return Value::text(v.asText());
            return v;
        case Affinity::Integer:
        case Affinity::Numeric:
        case Affinity::Real: {
            if (v.type() == Type::Text) {
                Value n;
                if (parseNumber(v.textRef(), n))
                    v = n;
                else
                    return v;
            }
            if (a == Affinity::Real && v.type() == Type::Integer) return Value::real(static_cast<double>(v.intRef()));
            if (a != Affinity::Real && v.type() == Type::Real) {
                const double d = v.realRef();
                if (std::isfinite(d) && d == std::floor(d) && std::abs(d) < 9.0e15) return Value::integer(static_cast<std::int64_t>(d));
            }
            return v;
        }
    }
    return v;
}

Value toNumeric(const Value& a) {
    if (a.isNumeric() || a.isNull()) return a;
    Value v;
    bool whole = false;
    const std::string s = a.asText();
    if (!numericPrefix(s, v, whole)) return Value::integer(0);
    return v;
}

Value add(const Value& a0, const Value& b0) {
    if (a0.isNull() || b0.isNull()) return {};
    const Value a = toNumeric(a0);
    const Value b = toNumeric(b0);
    if (a.type() == Type::Integer && b.type() == Type::Integer) {
        std::int64_t r = 0;
        if (!addOverflow(a.intRef(), b.intRef(), r)) return Value::integer(r);
    }
    return Value::real(a.asReal() + b.asReal());
}

Value subtract(const Value& a0, const Value& b0) {
    if (a0.isNull() || b0.isNull()) return {};
    const Value a = toNumeric(a0);
    const Value b = toNumeric(b0);
    if (a.type() == Type::Integer && b.type() == Type::Integer) {
        std::int64_t r = 0;
        if (!subOverflow(a.intRef(), b.intRef(), r)) return Value::integer(r);
    }
    return Value::real(a.asReal() - b.asReal());
}

Value multiply(const Value& a0, const Value& b0) {
    if (a0.isNull() || b0.isNull()) return {};
    const Value a = toNumeric(a0);
    const Value b = toNumeric(b0);
    if (a.type() == Type::Integer && b.type() == Type::Integer) {
        std::int64_t r = 0;
        if (!mulOverflow(a.intRef(), b.intRef(), r)) return Value::integer(r);
    }
    return Value::real(a.asReal() * b.asReal());
}

Value divide(const Value& a0, const Value& b0) {
    if (a0.isNull() || b0.isNull()) return {};
    const Value a = toNumeric(a0);
    const Value b = toNumeric(b0);
    if (a.type() == Type::Integer && b.type() == Type::Integer) {
        if (b.intRef() == 0) return {};
        if (a.intRef() == std::numeric_limits<std::int64_t>::min() && b.intRef() == -1)
            return Value::real(-static_cast<double>(a.intRef()));
        return Value::integer(a.intRef() / b.intRef());
    }
    const double d = b.asReal();
    if (d == 0.0) return {};
    return Value::real(a.asReal() / d);
}

Value modulo(const Value& a0, const Value& b0) {
    if (a0.isNull() || b0.isNull()) return {};
    const Value a = toNumeric(a0);
    const Value b = toNumeric(b0);
    const std::int64_t x = a.asInt();
    const std::int64_t y = b.asInt();
    if (y == 0) return {};
    const std::int64_t r = (y == -1) ? 0 : x % y;
    if (a.type() == Type::Real || b.type() == Type::Real) return Value::real(static_cast<double>(r));
    return Value::integer(r);
}

Value negate(const Value& a0) {
    if (a0.isNull()) return {};
    const Value a = toNumeric(a0);
    if (a.type() == Type::Integer) {
        if (a.intRef() == std::numeric_limits<std::int64_t>::min()) return Value::real(9.2233720368547758e18);
        return Value::integer(-a.intRef());
    }
    return Value::real(-a.asReal());
}

Value compareOp(const Value& a, const Value& b, std::string_view op) {
    if (a.isNull() || b.isNull()) return {};
    const int c = Value::compare(a, b);
    bool r = false;
    if (op == "=" || op == "==")
        r = c == 0;
    else if (op == "<>" || op == "!=")
        r = c != 0;
    else if (op == "<")
        r = c < 0;
    else if (op == "<=")
        r = c <= 0;
    else if (op == ">")
        r = c > 0;
    else if (op == ">=")
        r = c >= 0;
    return Value::boolean(r);
}

}  // namespace tq
