# persist

Neutral persistence contract over the `sqlite`, `mysql`, and `postgres`
seed-libs drivers. One handle type plus a caller-owned socket variable,
three operations, and a fingerprinted migration ledger, so application
modules can be written once and run on any supported backend.
PostgreSQL remains the primary production target.

## API

```seed
let error = "";
let handle = db_open_sqlite(":memory:", ref error); // or db_handle_for(...)
let socket = db_dummy_socket();                     // SQLite ignores it
let created = db_exec(ref handle, ref socket,
    "create table t (id integer primary key, name text)");
let inserted = db_run(ref handle, ref socket,
    "insert into t (id, name) values (?, ?)", params);
```

- `db_open_sqlite(path, ref error) -> DbHandle` — embedded SQLite; applies
  `journal_mode=WAL`, `busy_timeout`, and `foreign_keys` pragmas.
- `db_socket_open_mysql(...)` / `db_socket_open_postgres(...)` —
  `Result[file, string]` delegating to the drivers (the `pg_worker_open`
  ownership pattern: the socket lives in the caller's scope). Pair the
  socket with `db_handle_for(DB_BACKEND_MYSQL|DB_BACKEND_POSTGRES)`.
- `db_exec` / `db_query` / `db_run` — dispatch to the backend driver.
  Callers always use `?` placeholders; PostgreSQL SQL is rewritten to
  `$1..$n` outside single-quoted literals.
- `db_begin` / `db_commit` / `db_rollback` — transaction control
  (MySQL uses `start transaction`).
- `db_value_int_checked` / `db_value_text_checked` — kind-checked cells.
- `db_migrate_apply(ref handle, ref socket, module_key, version,
  statements, applied_at) -> Result[bool, string]` — versioned migration
  with the `seedweb_migrations` ledger (SHA-256 fingerprint per version,
  idempotent reapply, tamper fails closed), following the `pg_migrations`
  rules on every backend. `db_migration_applied` reports 1/0/-1.
- `db_row_int` / `db_row_text` / `db_row_text_nullable` — bounds- and
  kind-checked row/column mapping helpers.
- `db_page_offset` / `db_paginate_sql` / `db_query_page` — page/limit
  validation and parameterized `limit ? offset ?` query execution across
  backends (rejects base SQL that already has a `limit` clause).
- `db_pool_new` / `db_pool_acquire` / `db_pool_release` / `db_pool_in_use` /
  `db_pool_rejected` / `db_pool_run` / `db_pool_run_timeout` — bounded
  connection leases over caller-owned connections. The language owns sockets
  at the caller's scope (a `file` cannot move out of a resource or a list),
  so the pool bounds and accounts concurrent use instead of caching idle
  sockets; a full pool rejects and counts the lease.
- `db_run_prepared(ref handle, ref socket, sql, params)` — native prepared
  path (PostgreSQL extended protocol, SQLite prepared statements, MySQL
  `COM_STMT_PREPARE/EXECUTE/CLOSE` with binary parameters; MySQL falls back to
  the text protocol for result-set or float-parameter statements).
- `db_statement_timeout(ref handle, ref socket, ms)` — socket read/write
  deadline plus PostgreSQL server-side `statement_timeout`; MySQL uses the
  socket deadline; SQLite (embedded, `busy_timeout`) is a no-op success.
- `db_close(ref handle, socket)` — consumes the socket on socket backends.

## Backend notes

- **PostgreSQL** (native driver): primary target; full transaction and
  migration semantics including transactional DDL.
- **MySQL/MariaDB**: DDL implicit-commits, so a failed migration cannot
  roll back already-executed DDL statements.
- **SQLite**: single-writer embedded target (WAL + `busy_timeout=5000`);
  does not promise PostgreSQL/MySQL concurrency behavior.

Backend-specific features stay outside this contract and must fail closed
with an explicit unsupported-backend error rather than silently degrading.

## Tests

`tests/persist_test.sd` runs the same scenario (DDL, parameterized
insert/select, transaction rollback, migration apply/reapply/tamper)
against SQLite `:memory:` always, and against MySQL/PostgreSQL when a
server answers on the standard loopback ports with user/database
`seed`/`seed`. SeedWeb's `tools/db-integration.sd` runs the suite against
disposable Podman containers for all three backends.
