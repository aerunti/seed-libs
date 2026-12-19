# json

Flat JSON document model for Seed. The API stores parsed nodes in parallel arenas so callers can inspect nested documents without recursive value copies. The DOM is schema-free: callers validate root type, required fields, field types and domain constraints themselves (`tests/json_test.sd` pins that pattern).

## Safe parsing of external input

`json_parse_into` is the safe default for external input: it reports malformed input as `Result.Err` instead of dying. Use `json_try_parse` when you need explicit byte and nesting limits:

```seed
let doc = json_new();
match json_try_parse(ref doc, body, 65536, 8) {
  Result.Ok(parsed) => { /* inspect doc */ }
  Result.Err(error) => { /* return a client error */ }
}
```

The wrapper validates JSON syntax, a caller-provided byte limit, and maximum nesting depth before invoking the DOM parser. The wrapper reports malformed JSON, trailing data, invalid limits, and size/depth violations through `Result.Err`. The current DOM parser does not replace application schema validation: callers must check root type, field types, duplicate keys, allowed fields, and domain constraints.

Run the unit test with `seedc tests/json_test.sd /tmp/json-test && /tmp/json-test`.
