#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace tq {

// A SQL value. Types follow SQLite's storage classes: NULL, INTEGER, REAL, TEXT, BLOB.
enum class Type : std::uint8_t { Null = 0, Integer = 1, Real = 2, Text = 3, Blob = 4 };

struct Blob {
    std::vector<std::uint8_t> bytes;
    bool operator==(const Blob&) const = default;
};

class Value {
public:
    Value() = default;
    static Value null() { return {}; }
    static Value integer(std::int64_t v) { return Value(Data(v)); }
    static Value real(double v) { return Value(Data(v)); }
    static Value text(std::string v) { return Value(Data(std::move(v))); }
    static Value blob(std::vector<std::uint8_t> v) { return Value(Data(Blob{std::move(v)})); }
    static Value boolean(bool v) { return integer(v ? 1 : 0); }

    [[nodiscard]] Type type() const { return static_cast<Type>(data_.index()); }
    [[nodiscard]] bool isNull() const { return type() == Type::Null; }
    [[nodiscard]] bool isNumeric() const { return type() == Type::Integer || type() == Type::Real; }
    [[nodiscard]] std::int64_t asInt() const;  // SQLite-style conversion (text parsed as a number prefix)
    [[nodiscard]] double asReal() const;
    [[nodiscard]] std::string asText() const;  // SQLite text rendering of numbers
    [[nodiscard]] const std::string& textRef() const { return std::get<std::string>(data_); }
    [[nodiscard]] const Blob& blobRef() const { return std::get<Blob>(data_); }
    [[nodiscard]] std::int64_t intRef() const { return std::get<std::int64_t>(data_); }
    [[nodiscard]] double realRef() const { return std::get<double>(data_); }
    // NULL -> unknown (-1), false (0), true (1). Text is converted like SQLite (numeric prefix).
    [[nodiscard]] int truth() const;
    [[nodiscard]] std::string typeName() const;
    [[nodiscard]] std::string display() const;  // NULL shown as "NULL", blobs as x'..'
    [[nodiscard]] std::size_t hash() const;

    bool operator==(const Value& other) const { return compare(*this, other) == 0; }

    // Total order used by ORDER BY, indexes and GROUP BY: NULL < numbers < text < blob.
    static int compare(const Value& a, const Value& b);

private:
    using Data = std::variant<std::monostate, std::int64_t, double, std::string, Blob>;
    explicit Value(Data d) : data_(std::move(d)) {}
    Data data_;
};

using Row = std::vector<Value>;

struct RowHash {
    std::size_t operator()(const Row& r) const;
};
struct RowEq {
    bool operator()(const Row& a, const Row& b) const;
};

// Column type affinity (SQLite rules: INT -> integer, CHAR/CLOB/TEXT -> text, BLOB/none -> blob, REAL/FLOA/DOUB -> real, else numeric).
enum class Affinity : std::uint8_t { Integer, Text, Blob, Real, Numeric };
Affinity affinityOf(std::string_view declaredType);
Value applyAffinity(Value v, Affinity a);

// Parses text as a number if the whole string (after trimming spaces) is numeric.
bool parseNumber(std::string_view s, Value& out);
std::string formatReal(double v);

// Arithmetic with SQLite semantics (integer overflow promotes to REAL; division by zero yields NULL).
Value add(const Value& a, const Value& b);
Value subtract(const Value& a, const Value& b);
Value multiply(const Value& a, const Value& b);
Value divide(const Value& a, const Value& b);
Value modulo(const Value& a, const Value& b);
Value negate(const Value& a);
Value toNumeric(const Value& a);  // text -> number prefix, as used by arithmetic

// Comparison for WHERE: returns NULL when either side is NULL.
Value compareOp(const Value& a, const Value& b, std::string_view op);

}  // namespace tq
