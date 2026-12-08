# password

Linux password hashing through the system `libsodium` library. Libsodium
provides Argon2id and creates each salt from its secure random source.

`password_hash` uses t=2, m=19456 KiB, p=1 and returns a self-describing
encoded string suitable for storage. `password_verify` accepts only this
bounded profile before calling the native verifier. Inputs are limited to 4096
bytes. Applications must also rate-limit login attempts and set a password
policy.

## System dependency

The target must provide the libsodium runtime with the `libsodium.so.23` ABI
(Debian/Ubuntu package `libsodium23`). The package is Linux-only. It is not
compiled into SeedWeb executables.

Run the package test on Linux with:

```sh
../seed-lang/.build/seedc --check tests/password_test.sd
../seed-lang/.build/seedc tests/password_test.sd /tmp/password-test
chmod +x /tmp/password-test
/tmp/password-test
```

The profile meets OWASP's minimum Argon2id guidance: 19 MiB, two iterations,
and one lane. Re-evaluate its work factor on deployment hardware.
