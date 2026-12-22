# password

Linux password hashing with pure-Seed Argon2id (`crypto/src/argon2.sd`) and
`getrandom` salts (`io/src/io.sd`). No libsodium or other external cryptography
library is linked: the kernel is the only boundary.

`password_hash` uses t=2, m=19456 KiB, p=1 and returns a self-describing
encoded string suitable for storage. `password_verify` accepts only this
bounded profile before running Argon2id. Inputs are limited to 4096 bytes.
Applications must also rate-limit login attempts and set a password policy.
Encoded hashes are byte-compatible with libsodium's Argon2id string format, so
existing libsodium-produced hashes verify unchanged.

## Runtime requirements

Linux x86-64 syscalls `getrandom` and anonymous private `mmap`. The Argon2id
memory matrix is mapped per call and unmapped before returning, so it does not
charge the task arena. The package is Linux-only. It is not compiled into
SeedWeb executables.

Run the package test on Linux with:

```sh
../seed-lang/.build/seedc --check tests/password_test.sd
../seed-lang/.build/seedc tests/password_test.sd /tmp/password-test
chmod +x /tmp/password-test
/tmp/password-test
```

The profile meets OWASP's minimum Argon2id guidance: 19 MiB, two iterations,
and one lane. A pure-Seed implementation is slower than C libsodium; measure
the work factor on deployment hardware.
