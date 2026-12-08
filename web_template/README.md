# web_template

Minimal server-side HTML rendering with escaped dynamic values by default.
Trusted templates use `{{key}}` placeholders. Every substitution escapes `&`,
`<`, `>`, double quotes, and apostrophes. Missing keys, malformed placeholders,
duplicate context keys, and oversized input fail without returning partial HTML.
The package intentionally has no raw interpolation API; templates should be
maintained as trusted application source.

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

