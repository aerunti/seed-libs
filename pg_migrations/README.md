# pg_migrations

Reusable PostgreSQL migration ledger and transactional runner for Seed packages.

Each module owns a sequence of positive, gap-free integer versions and stable
migration keys. The runner serializes competing startup processes with a
PostgreSQL advisory transaction lock. Migration statements and their ledger
record commit together; any failed statement rolls back the transaction.

For each new version, the ledger stores a SHA-256 fingerprint of the ordered
SQL statements. Reapplying the same version is a no-op only when its key and
fingerprint match. Editing SQL under an applied version fails startup; schema
changes must use a new forward migration. Existing ledger rows created before
fingerprints were added remain readable with an empty checksum and cannot be
verified against their original source.

Migration SQL is trusted application source. Values written to the ledger use
parameterized queries. This package does not provide automatic down migrations.

Call pg_migrations_apply with a database socket, module key, version, migration
key, a list of SQL statements, and applied_at in Unix seconds. Result.Ok(true)
means the migration was applied; Result.Ok(false) means it was already present.
