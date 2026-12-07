# SSH connections

Use your existing SSH account to open a desktop, start a shell or run a command.
All three use your usual SSH port. A managed desktop starts Xsixel under your
remote account and carries its display and input over that connection.

## Connection form

Run `sixel-desktop` without arguments to open the form. Enter the host, remote
username, and port, then point the form at your private key and OpenSSH
`known_hosts` file. The default paths are `~/.ssh/id_ed25519` and
`~/.ssh/known_hosts`. File paths starting with `~/` resolve from your home
directory. These fields stay filled while this instance is open.

Select **Start an Xsixel X11 session** for a desktop. Leave **Window manager**
blank for Window Maker, or enter an installed executable such as `openbox`.
If the checkbox is missing, this build has no embedded Xsixel. See
[Get the app](../README.md#get-the-app) for a desktop-capable package or build.

For an interactive shell, clear the checkbox and leave **Command** empty. Enter a command such as
`uname -a` to run it on the remote host. The terminal keeps the output visible
after the command exits and shows the exit status in the window title. Close
the terminal window to return to the connection form.

## Command line

```sh
sixel-desktop alice@server.example --identity /absolute/path/id_ed25519 \
  --known-hosts /absolute/path/known_hosts --port 2222
```

Add `--command 'uname -a'` to run one remote command. This returns the remote
exit status. Use `--record-host FILE` to save the resulting VT stream.

Add `--xsixel` instead of `--command` to start your window manager.

## SSH keys and host verification

Your account’s public key must be authorized on the remote machine. Keep the
matching private key on the computer running sixel-desktop.

The client supports an unencrypted OpenSSH-format Ed25519 private key in a
selected file. This format was tested against OpenSSH. Keep private key files
readable only by their owner. The form and CLI use key-file authentication.
User and host are required, and the port defaults to 22. The form resolves
hostnames on a worker so the window can be closed during lookup. Direct CLI
connections resolve before opening a window. Connection attempts and SSH
setup are nonblocking, with a 30-second setup deadline and resolved addresses
tried in order.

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
host bytes. Shell and command sessions take rows and columns from SDL's
measured text grid and pixel dimensions from the drawable. Every valid geometry
change sends a PTY window-change request for these sessions. Transient
tiny/minimized drawables retain the last valid terminal geometry as in replay
mode. No SSH command output is interpreted as a local command.

Each event-loop iteration makes a nonblocking SSH step and reads at most
16 KiB. Outgoing bytes use one ordered 1 MiB bounded queue; a pending
[short write](https://libssh2.org/libssh2_channel_write_ex.html) keeps its
buffer address and length unchanged across EAGAIN. Exhaustion reports an error
and disconnects rather than silently dropping input. Diagnostics stay outside
the VT stream. Direct CLI connections close the window at EOF. Closing a live
terminal aborts its socket without waiting for a peer close handshake. An
incomplete SIXEL frame at disconnect cannot stall the GUI.

The GUI and CLI request SSH compression by default, including for Xsixel
sessions. The connection uses compression when the server supports it and
continues uncompressed otherwise. Pass `--no-compress` to disable it on the
command line. `--compress` remains available to enable it explicitly.

For the live producer workflow, sanitized directional recordings and Linux
delivery, see [Linux desktop over SSH](linux-workflow.md).

## Embedded Xsixel

The Windows and macOS releases include Xsixel for x86-64 and AArch64 Linux
SSH hosts. On Linux, [build with Xsixel](linux-desktop.md#build-with-xsixel). The connection form selects **Start an Xsixel X11 session** by
default in the Windows and macOS packages. Leave **Window manager** blank to use Window Maker, or
enter the executable name of an installed foreground window manager, such as
`openbox`. Clear the Xsixel checkbox to open a shell or use **Command (optional)**.

The GitHub release also contains standalone `xsixel-linux-x86_64.tar.gz` and
`xsixel-linux-aarch64.tar.gz` archives for manual installation. Each archive
contains the same static Xsixel binary embedded in Windows Setup.

Select **Start an Xsixel X11 session** in the connection form or run:

```sh
sixel-desktop user@host --identity "$HOME/.ssh/id_ed25519" \
  --known-hosts "$HOME/.ssh/known_hosts" --xsixel --xsixel-log xsixel.log
```

The client verifies the host, authenticates, decompresses Xsixel locally and
uploads it via SCP. It creates `~/.local/lib/sixel-desktop/` as needed, stages the
upload there and atomically installs it as `~/.local/lib/sixel-desktop/Xsixel`
with mode `0700`.
The SSH host needs a home directory that allows executable files, legacy
SCP support, at least two SSH session channels, `xauth`, the chosen window manager,
`xkbcomp`, XKB data and X11 fonts including `fixed`. A dynamically linked Xsixel also
needs its shared libraries on the host. Desktop sessions run with your SSH account’s permissions. Xsixel listens on a local X11 socket with TCP disabled.

Xsixel chooses a free local display, uses a private Xauthority cookie and
renders directly into the SSH PTY. Once the display is ready, the launcher
starts the selected window manager. Open a terminal or other applications from
the window manager as needed. Closing the last application leaves the desktop
connected. To end the session, exit the window manager or close
the sixel-desktop window. The installed binary persists between
sessions. The authority file and upload staging are removed on exit or
disconnect. Xsixel starts at the initial terminal grid size. While you resize
the client window, the last desktop frame scales to fit. After 250 ms without
a size change, the client updates the PTY and Xsixel resizes the live display
through RandR. The same X11 session stays open. The client switches the canvas
and pointer coordinates together after it receives a complete frame at the new
size. With a matching server, the client transmits its preferred X11 DPI at
startup (96 times the SDL display scale) and requests a desktop up to
4096 × 4096 drawable pixels. The desktop uses whole terminal cells. Once it
fits, each X11 pixel occupies one drawable pixel, with unused edge pixels
forming a narrow border. Larger windows scale to fit. Connections using
ordinary SIXEL retain the 2048 × 1024 pixel canvas limit.
With a server that lacks live resize, the client scales the initial canvas.

Xsixel defaults to `-sixel-auto`. It probes for SIXEL+ version 1 and selects
the features the client advertises. Ordinary terminals that advertise SIXEL
in their primary device attributes receive standard SIXEL frames and can use
cell-aligned partial redraws. The managed launcher uses automatic negotiation
on current servers and keeps the legacy switches for older servers.

Capable managed peers negotiate lossless vertical scroll copies by default.
Xsixel can reuse exact pixels from the latest acknowledged frame and send the
exposed rows as ordinary RGB rectangles. If the receiver loses its reference,
Xsixel sends a full RGB refresh. Set `SIXEL_SCROLL_COPY=0` in the client's
environment to disable copies in live sessions. Older peers keep their existing
RGB or SIXEL path. Playback continues to support ordinary recordings and can
reconstruct scroll copies from a recording with a complete reference frame.

Xsixel caps desktop updates at 30 per second and combines changed rectangles
between updates. In managed sessions, sixel-desktop acknowledges each update
after decoding it. If two updates are still in flight, Xsixel waits for
feedback and slows toward 15 updates per second. It can go lower when delivery
is slower and gradually speeds up when acknowledgements keep up again.

When SIXEL+ selects a local cursor, the client moves the pointer locally and
forwards motion, clicks and scrolling
to X11. Xsixel sends cursor shapes and hotspots separately when they change.
Hover effects and dragging redraw the affected desktop content as usual. The
client restores its usual pointer outside the desktop area. Xsixel draws the
pointer into the image when the peer leaves the feature disabled.

When SIXEL+ selects RGB24, updates carry zlib-compressed, lossless RGB888
rectangles. The first update at each size covers the entire canvas. Later
updates use the exact pixel bounds of the changed region and can include a
scroll copy.

### Manual Xsixel protocol selection

- `-sixel` (also `-no-sixel-plus`) forces plain SIXEL. `-sixel-plus` requires a
  version 1 announcement and exits with an error if the terminal sends none.
  `-sixel-auto` restores automatic selection.
- Use `-no-rgb24`, `-no-scroll-copy`, `-no-frame-acks`, `-no-localcursor` or
  `-no-autoresize` to disable features individually. The corresponding switches
  without `no-` re-enable features the peer offers. Scroll copies require RGB24
  and frame acknowledgments. `-sixel` takes precedence over feature switches.
- In automatic mode, `-rgb24` also permits the legacy RGB24 handshake so an
  older client and launcher can still use their supported extensions.

The managed `sixel-desktop --xsixel` session advertises SIXEL+ automatically.
For a server you installed yourself, pass `--sixel-plus` to the client and run
Xsixel as the foreground remote command. This example starts a display with a
preconfigured Xauthority file and keeps RGB updates while disabling scroll copies.

```sh
sixel-desktop user@host --identity key --known-hosts known_hosts --sixel-plus \
  --command 'exec Xsixel :90 -nolisten tcp -auth "$HOME/.Xauthority" -sixel-plus -no-scroll-copy'
```

See the [SIXEL+ wire protocol](vt-host.md#sixel).

Xsixel and the window manager send stderr through a separate SSH channel. CLI
sessions write it to local stderr by default, or append it to the path
passed via `--xsixel-log`. The connection form appends to `xsixel.log` in
the application's data directory. On Linux this is normally
`${XDG_DATA_HOME:-$HOME/.local/share}/dyne/sixel-desktop/`.

With the remote dependencies installed locally, configure both
`SIXEL_SSH_TESTS=ON` and `SIXEL_DESKTOP_TESTS=ON` to enable the loopback Xsixel
integration test. Run it with `ctest --test-dir build -R '^ssh-xsixel$' --output-on-failure`.
Set `SIXEL_TEST_SSHD_SUDO=1` when using a packaged OpenSSH daemon that needs
privileges to allocate a PTY. The daemon uses only the test's loopback port,
temporary keys and private home directory.
The test needs `xterm` and `xmessage` from the host's X11 utilities. It opens
xterm from Window Maker, runs xmessage and verifies that the confirmation appears
in the local SDL window after a resize. It closes xterm, resizes the desktop
again and logs out through Window Maker. It also checks that a burst of size
changes produces a single resize, keeps the same xterm, and preserves pointer alignment,
native cursor shape and hotspot changes, and that moving across a static
desktop generates no SIXEL output. Linux CI runs this check on x86_64 and saves
`xsixel-confirmation.png` in the `xsixel-ssh-evidence` artifact.

### Building Xsixel

Configure the client with one or more Linux Xsixel executables. Install the
`zstd` command and a Zstd development package with the static CMake target.
You can also build the payload from source using the Xsixel target below.
On Windows, enable the optional vcpkg manifest feature with
`-DVCPKG_MANIFEST_FEATURES=xsixel` to install both Zstd and its build-time tool.

```sh
cmake -S . -B build \
  '-DSIXEL_XSIXEL_BINARIES=/path/to/x86_64/Xsixel;/path/to/aarch64/Xsixel'
cmake --build build --config Release
```

The build reads the ELF headers and embeds one Zstd-compressed executable per
architecture with [incbin](https://github.com/graphitemaster/incbin). Supported
payload architectures are x86_64, AArch64, ARM hard-float and RISC-V 64-bit.
The authenticated SSH host reports its architecture before the client selects
a payload. `SIXEL_XSIXEL_BINARY` is also available for a single executable.

On a Linux build host, install CMake, Ninja, Meson, Make, pkg-config, Python 3,
curl, tar and binutils. Use the same dyne/musl SDK as the static client build.
Pass the SDK's C compiler path, or pass the `CC` output from `dyne/musl-action`.

```sh
cmake -S . -B build-xsixel -G Ninja -DCMAKE_C_COMPILER=cc \
  -DSIXEL_DESKTOP=OFF -DBUILD_TESTING=OFF \
  -DSIXEL_XSIXEL_CC=/path/to/dyne/gcc-musl/bin/x86_64-linux-musl-gcc
cmake --build build-xsixel --target xsixel
```

The binary is `build-xsixel/xsixel/Xsixel`. Use a separate build directory
and dyne/musl compiler for each architecture you want to embed. The server
is statically linked. Hosts still need an XKB compiler, keyboard data, and
terminal and font data for the installed applications.

The build takes its XLibre headers and server core from the checksum-pinned
stable release in [xsixel-sources.txt](https://github.com/dyne/sixel-desktop/blob/main/tools/xsixel-sources.txt). When updating
the pin, test the vendored backend against the new release's internal APIs.
Set `SIXEL_STATIC_SOURCES` to share a download cache across builds.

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
the SSH handshake, alongside the SDL replay matrix. The connection-form test
checks required fields, host-key refusal, command execution and exit status,
and returning to the form. Evidence is
native Linux X11 in a virtual desktop; physical-monitor and live si/Window
Maker acceptance are separate workflow checks.
