# web_auth_oidc_config

Reusable file-based configuration for optional OpenID Connect sign-in. It
validates the provider settings, discovers HTTPS metadata, checks client
authentication compatibility, and returns an explicit WebAuthOidcConfig.
An empty path returns a disabled configuration. Configuration files are
UTF-8 key=value text with # comments and duplicate/unknown keys rejected.

Supported keys are metadata_url, issuer, client_id, client_secret,
tenant_id, redirect_uri, scopes, and identity_mode. The default scopes
are openid profile email; the default identity mode is tenant_object, which
requires a tenant UUID. Use issuer_subject for generic OIDC. Public clients
may omit client_secret only when provider metadata advertises no client
authentication. Treat the configuration file as sensitive and restrict access
to the service account.


## Independent consumer example

`examples/load_config.sd` demonstrates the optional disabled state and loading
an enabled configuration. With a file path, loading validates the file and
performs HTTPS provider discovery before returning the configuration. The
example never prints the client secret or provider URLs.

```sh
seedc examples/load_config.sd /tmp/seed-web-oidc-config-example
chmod +x /tmp/seed-web-oidc-config-example
/tmp/seed-web-oidc-config-example
/tmp/seed-web-oidc-config-example config/oidc.env
```

The second command requires an administrator-configured provider and working
TLS validation. Keep the config file readable only by the service account.
