"""Runs the same SQL workload through tinyquery-cli and the sqlite3 shell and prints a comparison table.

Both engines parse every statement from text and write to a file on the same disk. SQLite runs in WAL mode
with synchronous=FULL, which matches tinyquery (it fsyncs the WAL on every commit).

usage: python tools/bench_compare.py path/to/tinyquery-cli [rows]
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time

CLI = sys.argv[1]
ROWS = int(sys.argv[2]) if len(sys.argv) > 2 else 100_000
SQLITE = shutil.which("sqlite3")
if not SQLITE:
    sys.exit("sqlite3 shell not found (install it, e.g. winget install SQLite.SQLite or apt install sqlite3)")

rng = random.Random(7)
cities = ["Mumbai", "Pune", "Delhi", "Bengaluru", "Chennai", "Kolkata", "Hyderabad", "Jaipur"]


def phase_insert():
    out = ["BEGIN;"]
    for i in range(1, ROWS + 1):
        out.append(f"INSERT INTO users VALUES({i}, 'user{i}', {18 + rng.randrange(60)}, '{rng.choice(cities)}', {rng.randrange(10000) / 100});")
    for i in range(1, ROWS + 1):
        out.append(f"INSERT INTO orders VALUES({i}, {1 + rng.randrange(ROWS)}, {rng.randrange(100000) / 100}, '{'open' if rng.random() < 0.25 else 'paid'}');")
    out.append("COMMIT;")
    return out


phases = [
    ("create tables", ["CREATE TABLE users(id INTEGER PRIMARY KEY, name TEXT, age INTEGER, city TEXT, score REAL);",
                       "CREATE TABLE orders(id INTEGER PRIMARY KEY, user_id INTEGER, amount REAL, status TEXT);"]),
    (f"insert {2 * ROWS:,} rows (1 transaction)", phase_insert()),
    ("500 autocommit updates (fsync each)", [f"UPDATE users SET score = score + 1 WHERE id = {1 + rng.randrange(ROWS)};" for _ in range(500)]),
    ("10,000 rowid lookups", [f"SELECT name FROM users WHERE id = {1 + rng.randrange(ROWS)};" for _ in range(10_000)]),
    ("build 2 indexes", ["CREATE INDEX users_name ON users(name);", "CREATE INDEX orders_user ON orders(user_id);"]),
    ("10,000 secondary-index lookups", [f"SELECT age FROM users WHERE name = 'user{1 + rng.randrange(ROWS)}';" for _ in range(10_000)]),
    ("20 x full scan + GROUP BY", ["SELECT city, count(*), avg(score) FROM users GROUP BY city;"] * 20),
    ("200 rowid range scans (1,000 rows)", [f"SELECT sum(score) FROM users WHERE id BETWEEN {lo} AND {lo + 1000};" for lo in (1 + rng.randrange(ROWS) for _ in range(200))]),
    ("5 x join + GROUP BY", ["SELECT u.city, sum(o.amount) FROM users u JOIN orders o ON o.user_id = u.id WHERE o.status = 'open' GROUP BY u.city;"] * 5),
]


def run(cmd, sql, cwd):
    t = time.perf_counter()
    subprocess.run(cmd, input=sql, text=True, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, check=True)
    return time.perf_counter() - t


def baseline(cmd, cwd, header=""):
    # Process start-up time, subtracted from every phase.
    return min(run(cmd, header + "SELECT 1;\n", cwd) for _ in range(5))


with tempfile.TemporaryDirectory() as d:
    tq_cmd = [CLI, "batch", os.path.join(d, "bench.tq")]
    sq_cmd = [SQLITE, os.path.join(d, "bench.sqlite")]
    pragmas = "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;\n"
    run(sq_cmd, pragmas, d)
    tq0 = baseline(tq_cmd, d)
    sq0 = baseline(sq_cmd, d, pragmas)
    print(f"{'workload':40} {'tinyquery':>12} {'SQLite ' + subprocess.run([SQLITE, '--version'], capture_output=True, text=True).stdout.split()[0]:>14} {'ratio':>8}")
    for name, stmts in phases:
        sql = "\n".join(stmts) + "\n"
        t1 = max(0.0, run(tq_cmd, sql, d) - tq0)
        t2 = max(0.0, run(sq_cmd, pragmas + sql, d) - sq0)
        ratio = t1 / t2 if t2 > 0 else float("nan")
        print(f"{name:40} {t1 * 1000:10.0f} ms {t2 * 1000:12.0f} ms {ratio:7.1f}x")
