# HTTP library

Seed's HTTP/1.x parser, bounded socket I/O, response framing, and optional TLS
helpers for Linux applications. Source APIs are in `src/http.sd` and
`src/http_tls.sd`.

## Response serialization

`http_response_headers` serializes a final response with a fixed-length body.
Final status codes must be in the 200–599 range. Informational 1xx responses are
not supported by this final-response builder. Responses with status 204, 205, or
304 must have an empty body. The builder omits `Content-Length` for 204 and 304,
and sends `Content-Length: 0` for 205; other responses receive the byte length of
the supplied body.

`http_stream_response_headers` starts a chunked response and rejects 204, 205,
and 304. The caller writes bounded chunks and terminates the stream with
`http_stream_end`.

Pass application headers as complete `Name: value` lines. Names must use the
HTTP token characters. Values reject control bytes and DEL, except horizontal
tab. The serializers own `Content-Length`, `Connection`, `Content-Type`, and
`Transfer-Encoding`; callers cannot add those fields. The `Content-Type` value is
validated with the same header-value rules. The low-level serializer permits
repeated application headers; higher-level response APIs may impose stricter
duplicate rules, such as the SeedWeb builder allowing repeated `Set-Cookie` only.

Use `http_header_add` to construct a validated header line, or
`http_header_line_valid` to validate an existing line before passing it to a
serializer. `examples/response_framing.sd` is a standalone consumer showing the
wire framing for 204, 205, and 304 responses. The response body and header limits
are enforced by the HTTP APIs.
