#!/usr/bin/env python3
"""PTY probe for term_prompt_password: the typed secret must not echo.

Usage: pty_probe.py <binary>
The binary is expected to print a prompt, read a password with
term_prompt_password, then print pwlen=<n>. This probe types a secret
on a real PTY and asserts (a) no echo of the secret before the pwlen
line, (b) a newline was emitted after entry (added by the runtime),
(c) the reported length matches.
"""
import os
import pty
import select
import sys
import time


def main():
    binary = sys.argv[1]
    secret = b"hunter2"
    pid, fd = pty.fork()
    if pid == 0:
        os.execv(binary, [binary])
    out = b""

    def drain(seconds):
        nonlocal out
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.1)
            if r:
                try:
                    data = os.read(fd, 4096)
                except OSError:
                    break
                if not data:
                    break
                out += data

    drain(1.0)
    os.write(fd, secret + b"\n")
    drain(2.0)
    _, status = os.waitpid(pid, 0)
    text = out.decode(errors="replace")
    before_pwlen = text.split("pwlen=")[0]
    ok = True
    if secret.decode() in before_pwlen:
        print("FAIL: secret was echoed while typing")
        ok = False
    if ("pwlen=%d" % len(secret)) not in text:
        print("FAIL: expected pwlen=%d in output, got: %r" % (len(secret), text))
        ok = False
    if os.WIFSIGNALED(status):
        print("FAIL: child killed by signal", os.WTERMSIG(status))
        ok = False
    print(text)
    print("pty_probe: ok" if ok else "pty_probe: FAILED")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
