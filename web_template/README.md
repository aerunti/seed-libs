# web_template

Minimal server-side HTML rendering with escaped dynamic values by default.
Trusted templates use `{{key}}` placeholders, plus `{{#if}}`,
`{{#each name}}` over `name_0`/`name_1`... entries and `{{> partial}}`
includes. Every substitution escapes `&`, `<`, `>`, double quotes, and
apostrophes. Missing keys, malformed placeholders, duplicate context keys, and
oversized input fail without returning partial HTML. The package intentionally
has no raw interpolation API; templates should be maintained as trusted
application source.

Bounds: template source 256 KiB, rendered output 1 MiB, 512 expanded
directives, 4096 context keys (and 4096 partial keys separately), and each
`{{#each}}` expands at most the context key count. Context keys are sorted
once per render, so duplicate rejection is O(n log n) and lookups are O(log n).

This is an escaping primitive, not a full template language. It does not parse
HTML context, sanitize URLs, or make untrusted template source safe. Use it for
text and quoted attribute values; validate URL schemes and other context-specific
values in application code.

Compile and run the unit check with the Seed compiler:

```sh
../seed-lang/.build/seedc --check tests/web_template_test.sd
../seed-lang/.build/seedc tests/web_template_test.sd /tmp/web-template-test
chmod +x /tmp/web-template-test
/tmp/web-template-test
```
## Framework-independent consumer example

`examples/render_form.sd` imports `web_template` directly and does not depend on
SeedWeb or `web_framework`. It keeps template source in the application and
passes title, name, and summary as dynamic context, which the package HTML-
escapes before rendering.

```sh
/opt/sandbox/seed-lang/.build/seedc --check examples/render_form.sd
/opt/sandbox/seed-lang/.build/seedc examples/render_form.sd /tmp/web-template-example
chmod +x /tmp/web-template-example
/tmp/web-template-example '<script>' 'A & B' 'Use <b>trusted</b> templates'
```

The output contains escaped dynamic values. The template itself must remain
trusted source; this package does not sanitize URLs or arbitrary HTML.

