# mime

MIME parser/builder test suite: `tests/mime_test.sd` (Seed). See `seed-apps/seed-mail` and `docs/SPECS.md` there for the product contract. Includes `mime_build_attachments` for multipart/mixed text + attachment lists (sanitized header-safe filenames/types, base64 76-column, binary payload bytes in strings).
