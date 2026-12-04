# ISO 8583 - Week 10 Day 4 - Student starter

This is the **complete Day 3 TCP gateway and 57-DE NIBSS parser**, extended with an
**unfinished Day 4 SQLite RAII wrapper**. You must implement the wrapper and use it
to persist financial operations. The TCP gateway remains a transparent proxy;
it must not fabricate responses, apply merchant authorization rules, or change
forwarded data. See `../worksheet/DAY04_START_HERE.md` and the PDF worksheet
in that same directory.

## What's provided

- Fully working `gateway`, `session`, `logger`, `iso8583_parser` modules
- `include/database.hpp`, `src/database.cpp` with method bodies marked TODO
- `schema.sql` plus `tools/init_database.py` to provision a test database
- Public TCP and persistence acceptance suites
- Worksheet with general SQL questions and an SQLite C API quick reference

## Start

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j2
ctest --test-dir build --output-on-failure
python3 tools/init_database.py --db /tmp/day04.sqlite --reset
ISO8583_DB_PATH=/tmp/day04.sqlite ./build/gateway 127.0.0.1:8500 127.0.0.1:8501
```

Run the existing gateway regression:

```sh
python3 tests/test_gateway_integration.py --gateway ./build/gateway
```

Run the **Day 4** acceptance suite once you have implemented persistence:

```sh
python3 tests/public/test_persistence.py --gateway ./build/gateway
```

1. What is SQL injection? Explain the difference between the SQL statement and its bound parameter values,
and why parameterized queries protect against this vulnerability.

SQL injection is when a user input is set into a SQL string manipulating the query's logic using special characters that delimit the SQL command. SQL statement is the fixed command and the bound parameter values are the separate data inputs supplied. Parametrized queries protect against this because they are treated as literal data than executable commands.

2. Explain the purpose of a primary key and a foreign key in a relational database. Give an example of how
each could be used in a transaction-processing system.

A primary key is used to uniquely identify every row in a table and a foreign key is used to link or refer to another primary key in a different table to ensure relationships. This could be used in a refunds table, where the refund case has its own primary key and refers with a foreign key to a table on a specific transaction's primary key.

3. A transaction requires two related database updates, but the second one fails. Explain atomicity and how
COMMIT and ROLLBACK preserve a consistent result.

Atomicity means that a sequence of operations succeeds completely or fails completely, nothing in between. If you need to do two updates for a single transaction, COMMIT only saves both changes if they both succeed, while ROLLBACK will undo everything if any of them fail.

4. Two database clients read the same record and both attempt to update it. What is a lost update? Explain one
database-level method of preventing it.

lost update occurs when two clients read the same record simultaneously and both save changes, causing the second write to blindly overwrite the first client's update. A database prevents this using pessimistic write locking, which forces the second client to wait until the first client finishes and commits before reading or modifying the row.

5. A database contains millions of transaction records. Explain how an index can speed up searches by a
transaction reference and date, and identify one cost of maintaining indexes.

An index stores columns like transaction reference and date in a sorted tree structure, allowing the database to jump directly to matching records instead of scanning millions of rows one by one. The main cost of maintaining an index is slower writes and extra disk space, because every INSERT, UPDATE, or DELETE must also update the index alongside the main table.
