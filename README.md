# sixel-client

A SIXEL terminal client for Linux, macOS and Windows. The streaming decoder and
indexed image/palette core match the captured xterm profiles. A streaming
headless VT host provides text cells, SIXEL dispatch, capability replies and
terminal input encoding. The SDL3 desktop client replays local VT files with
text, graphics and input. Launch it without arguments to open the SSH
connection form. It can start an interactive shell or run a command using a
private key and an enrolled host key. Builds with an embedded Xsixel can also
open a remote X11 session. Xsixel uses standard SIXEL with ordinary terminals
and negotiates SIXEL+ with peers that advertise extended desktop features,
including lossless 24-bit RGB and HiDPI rendering. See [SSH setup](docs/ssh.md).
The [Linux desktop workflow](docs/linux-workflow.md) and
[Linux bundle recipe](docs/linux-delivery.md) cover si and Xsixel/Window Maker.

The `sixel-core` static library uses only the C runtime, with no X11, Xt, SDL or
network dependency. Its per-session API exposes explicit cursor, scroll and
damage callbacks and composes indexed graphic layers into caller-owned RGB
pixels. See [decoder API and provenance](docs/decoder-provenance.md).
The `sixel-vt` library uses zlib for managed RGB updates. It exposes a text grid and
RGB composition with a caller-supplied glyph painter; see the
[supported VT subset and replay contract](docs/vt-host.md).

## macOS

The macOS release archives are `sixel-client-macos-arm64.zip` for Apple Silicon
and `sixel-client-macos-x86_64.zip` for Intel (macOS 15 or later). Unzip the
matching archive, move `sixel-client.app` to Applications, and open it to
connect. The app uses the Mac's drawable pixels for Retina rendering. Both
packages include Xsixel for x86-64 and AArch64 Linux SSH hosts. The bundles
use an ad-hoc signature and have no Apple notarization.

To build locally with Homebrew dependencies:

```sh
brew install cmake ninja sdl3 sdl3_ttf libssh2
cmake -S . -B build-macos -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build build-macos
ctest --test-dir build-macos --output-on-failure
open build-macos/sixel-client.app
```

The basic source build supports replay and SSH. To include the managed
desktop, install `zstd` and pass `-DSIXEL_XSIXEL_BINARIES="/absolute/x86_64/Xsixel;/absolute/aarch64/Xsixel"`
when configuring. Use the Linux server binaries from the matching release.
The executable inside the app also accepts the CLI options, for example
`/Applications/sixel-client.app/Contents/MacOS/sixel-client --replay capture.bin`.

## Windows x64

Download the [Windows x64 installer](https://github.com/dyne/sixel-client/releases/latest/download/sixel-client-windows-x86_64-setup.exe).
Run Setup, then open **sixel-client** from the Start Menu to connect to a host.
Setup installs for the current user without requiring administrator access.
Connect starts an Xsixel desktop on supported Linux hosts. Window Maker is the
default, and the connection form accepts another installed window manager.
See [SSH setup and remote dependencies](docs/ssh.md#embedded-xsixel).

The command-line executable is under `bin` in the install directory.
From PowerShell, using the default installation directory:

```powershell
$client = "$env:LOCALAPPDATA\Programs\sixel-client\bin\sixel-client.exe"
& $client --replay C:\captures\session.bin
& $client user@host --identity "$env:USERPROFILE\.ssh\id_ed25519" --known-hosts "$env:USERPROFILE\.ssh\known_hosts"
```

The release uses native MSVC and static vcpkg libraries. With Inno Setup 6
installed, run `cmake --build build --config Release --target win-installer`
from a configured Windows build to generate Setup in `build/installer`.
See the [release workflow](.github/workflows/release.yml) for the configure
and test commands.

## Linux development

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
./build/sixel-client
./build/sixel-client --replay tests/fixtures/producers/still-caption/host.bin
```

Use `-DCMAKE_C_COMPILER_LAUNCHER=ccache`
when available. Python 3 is required for the fixture contract test.
The desktop build requires SDL3 >= 3.2, SDL3_ttf >= 3.2 and libssh2 development packages;
see the [Linux desktop recipe and evidence](docs/linux-desktop.md).
Use `-DSIXEL_DESKTOP=OFF` for a headless build with no SDL, X11 or font dependency.

CTest checks indices, palette ownership, dirty bounds, cursor movement,
interleaved sessions, cancellation and allocation limits. It replays all
synthetic profile cases and the recorded producer graphic checkpoints with
whole, bytewise and irregular reads, comparing pixels and cursor reports with
xterm. The fixture contract also rejects a deliberately shifted patch.

For ASan/UBSan on the headless core and its test executables:

```sh
cmake -S . -B build-sanitize -DCMAKE_BUILD_TYPE=Debug -DSIXEL_SANITIZERS=ON -DSIXEL_DESKTOP=OFF
cmake --build build-sanitize
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-sanitize --output-on-failure
```

See [reference capture](docs/reference-capture.md) for profiles, producer
transcripts, provenance, replay rules and actual platform coverage.
