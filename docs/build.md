# Build sixel-desktop from source

On Linux, follow [Build sixel-desktop on Linux](linux-desktop.md). A basic
desktop build opens SSH shells and replays local recordings. To launch a
remote window manager, embed a Linux Xsixel executable for the remote
machine’s CPU. You can use the standalone Xsixel archives from the matching
[release](https://github.com/dyne/sixel-desktop/releases).

## macOS

Install the build dependencies with Homebrew. For a build that connects to
AArch64 Linux hosts, extract the AArch64 Xsixel archive on your Mac and
replace the example path with the path to its executable.

```sh
brew install cmake ninja sdl3 sdl3_ttf libssh2 zstd
cmake -S . -B build-macos -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix)" \
  -DSIXEL_XSIXEL_BINARY=/absolute/path/to/Xsixel
cmake --build build-macos
ctest --test-dir build-macos --output-on-failure
open build-macos/sixel-desktop.app
```

To support more than one Linux architecture, pass
`'-DSIXEL_XSIXEL_BINARIES=/path/to/x86_64/Xsixel;/path/to/aarch64/Xsixel'`
instead. The executable inside the app also accepts command-line options.

```sh
/Applications/sixel-desktop.app/Contents/MacOS/sixel-desktop --replay capture.bin
```

## Windows x64

The release uses MSVC and static vcpkg libraries. Use the configure command
in the Windows job of the [release workflow](https://github.com/dyne/sixel-desktop/blob/main/.github/workflows/release.yml).
The `xsixel` vcpkg feature supplies the Zstd library and compression tool.
With Inno Setup 6 installed, build the installer from PowerShell.

```powershell
cmake --build build --config Release --target win-installer
```

Setup appears in `build/installer`. After a default installation, you can
also run the app from PowerShell.

```powershell
$app = "$env:LOCALAPPDATA\Programs\sixel-desktop\bin\sixel-desktop.exe"
& $app alice@workstation --identity "$env:USERPROFILE\.ssh\id_ed25519" --known-hosts "$env:USERPROFILE\.ssh\known_hosts" --xsixel
```

## Headless libraries

To work on the decoder and terminal without SDL, configure with
`-DSIXEL_DESKTOP=OFF`. On Linux you can run the headless tests with the
address and undefined behaviour sanitizers.

```sh
cmake -S . -B build-sanitize -DCMAKE_BUILD_TYPE=Debug \
  -DSIXEL_SANITIZERS=ON -DSIXEL_DESKTOP=OFF
cmake --build build-sanitize
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-sanitize --output-on-failure
```
