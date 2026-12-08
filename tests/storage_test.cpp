#include <gtest/gtest.h>

#include <iostream>
#include <map>
#include <random>

#include "core/database.h"

using namespace tq;

namespace {

using Model = std::map<std::int64_t, std::string>;

std::string tagOf(const std::string& v) {
    return v.substr(0, 1) + std::to_string(v.size());
}

Model readAll(Database& db) {
    Model m;
    for (const auto& row : db.execute("SELECT id, v FROM kv").rows) m[row[0].intRef()] = row[1].asText();
    return m;
}

}  // namespace

// Power-loss fuzzing: run random transactions, cut the power at a random write, keep a random
// (possibly torn) prefix of the unsynced writes, reopen, and check the data matches a committed state.
TEST(Storage, SurvivesRandomPowerLoss) {
    std::mt19937 rng(2024);
    int crashes = 0;
    int checkpointsSeen = 0;
    int commitsBeforeCrash = 0;
    for (int trial = 0; trial < 300; ++trial) {
        MemVfs vfs;
        Model committed;
        Model pending;
        {
            auto db = Database::open("crash.tq", vfs);
            db->storage().setAutoCheckpoint(12 + static_cast<std::uint32_t>(rng() % 30));
            db->execute("CREATE TABLE kv(id INTEGER PRIMARY KEY, v TEXT, tag TEXT)");
            db->execute("CREATE INDEX kv_tag ON kv(tag)");
            vfs.failAfterWrites = vfs.writes() + 1 + rng() % 700;
            bool crashed = false;
            try {
                for (int txn = 0; txn < 40; ++txn) {
                    pending = committed;
                    db->execute("BEGIN");
                    const int ops = 1 + static_cast<int>(rng() % 25);
                    for (int i = 0; i < ops; ++i) {
                        const auto id = static_cast<std::int64_t>(rng() % 200);
                        if (rng() % 4 == 0) {
                            db->execute("DELETE FROM kv WHERE id = " + std::to_string(id));
                            pending.erase(id);
                        } else {
                            const std::string v(1 + rng() % (rng() % 8 == 0 ? 3000 : 40), static_cast<char>('a' + rng() % 26));
                            db->execute("INSERT OR REPLACE INTO kv VALUES(" + std::to_string(id) + ", '" + v + "', '" + tagOf(v) + "')");
                            pending[id] = v;
                        }
                    }
                    db->execute("COMMIT");
                    committed = pending;
                    ++commitsBeforeCrash;
                }
            } catch (const StorageError&) {
                crashed = true;  // the simulated power cut
            }
            crashes += crashed ? 1 : 0;
            checkpointsSeen += static_cast<int>(db->storage().stats().checkpoints);
        }  // the connection is dropped without a clean shutdown (writes keep failing)
        Database::dropSharedStorage();
        vfs.crash(rng);
        auto db = Database::open("crash.tq", vfs);
        const auto now = readAll(*db);
        ASSERT_TRUE(now == committed || now == pending) << "trial " << trial << ": state is neither the last commit nor the in-flight one";
        // Indexes must agree with the table after recovery.
        for (const auto& [id, v] : now) {
            const auto r = db->execute("SELECT id FROM kv WHERE tag = '" + tagOf(v) + "'");
            bool found = false;
            for (const auto& row : r.rows) found = found || row[0].intRef() == id;
            ASSERT_TRUE(found) << "index entry missing after recovery";
        }
        db->execute("INSERT INTO kv VALUES(1000, 'after', 'a5')");  // still writable
    }
    EXPECT_GT(crashes, 150);
    EXPECT_GT(checkpointsSeen, 0);
    EXPECT_GT(commitsBeforeCrash, 3000);  // crashes happen after real work, not only at the start
    std::cout << "[ info ] " << crashes << " crashes, " << commitsBeforeCrash << " commits, " << checkpointsSeen << " checkpoints\n";
}

TEST(Storage, ReadersKeepTheirSnapshotWhileAWriterCommits) {
    MemVfs vfs;
    auto writer = Database::open("mvcc.tq", vfs);
    auto reader = Database::open("mvcc.tq", vfs);
    writer->execute("CREATE TABLE t(x INTEGER)");
    writer->execute("INSERT INTO t VALUES(1)");
    reader->execute("BEGIN");  // explicit transactions are write transactions; use a raw read txn instead
    reader->execute("ROLLBACK");
    Storage& storage = writer->storage();
    Txn snapshot(storage, false);
    Catalog cat;
    cat.load(snapshot);
    const auto root = cat.table("t")->root;
    auto count = [&](Txn& t) {
        Cursor c(t, root, TreeKind::Table);
        int n = 0;
        for (c.first(); c.valid(); c.next()) ++n;
        return n;
    };
    EXPECT_EQ(count(snapshot), 1);
    writer->execute("INSERT INTO t VALUES(2)");
    writer->execute("INSERT INTO t VALUES(3)");
    EXPECT_EQ(count(snapshot), 1);  // the old snapshot is unchanged
    EXPECT_EQ(reader->execute("SELECT count(*) FROM t").rows[0][0].intRef(), 3);
    EXPECT_NE(writer->execute("CHECKPOINT").message.find("skipped"), std::string::npos);  // a reader is active
    snapshot.commit();
    EXPECT_NE(writer->execute("CHECKPOINT").message.find("complete"), std::string::npos);
    EXPECT_EQ(storage.walFrameCount(), 0U);
    EXPECT_EQ(reader->execute("SELECT sum(x) FROM t").rows[0][0].intRef(), 6);
}

TEST(Storage, RecoveryIgnoresATornCommit) {
    MemVfs vfs;
    {
        auto db = Database::open("torn.tq", vfs);
        db->execute("CREATE TABLE t(x)");
        db->execute("INSERT INTO t VALUES('kept')");
        auto wal = vfs.image("torn.tq-wal");
        // Corrupt the last byte of the WAL: the last commit's checksum no longer matches.
        db->execute("INSERT INTO t VALUES('lost')");
        wal->durable = wal->current;
        wal->durable.back() ^= 0xFF;
        wal->current = wal->durable;
        vfs.failAfterWrites = vfs.writes();  // no clean shutdown
    }
    Database::dropSharedStorage();
    std::mt19937 rng(1);
    vfs.crash(rng);
    auto db = Database::open("torn.tq", vfs);
    const auto r = db->execute("SELECT x FROM t");
    ASSERT_EQ(r.rows.size(), 1U);
    EXPECT_EQ(r.rows[0][0].asText(), "kept");
    EXPECT_GT(db->storage().stats().discardedFrames, 0U);
}
