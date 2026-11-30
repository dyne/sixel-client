# sixel-term

A Linux SIXEL terminal client under development. The streaming decoder and
indexed image/palette core match the captured xterm profiles. The terminal host,
desktop frontend and SSH transport are not implemented yet.

The `sixel-core` static library uses only the C runtime, with no X11, Xt, SDL or
network dependency. Its per-session API exposes explicit cursor, scroll and
damage callbacks and composes indexed graphic layers into caller-owned RGB
pixels. See [decoder API and provenance](docs/decoder-provenance.md).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Build and verification target Linux. Use `-DCMAKE_C_COMPILER_LAUNCHER=ccache`
when available. Python 3 is required for the fixture contract test.

CTest checks indices, palette ownership, dirty bounds, cursor movement,
interleaved sessions, cancellation and allocation limits. It replays all
synthetic profile cases and the recorded producer graphic checkpoints with
whole, bytewise and irregular reads, comparing pixels and cursor reports with
xterm. The fixture contract also rejects a deliberately shifted patch.

For ASan/UBSan on the headless core and its test executables:

```sh
cmake -S . -B build-sanitize -DCMAKE_BUILD_TYPE=Debug -DSIXEL_SANITIZERS=ON
cmake --build build-sanitize
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-sanitize --output-on-failure
```

See [reference capture](docs/reference-capture.md) for profiles, producer
transcripts, provenance, replay rules and actual platform coverage.
