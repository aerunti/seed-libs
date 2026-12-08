# secure_random

Linux cryptographically secure random values through libsodium.

secure_random_hex(byte_count) returns lowercase hexadecimal for 1 to 1024
random bytes. This package has no Seed package dependencies. The target system
must provide libsodium.so.23.

Use this package for opaque request identifiers, nonces, and other random
values. Authentication and secret storage policies remain the responsibility
of the consuming application.
