#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>

#include "core/btree.h"

using namespace tq;

namespace {

struct Fixture {
    MemVfs vfs;
    Storage storage{vfs, "db"};
    Fixture() { Txn::initialise(storage); }
};

}  // namespace

TEST(BTree, MatchesStdMapUnderRandomInsertsAndDeletes) {
    Fixture f;
    PageNo root = 0;
    {
        Txn t(f.storage, true);
        root = BTree::create(t, TreeKind::Table);
        t.commit();
    }
    std::mt19937 rng(11);
    std::map<std::int64_t, Bytes> model;
    for (int round = 0; round < 8; ++round) {
        Txn t(f.storage, true);
        BTree tree(t, root, TreeKind::Table);
        for (int i = 0; i < 2500; ++i) {
            const auto key = static_cast<std::int64_t>(rng() % 6000) - 1000;
            if (rng() % 10 < 6) {
                Bytes value((rng() % 12 == 0) ? rng() % 9000 : rng() % 80);
                for (auto& b : value) b = static_cast<std::uint8_t>(rng());
                tree.insert(key, value, true);
                model[key] = value;
            } else {
                ASSERT_EQ(tree.erase(key), model.erase(key) > 0);
            }
        }
        t.commit();
    }
    Txn t(f.storage, false);
    Cursor c(t, root, TreeKind::Table);
    auto it = model.begin();
    for (c.first(); c.valid(); c.next(), ++it) {
        ASSERT_NE(it, model.end());
        ASSERT_EQ(c.rowid(), it->first);
        ASSERT_EQ(c.payload(), it->second);
    }
    EXPECT_EQ(it, model.end());
    BTree tree(t, root, TreeKind::Table);
    EXPECT_EQ(tree.maxRowid(), model.rbegin()->first);
    const auto stats = tree.stats();
    EXPECT_GE(stats.depth, 2);
    EXPECT_GT(stats.overflow, 0U);
    for (int i = 0; i < 1000; ++i) {
        const auto key = static_cast<std::int64_t>(rng() % 7000) - 1500;
        c.seekRowid(key);
        const auto lb = model.lower_bound(key);
        ASSERT_EQ(c.valid(), lb != model.end());
        if (c.valid()) {
            ASSERT_EQ(c.rowid(), lb->first);
        }
    }
}

TEST(BTree, IndexSeeksFindPrefixesAndStrictBounds) {
    Fixture f;
    Txn t(f.storage, true);
    const auto root = BTree::create(t, TreeKind::Index);
    BTree ix(t, root, TreeKind::Index);
    std::set<std::pair<std::int64_t, std::int64_t>> model;
    std::mt19937 rng(5);
    for (int i = 0; i < 8000; ++i) {
        const std::int64_t a = rng() % 300;
        const std::int64_t r = rng() % 100000;
        const bool fresh = model.insert({a, r}).second;
        ASSERT_EQ(ix.insertKey(encodeRecord({Value::integer(a), Value::integer(r)})), fresh);
    }
    Cursor c(t, root, TreeKind::Index);
    for (std::int64_t a = -2; a < 305; a += 7) {
        c.seekKey(encodeRecord({Value::integer(a)}));
        auto it = model.lower_bound({a, INT64_MIN});
        while (it != model.end() && it->first == a) {
            ASSERT_TRUE(c.valid());
            const auto key = decodeRecord(c.key());
            ASSERT_EQ(key[1].intRef(), it->second);
            ++it;
            c.next();
        }
        c.seekKey(encodeRecord({Value::integer(a)}), true);
        const auto after = model.lower_bound({a + 1, INT64_MIN});
        ASSERT_EQ(c.valid(), after != model.end());
        if (c.valid()) {
            ASSERT_EQ(decodeRecord(c.key())[0].intRef(), after->first);
        }
    }
    EXPECT_TRUE(ix.containsPrefix(encodeRecord({Value::integer(model.begin()->first)})));
    EXPECT_FALSE(ix.containsPrefix(encodeRecord({Value::integer(999)})));
}

TEST(BTree, DestroyReturnsPagesToTheFreeList) {
    Fixture f;
    Txn t(f.storage, true);
    const auto root = BTree::create(t, TreeKind::Table);
    BTree tree(t, root, TreeKind::Table);
    for (int i = 0; i < 3000; ++i) tree.insert(i, Bytes(200, 7));
    const auto before = t.header();
    tree.destroy();
    const auto after = t.header();
    EXPECT_EQ(after.pageCount, before.pageCount);
    EXPECT_GT(after.freeCount, 100U);
    const auto reused = t.allocate();
    EXPECT_LE(reused, before.pageCount);  // allocation reuses freed pages
}
