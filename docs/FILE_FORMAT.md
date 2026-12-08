# File format

tinyquery stores a database in two files: `name.tq` (the pages) and `name.tq-wal` (the write-ahead log). All integers are
little-endian.

## Pages

The database file is an array of 4,096-byte pages numbered from 1.

**Page 1: header**

| Offset | Size | Field |
|---:|---:|---|
| 0 | 16 | magic `tinyquery db v1\0` |
| 16 | 4 | page size (4096) |
| 20 | 4 | page count |
| 24 | 4 | first free page (0 = none) |
| 28 | 4 | number of free pages |
| 32 | 4 | root page of the schema table (always 2) |
| 36 | 4 | schema cookie: bumped by every DDL statement so connections reload the catalog |
| 40 | 4 | change counter: bumped by every commit |

**B+tree pages**

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 | type: 1 table leaf, 2 table interior, 3 index leaf, 4 index interior |
| 1 | 2 | number of cells |
| 3 | 4 | interior: right-most child; leaf: next leaf (0 = last) |
| 7 | 2 | start of the cell content area |
| 9 | 2 × n | cell offsets, in key order |

Cells are packed from the end of the page towards the offset array, so the free space is in the middle.

| Cell | Layout |
|---|---|
| table leaf | varint rowid (zig-zag), varint payload length, first ≤1024 payload bytes, then a 4-byte overflow page number if longer |
| table interior | 4-byte left child, varint rowid (zig-zag): every rowid in the child is ≤ this one |
| index leaf | varint key length, key (a record whose last value is the rowid) |
| index interior | 4-byte left child, varint key length, key |

Overflow pages hold a 4-byte next-page number and up to 4,092 payload bytes. A free page holds the next free page number
at offset 0.

**Records** are a varint value count followed by, for each value, a type byte (0 NULL, 1 INTEGER, 2 REAL, 3 TEXT, 4 BLOB)
and its payload: a zig-zag varint, 8 bytes of IEEE double, or a varint length plus bytes. Index keys compare value by value
with SQLite's ordering (NULL < numbers < text < blobs).

**Schema table** (page 2): rows of `(type, name, tbl_name, rootpage, sql)`, like `sqlite_schema`. `ANALYZE` writes
`tq_stat1(tbl, idx, stat)` with the row count and the average number of rows per key prefix of each index.

## Write-ahead log

A 32-byte header (magic `0x74715741`, version, page size, checkpoint sequence, two random salts, checksum) is followed by
frames of a 24-byte header plus one page:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | page number |
| 4 | 4 | 1 on the last frame of a transaction (commit), otherwise 0 |
| 8 | 8 | the two salts from the WAL header |
| 16 | 8 | cumulative checksum over every frame header and page so far |

A frame is valid only if its salts match and its checksum continues the chain. On open, recovery keeps every frame up to
the last valid commit frame and truncates the rest. Readers look a page up in the newest frame at or before their
snapshot, then fall back to the database file. A checkpoint copies the newest version of each page into the database
file, `fsync`s it, and then starts a new WAL with fresh salts.
