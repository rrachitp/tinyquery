#include <gtest/gtest.h>

#include "core/database.h"
#include "core/parser.h"

using namespace tq;

namespace {

struct Db {
    MemVfs vfs;
    std::unique_ptr<Database> db = Database::open("test.tq", vfs);
    std::vector<Row> q(const std::string& sql) { return db->execute(sql).rows; }
    Value one(const std::string& sql) {
        auto r = q(sql);
        return r.empty() || r[0].empty() ? Value::null() : r[0][0];
    }
    void run(const std::string& sql) { db->executeScript(sql); }
};

}  // namespace

TEST(Sql, CreateInsertSelect) {
    Db d;
    d.run(
        "CREATE TABLE p(id INTEGER PRIMARY KEY, name TEXT NOT NULL, age INT);"
        "INSERT INTO p(name, age) VALUES('ana', 31), ('bo', 25), ('cy', NULL);");
    EXPECT_EQ(d.one("SELECT count(*) FROM p").intRef(), 3);
    EXPECT_EQ(d.one("SELECT name FROM p WHERE id = 2").asText(), "bo");
    EXPECT_EQ(d.one("SELECT max(id) FROM p").intRef(), 3);
    EXPECT_EQ(d.one("SELECT group_concat(name, '|') FROM p").asText(), "ana|bo|cy");
    EXPECT_DOUBLE_EQ(d.one("SELECT avg(age) FROM p").realRef(), 28.0);
    EXPECT_EQ(d.one("SELECT count(age) FROM p").intRef(), 2);
    EXPECT_TRUE(d.one("SELECT sum(age) FROM p WHERE age > 100").isNull());
    EXPECT_EQ(d.one("SELECT typeof(age) FROM p WHERE name = 'cy'").asText(), "null");
}

TEST(Sql, ConstraintsAndConflictClauses) {
    Db d;
    d.run(
        "CREATE TABLE u(id INTEGER PRIMARY KEY, email TEXT UNIQUE, n INT NOT NULL);"
        "INSERT INTO u VALUES(1, 'a@x', 1);");
    EXPECT_THROW(d.run("INSERT INTO u VALUES(2, 'a@x', 1)"), std::exception);
    EXPECT_THROW(d.run("INSERT INTO u VALUES(1, 'b@x', 1)"), std::exception);
    EXPECT_THROW(d.run("INSERT INTO u VALUES(3, 'c@x', NULL)"), std::exception);
    EXPECT_THROW(d.run("INSERT INTO u VALUES('abc', 'd@x', 1)"), std::exception);  // rowid must be an integer
    d.run("INSERT OR IGNORE INTO u VALUES(2, 'a@x', 5)");
    EXPECT_EQ(d.one("SELECT count(*) FROM u").intRef(), 1);
    d.run("INSERT OR REPLACE INTO u VALUES(2, 'a@x', 5)");  // replaces row 1 (email clash)
    EXPECT_EQ(d.one("SELECT count(*) FROM u").intRef(), 1);
    EXPECT_EQ(d.one("SELECT id FROM u").intRef(), 2);
    d.run("INSERT INTO u VALUES(3, NULL, 1); INSERT INTO u VALUES(4, NULL, 1);");  // NULLs never clash
    EXPECT_EQ(d.one("SELECT count(*) FROM u").intRef(), 3);
}

TEST(Sql, TransactionsAndStatementAtomicity) {
    Db d;
    d.run("CREATE TABLE t(x INTEGER PRIMARY KEY)");
    d.run("BEGIN; INSERT INTO t VALUES(1); INSERT INTO t VALUES(2);");
    // A failing statement inside a transaction undoes only itself.
    EXPECT_THROW(d.run("INSERT INTO t VALUES(3), (1)"), std::exception);
    EXPECT_EQ(d.one("SELECT count(*) FROM t").intRef(), 2);
    d.run("ROLLBACK");
    EXPECT_EQ(d.one("SELECT count(*) FROM t").intRef(), 0);
    d.run("BEGIN; INSERT INTO t VALUES(7); COMMIT;");
    EXPECT_EQ(d.one("SELECT x FROM t").intRef(), 7);
    EXPECT_THROW(d.run("COMMIT"), std::exception);
}

