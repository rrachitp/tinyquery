# Future add-ons

Ideas for the next versions, roughly in priority order. Each one should come with tests and, where it changes
speed, a before/after number from `tools/bench_compare.py`.

## SQL features
- **Triggers** (`CREATE TRIGGER … BEFORE/AFTER INSERT/UPDATE/DELETE`, `NEW`/`OLD`). These are the last 23 failing
  sqllogictest records.
- **Common table expressions** (`WITH`, including `WITH RECURSIVE`).
- **Window functions** (`row_number`, `rank`, running `sum` … `OVER (PARTITION BY … ORDER BY …)`).
- `ALTER TABLE ADD COLUMN / RENAME`, foreign keys, `CHECK` constraints (parsed today but not enforced).
- Date and time functions, `printf`, `json_*`, collations (`NOCASE`).
- Prepared statements with `?` parameters and a C API.

## Storage
- `VACUUM` (rebuild trees and give free pages back to the OS) and page merging on delete.
- Index keys larger than 1 KiB through overflow pages.
- Multi-process locking (a shared-memory WAL index like SQLite's `-shm` file).
- Optional page compression and encryption at rest (AES-GCM per page).

## Speed
- Avoid decoding whole records: lazy column access in scans and covering-index scans.
- Use index order to skip `ORDER BY` sorts and for `MIN`/`MAX`.
- Statistics histograms for range estimates, and multi-column statistics.
- Batched (vectorised) execution for scans and aggregates.

## App
- Visual query builder and an ER diagram of the schema.
- Result export (CSV, JSON) and CSV import.
- Live transaction view: open two connections side by side to watch MVCC snapshots.
- Plan comparison between two queries or before/after `ANALYZE`.
