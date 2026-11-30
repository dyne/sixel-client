# Linux SSH PTY

The desktop build requires libssh2 development headers and its runtime library
(tested: Debian libssh2 1.11.1, OpenSSL backend). The portable headless build
still needs no network library. Existing replay arguments continue to work.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
./build/sixel-client alice@server.example --identity /absolute/path/id_ed25519 \
  --known-hosts /absolute/path/known_hosts --port 2222 --compress
```

This first authentication path supports an unencrypted OpenSSH-format Ed25519
private key in an explicitly selected file. That exact format/type was tested
against OpenSSH. The client does not prompt for passphrases or passwords, use
an agent, read SSH config or choose a default identity. Keep private identity
files readable only by their owner. User and hostname are required; port
defaults to 22. Hostnames and numeric IPv4/IPv6 addresses are resolved before
opening the window. Subsequent connection attempts and SSH setup are
nonblocking, with a 30-second setup deadline; resolved addresses are tried in
order. DNS resolution itself uses the system's synchronous resolver.

Enroll the server's independently verified public host key in the explicit
OpenSSH known_hosts file before connecting. The client never adds entries.
Port 22 matches the hostname; every nondefault port requires the literal
`[server.example]:2222` enrollment, or its OpenSSH hashed representation.
A plain hostname enrollment cannot authorize a different port. Unknown keys,
wrong keys, wrong ports and unreadable files fail before client authentication.
There is no accept-new or verification bypass. The exact-name lookup uses
[libssh2_knownhost_check](https://libssh2.org/libssh2_knownhost_check.html),
avoiding the generic-host fallback of checkp at nondefault ports.

One xterm-compatible PTY carries shell input, VT replies, mouse events and raw
host bytes. Its initial rows/columns come from SDL's measured text grid and
its pixel dimensions from the actual drawable. Every valid geometry change
sends a PTY window-change request. Transient tiny/minimized drawables retain
the last valid geometry as in replay mode. Xsixel still needs restarting at
its new viewport size. No SSH command output is interpreted as a local command.

Each event-loop iteration makes a nonblocking SSH step and reads at most
16 KiB. Outgoing bytes use one ordered 1 MiB bounded queue; a pending
[short write](https://libssh2.org/libssh2_channel_write_ex.html) keeps its
buffer address and length unchanged across EAGAIN. Exhaustion reports an error
and disconnects rather than silently dropping input. Diagnostics go to stderr,
outside the VT stream. EOF closes the desktop client; closing the window aborts
the owned socket without waiting for a peer close handshake. An incomplete
SIXEL frame at disconnect cannot stall the GUI.

`--compress` enables libssh2's compression negotiation before handshake,
as required by [its session flag API](https://libssh2.org/libssh2_session_flag.html).
Compression is optional and depends on the server. The controlled OpenSSH test
records both negotiated directions (`zlib@openssh.com` in the tested setup);
without the flag both are `none`.

For the live producer workflow, sanitized directional recordings and Linux
delivery, see [Linux desktop over SSH](linux-workflow.md).

## Controlled tests

The opt-in integration test requires OpenSSH server/client tools and Python 3:

```sh
cmake -S . -B build -DSIXEL_SSH_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

It binds only 127.0.0.1 on a dynamic high port, creates disposable host and
client keys under the build evidence directory, and removes all key material
and server logs in cleanup. It never reads or changes user SSH files. The
forced test command runs an ordinary `/bin/sh` echo exchange, checks PTY
geometry/resize, sends split queries and the recorded si fixture, reads exact
VT replies and a pixel mouse press, checks a 128 KiB ordered upload, and exits
mid-frame. Captured host bytes replay into a second VT context; framebuffer,
text grid and cursor must match. Tests include numeric and hostname targets,
compression on/off, and pre-authentication refusal cases.
The normal build also runs a test-only socket shim against the real server,
forcing short system calls and recurring EAGAIN. A resize requested while
output is pending must reach the PTY after that pending write completes. The
shim is omitted from sanitizer builds to preserve sanitizer runtime ordering;
all ordinary transport integration cases still run there.

On hosts whose installed sshd cannot allocate an unprivileged PTY, provide a
task-local test server using `SIXEL_TEST_SSHD`, `SIXEL_TEST_SSHD_SESSION` and
`SIXEL_TEST_SSHD_AUTH`. Our restricted Linux test used OpenSSH 10.3p1's Debian
orig source, configured with `--disable-utmp --disable-utmpx --disable-wtmp
--disable-wtmpx --disable-lastlog --disable-libutil`. Its sole test adaptation
returns from `pty_setowner` after stat when the effective uid is nonzero and
both the account and PTY already belong to it, retaining existing permissions.
Authentication, crypto, SSH channels, PTY allocation and window-size handling
remain the real OpenSSH implementation. This adapted server is a disposable
test artifact; no system server or permission was changed. Installed-server
PTY behavior is not claimed for this restricted host.

With `SIXEL_DESKTOP_TESTS=ON`, Xvfb and Python Xlib, CTest also checks native
resize, expose and immediate window close while an owned loopback peer holds
the SSH handshake, alongside the full existing SDL replay matrix. Evidence is
native Linux X11 in a virtual desktop; physical-monitor and live si/Window
Maker acceptance are separate workflow checks.
