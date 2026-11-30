# Static Linux releases

Download the Linux x86-64 archive from the
[GitHub releases](https://github.com/dyne/sixel-client/releases).

```sh
sha256sum --ignore-missing --check SHA256SUMS.txt
tar -xzf sixel-client-linux-x86_64.tar.gz
./sixel-client/bin/sixel-client --version
./sixel-client/bin/sixel-client --replay /absolute/path/to/host.bin
./sixel-client/bin/sixel-client user@host \
  --identity /absolute/path/to/id_ed25519 \
  --known-hosts /absolute/path/to/known_hosts --compress
```

Keep `bin/` and `share/` together so the client can find its font and X11 locale data.
The ELF is fully static and opens its window on X11 or XWayland. A display
server is still required for interactive use. For SSH enrollment and the
remote examples, see the [project documentation](https://github.com/dyne/sixel-client#readme).

## Build and version the release

GitHub Actions installs a checksum-pinned Dyne musl SDK via
[`dyne/musl-action`](https://github.com/dyne/musl-action). The SDK's SDL3 profile
is headless. The build adds static X.Org dependencies to the isolated SDK
and rebuilds the same SDL3 version with its X11 backend enabled. It retains
the SDK's SDL3_ttf and font stack. It also rebuilds the SDK's libssh2 version
with zlib enabled to support SSH compression.

CI reuses checksum-verified source archives and restores ccache for the pinned
SDK. The build script uses ccache when available for X.Org, SDL3, libssh2, and
the client. Set SIXEL_USE_CCACHE=0 to disable it, or set SIXEL_STATIC_SOURCES
to reuse the verified source downloads across local builds.

Run the same recipe with a fresh, writable extraction of the pinned SDK:

```sh
CC=/path/to/sdk/gcc-musl/bin/x86_64-linux-musl-gcc \
CXX=/path/to/sdk/gcc-musl/bin/x86_64-linux-musl-g++ \
  bash tools/build-static-linux.sh /path/to/build-work 0.1.0 /path/to/artifacts
```

The build verifies architecture and rejects any ELF interpreter or shared
library dependency. On x86-64 it runs the core CTest suite. Set
`SIXEL_TEST_X11=1` to run the native Xvfb tests with Python Xlib available.
A static archive includes the executable, font, X11 locale data and license notices.

A successful first build on `main` publishes `v0.1.0`. Later releases use
[ietf-tools/semver-action](https://github.com/ietf-tools/semver-action) to
calculate the next version from Conventional Commits. Publication waits for
the Linux x86-64 and Windows x64 builds.
