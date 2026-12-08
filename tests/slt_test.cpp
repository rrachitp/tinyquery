#include <gtest/gtest.h>

#include "core/slt.h"

// The bundled sqllogictest files (select1-5 from SQLite's suite) must pass completely.
class Slt : public ::testing::TestWithParam<const char*> {};

TEST_P(Slt, FilePassesCompletely) {
    const auto rep = tq::runSlt(std::string(TQ_SLT_DIR) + "/" + GetParam());
    for (const auto& f : rep.failures) ADD_FAILURE() << f;
    EXPECT_GT(rep.records(), 1000U);
    EXPECT_EQ(rep.passed(), rep.records());
}

INSTANTIATE_TEST_SUITE_P(Bundled, Slt, ::testing::Values("select1.test", "select2.test", "select3.test", "select4.test", "select5.test"));

TEST(SltRunner, Md5MatchesKnownVectors) {
    EXPECT_EQ(tq::md5Hex(""), "d41d8cd98f00b204e9800998ecf8427e");
    EXPECT_EQ(tq::md5Hex("The quick brown fox jumps over the lazy dog"), "9e107d9d372bb6826bd81d3542a419d6");
}
