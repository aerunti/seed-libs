# pg_migrations_libpq

Transactional, versioned PostgreSQL migrations over seed-libs/postgres_ffi.
This adapter provides the same gap-free ledger, per-version advisory lock,
parameterized writes, SQL fingerprints, and rollback behavior as pg_migrations
for applications that use libpq and .pgpass.

For each new version, the ledger stores a SHA-256 fingerprint of the ordered
SQL statements. Reapplying the same version is a no-op only when its key and
fingerprint match. Editing SQL under an applied version fails startup; add a
new forward migration. Existing ledger rows without fingerprints remain
readable with an empty checksum and cannot be verified against their original
source. Migration SQL is trusted application source.

Call pgf_migrations_apply with an open libpq connection handle and a non-empty
list of SQL statements.