TEST(Sql, UpdateDeleteAndIndexesStayConsistent) {
    Db d;
    d.run("CREATE TABLE t(id INTEGER PRIMARY KEY, k INT, v TEXT); CREATE INDEX tk ON t(k);");
    for (int i = 1; i <= 300; ++i)
        d.run("INSERT INTO t VALUES(" + std::to_string(i) + ", " + std::to_string(i % 10) + ", 'v" + std::to_string(i) + "')");
    d.run("UPDATE t SET k = k + 100 WHERE k = 3");
    EXPECT_EQ(d.one("SELECT count(*) FROM t WHERE k = 3").intRef(), 0);
    EXPECT_EQ(d.one("SELECT count(*) FROM t WHERE k = 103").intRef(), 30);
    d.run("UPDATE t SET id = id + 1000 WHERE id <= 5");
    EXPECT_EQ(d.one("SELECT count(*) FROM t WHERE id > 1000").intRef(), 5);
    d.run("DELETE FROM t WHERE k >= 100");
    EXPECT_EQ(d.one("SELECT count(*) FROM t").intRef(), 270);
    EXPECT_EQ(d.one("SELECT count(*) FROM t WHERE k = 103").intRef(), 0);
    d.run("DELETE FROM t");
    EXPECT_EQ(d.one("SELECT count(*) FROM t WHERE k = 1").intRef(), 0);
}

TEST(Sql, JoinsSubqueriesAndCompounds) {
    Db d;
    d.run(
        "CREATE TABLE a(id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE b(id INTEGER PRIMARY KEY, a_id INT, amount INT);"
        "INSERT INTO a VALUES(1,'x'),(2,'y'),(3,'z');"
        "INSERT INTO b VALUES(1,1,10),(2,1,20),(3,2,5);");
    EXPECT_EQ(d.q("SELECT a.name, b.amount FROM a JOIN b ON b.a_id = a.id").size(), 3U);
    EXPECT_EQ(d.q("SELECT a.name FROM a LEFT JOIN b ON b.a_id = a.id WHERE b.id IS NULL").size(), 1U);
    EXPECT_EQ(d.one("SELECT name FROM a WHERE id = (SELECT a_id FROM b WHERE amount = 5)").asText(), "y");
    EXPECT_EQ(d.one("SELECT count(*) FROM a WHERE EXISTS (SELECT 1 FROM b WHERE b.a_id = a.id)").intRef(), 2);
    EXPECT_EQ(d.one("SELECT count(*) FROM a WHERE id NOT IN (SELECT a_id FROM b)").intRef(), 1);
    EXPECT_EQ(d.one("SELECT sum(t) FROM (SELECT a_id, sum(amount) AS t FROM b GROUP BY a_id)").intRef(), 35);
    EXPECT_EQ(d.q("SELECT id FROM a UNION SELECT a_id FROM b").size(), 3U);
    EXPECT_EQ(d.q("SELECT id FROM a EXCEPT SELECT a_id FROM b").size(), 1U);
    EXPECT_EQ(d.q("SELECT id FROM a INTERSECT SELECT a_id FROM b").size(), 2U);
    EXPECT_EQ(d.one("SELECT name FROM a JOIN b USING (id) WHERE amount = 20").asText(), "y");
    auto rows = d.q("SELECT a_id, sum(amount) s FROM b GROUP BY a_id HAVING s > 6 ORDER BY s DESC");
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(rows[0][1].intRef(), 30);
    // NOT IN with a NULL in the list is unknown, so no rows match.
    EXPECT_EQ(d.one("SELECT count(*) FROM a WHERE id NOT IN (1, NULL)").intRef(), 0);
}

TEST(Sql, ViewsAndCreateTableAs) {
    Db d;
    d.run(
        "CREATE TABLE s(x INT, y TEXT); INSERT INTO s VALUES(1,'a'),(2,'b'),(3,'c');"
        "CREATE VIEW big AS SELECT x, y FROM s WHERE x >= 2;"
        "CREATE TABLE copy AS SELECT * FROM big;");
    EXPECT_EQ(d.one("SELECT count(*) FROM big").intRef(), 2);
    EXPECT_EQ(d.one("SELECT group_concat(y) FROM copy").asText(), "b,c");
    EXPECT_THROW(d.run("INSERT INTO big VALUES(9,'z')"), std::exception);
    d.run("DROP VIEW big");
    EXPECT_THROW(d.run("SELECT * FROM big"), std::exception);
}

