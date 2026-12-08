# json

Experimental flat JSON document model for Seed. The API stores parsed nodes in parallel arenas so callers can inspect nested documents without recursive value copies.

## Safe parsing of external input

`json_parse_into` retains its historical fatal-error behavior for malformed input. For network or other untrusted data, call `json_try_parse` instead:

```seed
let doc = json_new();
match json_try_parse(ref doc, body, 65536, 8) {
  Result.Ok(parsed) => { /* inspect doc */ }
  Result.Err(error) => { /* return a client error */ }
}
```

The wrapper validates JSON syntax, a caller-provided byte limit, and maximum nesting depth before invoking the DOM parser. The wrapper reports malformed JSON, trailing data, invalid limits, and size/depth violations through `Result.Err`. The current DOM parser does not replace application schema validation: callers must check root type, field types, duplicate keys, allowed fields, and domain constraints.

Run the unit test with `seedc tests/json_test.sd /tmp/json-test && /tmp/json-test`.
