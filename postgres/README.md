# postgres

PostgreSQL clients for Seed, in one package with two backends:

- `src/postgres.sd` — native PostgreSQL v3 frontend/backend client
  (cleartext and SCRAM-SHA-256 auth, simple and extended queries, typed
  text results). No TLS or MD5 yet; IPv4/IPv6 literals; one result set
  per query.
- `src/postgres_ffi.sd` — optional driver over the system libpq
  (`libpq.so.5`, `libpq.dll` on Windows, Homebrew libpq on macOS), for
  `sslmode` and older servers. Declared in `seed.toml`
  `system_requires`; treat it as opt-in where libpq is absent.
- `src/pg_migrations.sd` — transactional, versioned migration ledger over
  the native client.
- `src/pg_migrations_libpq.sd` — the same ledger over libpq connections.

## Migrations

Each module owns a sequence of positive, gap-free integer versions and
stable migration keys. The runner serializes competing startup processes
with a PostgreSQL advisory transaction lock. Migration statements and
their ledger record commit together; any failed statement rolls back the
transaction.

For each new version, the ledger stores a SHA-256 fingerprint of the ordered
SQL statements. Reapplying the same version is a no-op only when its key and
fingerprint match. Editing SQL under an applied version fails startup; schema
changes must use a new forward migration. Existing ledger rows created before
fingerprints were added remain readable with an empty checksum and cannot be
verified against their original source.

Migration SQL is trusted application source. Values written to the ledger use
parameterized queries. There are no automatic down migrations.

Call `pg_migrations_apply` with a database socket, module key, version,
migration key, a list of SQL statements, and applied_at in Unix seconds.
Result.Ok(true) means the migration was applied; Result.Ok(false) means it
was already present. The libpq variant is `pgf_migrations_apply(conn, ...)`.

## History

This package absorbed the former top-level `postgres_ffi`,
`pg_migrations` and `pg_migrations_libpq` packages (merged 2026-12-09);
their module files keep their names under `src/`.
