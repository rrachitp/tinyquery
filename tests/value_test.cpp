#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "core/record.h"
#include "core/value.h"

using namespace tq;

TEST(Value, OrderingFollowsStorageClasses) {
    EXPECT_LT(Value::compare(Value::null(), Value::integer(-5)), 0);
    EXPECT_LT(Value::compare(Value::integer(9), Value::text("1")), 0);
    EXPECT_LT(Value::compare(Value::text("z"), Value::blob({0})), 0);
    EXPECT_EQ(Value::compare(Value::integer(3), Value::real(3.0)), 0);
    EXPECT_LT(Value::compare(Value::integer(3), Value::real(3.5)), 0);
    EXPECT_GT(Value::compare(Value::real(1e19), Value::integer(std::numeric_limits<std::int64_t>::max())), 0);
}

TEST(Value, ArithmeticMatchesSqlite) {
    EXPECT_EQ(divide(Value::integer(7), Value::integer(2)).intRef(), 3);
    EXPECT_TRUE(divide(Value::integer(7), Value::integer(0)).isNull());
    EXPECT_DOUBLE_EQ(divide(Value::real(7), Value::integer(2)).realRef(), 3.5);
    EXPECT_EQ(modulo(Value::integer(-7), Value::integer(3)).intRef(), -1);
    EXPECT_TRUE(modulo(Value::integer(1), Value::integer(0)).isNull());
    // Integer overflow switches to REAL instead of wrapping.
    const auto big = add(Value::integer(std::numeric_limits<std::int64_t>::max()), Value::integer(1));
    EXPECT_EQ(big.type(), Type::Real);
    EXPECT_EQ(multiply(Value::integer(3037000500), Value::integer(3037000500)).type(), Type::Real);
    EXPECT_EQ(add(Value::text("12abc"), Value::integer(1)).intRef(), 13);
    EXPECT_TRUE(add(Value::null(), Value::integer(1)).isNull());
}

TEST(Value, AffinityAndFormatting) {
    EXPECT_EQ(applyAffinity(Value::text("42"), Affinity::Integer).type(), Type::Integer);
    EXPECT_EQ(applyAffinity(Value::text("4.0"), Affinity::Integer).intRef(), 4);
    EXPECT_EQ(applyAffinity(Value::text("x"), Affinity::Integer).type(), Type::Text);
    EXPECT_EQ(applyAffinity(Value::integer(5), Affinity::Text).textRef(), "5");
    EXPECT_EQ(applyAffinity(Value::integer(5), Affinity::Real).type(), Type::Real);
    EXPECT_EQ(affinityOf("VARCHAR(20)"), Affinity::Text);
    EXPECT_EQ(affinityOf("BIGINT"), Affinity::Integer);
    EXPECT_EQ(affinityOf("DOUBLE PRECISION"), Affinity::Real);
    EXPECT_EQ(affinityOf(""), Affinity::Blob);
    EXPECT_EQ(affinityOf("DECIMAL"), Affinity::Numeric);
    EXPECT_EQ(formatReal(1.0), "1.0");
    EXPECT_EQ(formatReal(0.1), "0.1");
    EXPECT_EQ(formatReal(1e20), "1.0e+20");
}

TEST(Record, RoundTripsEveryType) {
    const Row row = {Value::null(), Value::integer(-123456789012), Value::real(2.5), Value::text("héllo"), Value::blob({1, 2, 255})};
    const auto back = decodeRecord(encodeRecord(row));
    ASSERT_EQ(back.size(), row.size());
    for (std::size_t i = 0; i < row.size(); ++i) {
        EXPECT_EQ(back[i].type(), row[i].type());
        EXPECT_EQ(Value::compare(back[i], row[i]), 0);
    }
}

TEST(Record, KeyComparisonIsLexicographic) {
    auto k = [](std::int64_t a, std::int64_t b) { return encodeRecord({Value::integer(a), Value::integer(b)}); };
    EXPECT_LT(compareRecords(k(1, 9), k(2, 0)), 0);
    EXPECT_LT(compareRecords(k(1, 1), k(1, 2)), 0);
    EXPECT_EQ(compareRecords(k(1, 1), encodeRecord({Value::integer(1)}), 1), 0);
    EXPECT_LT(compareRecords(encodeRecord({Value::integer(1)}), k(1, 0)), 0);  // a prefix sorts first
}
