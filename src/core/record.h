#pragma once

#include <cstdint>
#include <string_view>

#include "storage.h"
#include "value.h"

namespace tq {

// Unsigned LEB128 varints.
void putVarint(Bytes& out, std::uint64_t v);
std::uint64_t getVarint(const std::uint8_t*& p, const std::uint8_t* end);
inline std::uint64_t zigzag(std::int64_t v) {
    return (static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63);
}
inline std::int64_t unzigzag(std::uint64_t v) {
    return static_cast<std::int64_t>(v >> 1) ^ -static_cast<std::int64_t>(v & 1);
}

// Record format: varint count, then per value a type byte and its payload.
Bytes encodeRecord(const Row& row);
Row decodeRecord(const std::uint8_t* data, std::size_t size);
inline Row decodeRecord(const Bytes& b) {
    return decodeRecord(b.data(), b.size());
}

// Compares two encoded records value by value with Value::compare (used as the index key order).
// Compares at most `prefix` values when prefix > 0.
int compareRecords(const std::uint8_t* a, std::size_t an, const std::uint8_t* b, std::size_t bn, std::size_t prefix = 0);
inline int compareRecords(const Bytes& a, const Bytes& b, std::size_t prefix = 0) {
    return compareRecords(a.data(), a.size(), b.data(), b.size(), prefix);
}

}  // namespace tq
