# i18n

Application-driven locale negotiation and flat JSON message lookup.

- i18n_pick negotiates supported locales from an Accept-Language header.
- i18n_pick_preferred first honors a supported account locale, then negotiates
  Accept-Language, then returns the application's fallback.
- i18n_message reads one string from a flat JSON catalog.

Account locale values are treated as untrusted stored data: unsupported values
are ignored. Applications own persistence, preference controls, catalogs, and
the fallback locale. This package is independent of web frameworks.
