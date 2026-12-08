# web_modules_postgres

PostgreSQL migration lifecycle for SeedWeb module assemblies. The library keeps
module names, versions, keys, statement offsets, and SQL in parallel lists to
fit Seed's current collection model. It has no HTTP or handler dependency.

Register each module migration in ascending, gap-free order with
`web_modules_postgres_migration_register`, then pass the application's
validated topological module order to `web_modules_postgres_migrate`. Enabled
modules without migrations are allowed. Database work uses `pg_migrations`,
which serializes each version with a PostgreSQL advisory transaction lock,
executes statements transactionally, and records the version only on commit.
A migration failure returns an error naming the module and stops startup.

SQL is trusted application code. Keep each module's writes within its own
schema boundary and expose documented functions for cross-module operations.

Metadata validation and dependency-ordered PostgreSQL application are covered
by the disposable cluster integration harness in
`web_auth_postgres/tests/run-postgres-integration.sh`.
