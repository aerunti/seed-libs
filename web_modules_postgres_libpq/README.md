# web_modules_postgres_libpq

Applies module-owned PostgreSQL migrations over `postgres_ffi` connections.
Register migrations in ascending per-module version order, then provide the
validated topological module order from `web_framework_module_order`. The
runner rejects duplicate or unenabled modules and stops on the first migration
error. Modules without migrations are allowed.

Metadata uses flat parallel lists for compatibility with the current Seed
collection model. SQL is trusted application source. Transaction and ledger
behavior is implemented by `pg_migrations_libpq`.

The Codekeep application is the current integration consumer; its disposable
PostgreSQL integration verifies schemas with foreign-key dependencies.


## Independent consumer example

`examples/migrate_modules.sd` registers three module migrations with foreign-key
dependencies and applies them in dependency order. It accepts a libpq connection
string as its only argument; configure the password in the service account's
`.pgpass` file. The example uses its own `seedweb_example_*` tables.

```sh
seedc examples/migrate_modules.sd /tmp/seed-web-migrate-example
chmod +x /tmp/seed-web-migrate-example
/tmp/seed-web-migrate-example "host=127.0.0.1 port=5432 dbname=seedweb user=seedweb"
```

Migration SQL is trusted application source. Add new forward versions to evolve
a deployed schema; do not edit SQL for a version already recorded in the ledger.
