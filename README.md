# tinyquery

[![CI](https://github.com/rrachitp/tinyquery/actions/workflows/ci.yml/badge.svg)](https://github.com/rrachitp/tinyquery/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)
![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

**A SQL database engine written from scratch in C++20**: B+tree storage, a SQLite-style write-ahead log with
crash recovery and snapshot reads, a SQL parser, a cost-based planner and a volcano executor. A Windows desktop
app lets you query it, draws every query plan as a tree (with estimated vs actual rows) and shows every page of
the database file.

It runs SQLite's own conformance suite: **5,939,856 of 5,939,879 sqllogictest records pass (99.9996%)**.
The 23 failures are all `CREATE/DROP TRIGGER`, which isn't implemented yet.

| Query | Plan |
|---|---|
| ![Query, light](docs/screenshots/query-light.png) | ![Plan, dark](docs/screenshots/plan-dark.png) |
| ![Storage, light](docs/screenshots/storage-light.png) | ![Schema, dark](docs/screenshots/schema-dark.png) |

## Features

| Area | What's there |
|---|---|
| Storage | 4 KiB pages, B+trees for tables (rowid keys) and indexes, overflow pages for large rows, a free list, SQLite-style append splits for sequential inserts |
| Durability | Write-ahead log with salted, cumulative checksums; commits are durable after one `fsync`; recovery replays committed frames and ignores torn or uncommitted ones; automatic and manual checkpoints |
| Concurrency | MVCC through WAL page versions: readers keep a consistent snapshot while a writer commits (single writer, many readers, one process) |
| SQL | `SELECT` with joins (inner, left, cross, `USING`, `NATURAL`), subqueries (scalar, `IN`, `EXISTS`, correlated, in `FROM`), `GROUP BY`/`HAVING`, `DISTINCT`, `ORDER BY`, `LIMIT/OFFSET`, `UNION [ALL]`, `INTERSECT`, `EXCEPT`, `VALUES`, views, `CASE`, `CAST`, `LIKE`/`GLOB`, 25+ functions |
| Writes | `INSERT` (incl. `INSERT … SELECT`, `OR REPLACE`, `OR IGNORE`), `UPDATE` (incl. changing the rowid), `DELETE`, `PRIMARY KEY`, `UNIQUE`, `NOT NULL`, `DEFAULT`, `CREATE TABLE … AS` |
| Transactions | `BEGIN`/`COMMIT`/`ROLLBACK`; each statement inside a transaction is atomic (undo-log savepoints) |
| Types | SQLite's storage classes and type affinity rules, integer overflow to REAL, three-valued logic |
| Planner | Rowid lookups and ranges, index equality prefixes plus a range, index nested-loop joins, hash joins, filter push-down, dynamic-programming join ordering (greedy beyond 10 tables), `ANALYZE` statistics |
| Tools | `EXPLAIN` and `EXPLAIN ANALYZE` (actual rows, loops and time per operator), a sqllogictest runner, a benchmark, a CLI shell |
| App | Query editor with highlighting and history, plan tree, schema browser with B+tree stats, page map of the file, benchmarks and the conformance runner, all in the Material You theme (light/dark/system, 12 accents, custom and Windows accent) |

## Measured results

All numbers are from real runs on the development machine (Linux, 2 vCPUs); rerun them with the commands below.

**SQLite's sqllogictest suite** (622 files from the [GitHub mirror](https://github.com/gregrahn/sqllogictest)).
Records marked `skipif sqlite` or `onlyif <other engine>` are skipped, since tinyquery follows SQLite's semantics and the
expected results were produced by SQLite.

| Folder | Records passed | Skipped (other engines) |
|---|---|---|
| `select1`–`select5` (bundled in `tests/slt`, run by CI) | 10,706 / 10,706 | 0 |
| `index/*` (between, in, orderby, orderby_nosort, commute, delete, random, view) | 2,058,307 / 2,058,307 | 55,955 |
| `random/*` (expr, select, aggregates, groupby) | 3,870,377 / 3,870,377 | 1,424,874 |
| `evidence/*` (SQL language features) | 466 / 489 | 5 |
| **Total** | **5,939,856 / 5,939,879 (99.9996%)** | 1,480,834 |

The whole suite takes 236 s on one core.

**Crash safety.** `Storage.SurvivesRandomPowerLoss` runs 300 random workloads on an in-memory file system that cuts
the power at a random write and then keeps a random, possibly torn, prefix of the unsynced writes. In the last run that
was 196 power cuts across 8,629 commits and 2,205 checkpoints. After every cut the reopened database held exactly the
last committed state (or the in-flight transaction when its commit had already been synced), and every index matched
its table.

**Speed compared with SQLite 3.45.1** (`python tools/bench_compare.py build/tinyquery-cli 100000`). Both engines parse
every statement from text and write to the same disk; SQLite runs in WAL mode with `synchronous=FULL`:

| Workload | tinyquery | SQLite | Ratio |
|---|---:|---:|---:|
| Insert 200,000 rows (one transaction) | 955 ms | 366 ms | 2.6× |
| 500 autocommit updates (fsync each) | 74 ms | 63 ms | 1.2× |
| 10,000 rowid lookups | 54 ms | 36 ms | 1.5× |
| Build 2 indexes | 231 ms | 58 ms | 4.0× |
| 10,000 secondary-index lookups | 75 ms | 55 ms | 1.4× |
| 20 × full scan + `GROUP BY` | 472 ms | 569 ms | 0.8× |
| 200 rowid range scans (1,000 rows) | 55 ms | 11 ms | 4.8× |
| 5 × join + `GROUP BY` | 191 ms | 141 ms | 1.4× |

SQLite is faster almost everywhere, as you'd expect after 25 years of tuning. tinyquery stays within 5× on every workload
and is a little faster on scans with `GROUP BY`. The biggest gaps are row decoding in range scans and the per-row work of
index builds (see [FUTURE_ADDONS.md](FUTURE_ADDONS.md)).

## Architecture

```mermaid
flowchart LR
    SQL[SQL text] --> Parser[parser<br/>tokens → AST]
    Parser --> Planner[planner<br/>bind names, pick access paths,<br/>order joins by cost]
    Catalog[(catalog<br/>schema + ANALYZE stats)] --> Planner
    Planner --> Ops[volcano operators<br/>scan · search · hash join · aggregate · sort]
    Ops --> BTree[B+trees<br/>tables + indexes]
    BTree --> Txn[transaction<br/>copy-on-write pages, savepoints]
    Txn --> WAL[write-ahead log<br/>checksummed frames]
    Txn --> Cache[page cache<br/>keyed by page + WAL frame]
    WAL -- checkpoint --> DB[(database file)]
    Cache --> DB
    UI[Qt desktop app] --> SQL
    UI -.reads.-> Catalog
    UI -.reads.-> Cache
```

## Quick start (Windows)

You need [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/) with *Desktop development with C++*,
CMake and Python (only to download Qt the first time).

```bat
setup.bat       :: once: finds or downloads Qt 6.8, builds tinyquery
run.bat         :: opens the app (it creates a sample shop database the first time)
build_exe.bat   :: optional: portable folder in dist\tinyquery
```

### Command line

```bat
build\Release\tinyquery-cli.exe shell shop.tq
build\Release\tinyquery-cli.exe exec shop.tq "CREATE TABLE t(a INTEGER PRIMARY KEY, b TEXT); INSERT INTO t(b) VALUES('x'); SELECT * FROM t;"
build\Release\tinyquery-cli.exe exec shop.tq "EXPLAIN ANALYZE SELECT count(*) FROM t WHERE b = 'x'"
build\Release\tinyquery-cli.exe slt tests\slt\select1.test tests\slt\select4.test
build\Release\tinyquery-cli.exe bench 100000
```

To run the full conformance suite, run `powershell -File tools\fetch_sqllogictest.ps1` (about 1 GB), then point the
**Tests** page at `sqllogictest\test`, or on Linux/WSL run `bash tools/run_sqllogictest.sh build/tinyquery-cli sqllogictest/test`.

## Project structure

```
tinyquery/
├── src/core/          # the engine (no Qt): value, record, storage (VFS, WAL, txn), btree, parser,
│                      #   catalog, planner, exec, database, slt runner, bench
├── src/cli/           # tinyquery-cli: shell, exec, batch, slt, bench
├── src/app/           # Qt app: Query, Plan, Schema, Storage, Bench, Tests, Settings pages
├── src/kit/           # shared Material You kit (theme maths + Qt widgets, from pixelboy)
├── tests/             # GoogleTest suites, Qt smoke test, bundled sqllogictest files
├── tools/             # SQLite comparison benchmark, sqllogictest download and runner scripts
├── docs/              # file format notes and screenshots
└── setup.bat · run.bat · build_exe.bat · CMakeLists.txt
```

## Design notes

- **Pages are copy-on-write.** A transaction never changes a shared page. The first write copies it into the
  transaction's dirty set, so a reader can hold a page while a writer works. Rollback simply drops the copies.
- **WAL instead of a rollback journal.** A commit appends after-images of the dirty pages and `fsync`s once. Readers
  look a page up in the WAL index ("newest frame ≤ my snapshot") before the database file, which is what makes snapshot
  isolation cheap. A checkpoint only runs when no reader is active, so it never overwrites a page a reader still needs.
  The trade-off is one writer at a time, and a WAL that keeps growing while readers stay open.
- **Statement atomicity uses an undo log.** Each statement in an explicit transaction remembers the first version of
  every page it touches; an error restores just those pages. The first version copied the whole dirty-page map per
  statement, which made big transactions quadratic (7.2 s for the 200k-row insert, now 0.96 s).
- **Cells are packed from the end of the page.** Pointers grow forward and cell bytes grow backward, so most inserts
  are a `memmove` of a few pointers. Only splits rewrite whole pages. Deletes leave garbage until the next rewrite,
  and empty leaves stay linked (cursors skip them); a `VACUUM` is on the backlog.
- **The row layout is fixed per query level.** Every source in `FROM` owns a slice of one wide row, so join order
  can change without remapping column references, and correlated subqueries can address outer rows by `(depth, slot)`.
- **The cost model is simple.** Output rows count towards cost, so the planner avoids cross products in 64-table
  joins. `ANALYZE` stores the average rows per key prefix of every index, and the Plan page highlights estimates
  that are off by more than 10×.
- **Same semantics as SQLite on purpose.** Type affinity, comparison affinity, integer overflow to REAL and NULL
  handling follow SQLite, which is what lets its 6-million-record suite act as the test oracle.
- **Windows warnings.** GCC/Clang builds use `-Werror` with `-Wconversion`. The development sandbox can't run MSVC, so
  Windows builds use `/W4` without `/WX`, and the first Windows CI run is the real check.

## Limitations

Triggers, `ALTER TABLE`, `WITH`/CTEs, window functions, foreign keys, collations and date/time functions aren't
implemented. Index keys are limited to 1 KiB. Only one process at a time may open a database file.
[FUTURE_ADDONS.md](FUTURE_ADDONS.md) lists the planned work.

## Development

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release   # Linux needs qt6-base-dev qt6-svg-dev libgtest-dev
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
./build/src/app/tinyquery --screenshots docs/screenshots   # regenerate the README screenshots
```

CI runs clang-format and clang-tidy, builds and tests on Ubuntu (GCC, plus an AddressSanitizer/UBSan run of the engine
tests) and on Windows (MSVC + Qt 6.8.3). The test suite has 35 GoogleTest cases (values, records, B+trees, crash
fuzzing, MVCC, SQL semantics, the planner and the bundled sqllogictest files) plus a Qt smoke test.

## Licence

MIT © rrachitp