TEST(Sql, ExpressionsFollowSqliteSemantics) {
    Db d;
    EXPECT_EQ(d.one("SELECT 7 / 2").intRef(), 3);
    EXPECT_TRUE(d.one("SELECT 1 / 0").isNull());
    EXPECT_EQ(d.one("SELECT 'abc' LIKE 'A%'").intRef(), 1);
    EXPECT_EQ(d.one("SELECT 'abc' GLOB 'A*'").intRef(), 0);
    EXPECT_EQ(d.one("SELECT CASE WHEN NULL THEN 1 ELSE 2 END").intRef(), 2);
    EXPECT_TRUE(d.one("SELECT NULL AND 1").isNull());
    EXPECT_EQ(d.one("SELECT NULL AND 0").intRef(), 0);
    EXPECT_EQ(d.one("SELECT coalesce(NULL, NULL, 'z')").asText(), "z");
    EXPECT_EQ(d.one("SELECT substr('hello', -3, 2)").asText(), "ll");
    EXPECT_EQ(d.one("SELECT CAST('12.9abc' AS INTEGER)").intRef(), 12);
    EXPECT_DOUBLE_EQ(d.one("SELECT round(2.567, 2)").realRef(), 2.57);
    EXPECT_EQ(d.one("SELECT length('héllo')").intRef(), 5);
    EXPECT_EQ(d.one("SELECT 5 BETWEEN 1 AND 10").intRef(), 1);
    EXPECT_EQ(d.one("SELECT 3 IN (1, 2, 3)").intRef(), 1);
    EXPECT_EQ(d.one("SELECT -9223372036854775808").intRef(), INT64_MIN);
    // Column affinity: '5' compares equal to an INTEGER column holding 5.
    d.run("CREATE TABLE n(i INTEGER); INSERT INTO n VALUES('5');");
    EXPECT_EQ(d.one("SELECT typeof(i) FROM n").asText(), "integer");
    EXPECT_EQ(d.one("SELECT count(*) FROM n WHERE i = '5'").intRef(), 1);
}

TEST(Sql, ErrorsAreReportedNotCrashed) {
    Db d;
    EXPECT_THROW(d.run("SELEC 1"), SqlError);
    EXPECT_THROW(d.run("SELECT * FROM missing"), std::exception);
    EXPECT_THROW(d.run("SELECT 'unterminated"), SqlError);
    d.run("CREATE TABLE t(a, b)");
    EXPECT_THROW(d.run("SELECT c FROM t"), std::exception);
    EXPECT_THROW(d.run("CREATE TABLE t(x)"), std::exception);
    d.run("CREATE TABLE t2(a)");
    EXPECT_THROW(d.run("SELECT a FROM t, t2"), std::exception);  // ambiguous
    EXPECT_THROW(d.run("SELECT max(a) FROM t WHERE count(*) > 1"), std::exception);
    EXPECT_THROW(d.run("SELECT a FROM t ORDER BY 5"), std::exception);
}

TEST(Sql, SplitsScriptsRespectingQuotesAndComments) {
    const auto parts = splitStatements("SELECT ';'; -- a comment; with semicolon\nSELECT 2 /* ; */; ;");
    ASSERT_EQ(parts.size(), 2U);
    EXPECT_EQ(parts[0], "SELECT ';'");
}

TEST(Sql, DataPersistsAcrossReopen) {
    MemVfs vfs;
    {
        auto db = Database::open("p.tq", vfs);
        db->executeScript("CREATE TABLE t(x TEXT); INSERT INTO t VALUES('" + std::string(5000, 'q') + "');");
    }
    Database::dropSharedStorage();
    auto db = Database::open("p.tq", vfs);
    EXPECT_EQ(db->execute("SELECT length(x) FROM t").rows[0][0].intRef(), 5000);
}
