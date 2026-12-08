#include "record.h"

#include <cstring>

namespace tq {

void putVarint(Bytes& out, std::uint64_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<std::uint8_t>(v | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(v));
}

std::uint64_t getVarint(const std::uint8_t*& p, const std::uint8_t* end) {
    std::uint64_t v = 0;
    int shift = 0;
    while (p < end) {
        const std::uint8_t b = *p++;
        v |= static_cast<std::uint64_t>(b & 0x7F) << shift;
        if ((b & 0x80) == 0) return v;
        shift += 7;
        if (shift > 63) break;
    }
    throw StorageError("corrupt varint");
}

Bytes encodeRecord(const Row& row) {
    Bytes out;
    out.reserve(row.size() * 9 + 2);
    putVarint(out, row.size());
    for (const auto& v : row) {
        out.push_back(static_cast<std::uint8_t>(v.type()));
        switch (v.type()) {
            case Type::Null: break;
            case Type::Integer: putVarint(out, zigzag(v.intRef())); break;
            case Type::Real: {
                std::uint8_t buf[8];
                const double d = v.realRef();
                std::memcpy(buf, &d, 8);
                out.insert(out.end(), buf, buf + 8);
                break;
            }
            case Type::Text: {
                const auto& s = v.textRef();
                putVarint(out, s.size());
                out.insert(out.end(), s.begin(), s.end());
                break;
            }
            case Type::Blob: {
                const auto& b = v.blobRef().bytes;
                putVarint(out, b.size());
                out.insert(out.end(), b.begin(), b.end());
                break;
            }
        }
    }
    return out;
}

namespace {

Value readValue(const std::uint8_t*& p, const std::uint8_t* end) {
    if (p >= end) throw StorageError("corrupt record");
    const auto type = static_cast<Type>(*p++);
    switch (type) {
        case Type::Null: return {};
        case Type::Integer: return Value::integer(unzigzag(getVarint(p, end)));
        case Type::Real: {
            if (end - p < 8) throw StorageError("corrupt record");
            double d = 0;
            std::memcpy(&d, p, 8);
            p += 8;
            return Value::real(d);
        }
        case Type::Text:
        case Type::Blob: {
            const auto n = getVarint(p, end);
            if (static_cast<std::uint64_t>(end - p) < n) throw StorageError("corrupt record");
            const auto len = static_cast<std::size_t>(n);
            Value v = type == Type::Text ? Value::text(std::string(reinterpret_cast<const char*>(p), len)) : Value::blob(Bytes(p, p + len));
            p += len;
            return v;
        }
    }
    throw StorageError("corrupt record type");
}

}  // namespace

Row decodeRecord(const std::uint8_t* data, std::size_t size) {
    const std::uint8_t* p = data;
    const std::uint8_t* end = data + size;
    const auto n = getVarint(p, end);
    if (n > size) throw StorageError("corrupt record header");
    Row row;
    row.reserve(static_cast<std::size_t>(n));
    for (std::uint64_t i = 0; i < n; ++i) row.push_back(readValue(p, end));
    return row;
}

int compareRecords(const std::uint8_t* a, std::size_t an, const std::uint8_t* b, std::size_t bn, std::size_t prefix) {
    const std::uint8_t* pa = a;
    const std::uint8_t* pb = b;
    const std::uint8_t* ea = a + an;
    const std::uint8_t* eb = b + bn;
    const auto na = getVarint(pa, ea);
    const auto nb = getVarint(pb, eb);
    auto n = std::min(na, nb);
    if (prefix > 0 && prefix < n) n = prefix;
    for (std::uint64_t i = 0; i < n; ++i) {
        // Fast path for integers, the most common index key.
        if (*pa == static_cast<std::uint8_t>(Type::Integer) && *pb == static_cast<std::uint8_t>(Type::Integer)) {
            ++pa;
            ++pb;
            const auto x = unzigzag(getVarint(pa, ea));
            const auto y = unzigzag(getVarint(pb, eb));
            if (x != y) return x < y ? -1 : 1;
            continue;
        }
        const Value va = readValue(pa, ea);
        const Value vb = readValue(pb, eb);
        const int c = Value::compare(va, vb);
        if (c != 0) return c;
    }
    if (prefix > 0 && n == prefix) return 0;
    if (na == nb) return 0;
    return na < nb ? -1 : 1;
}

}  // namespace tq
