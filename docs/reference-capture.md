# Reference capture

## Provenance and scope

Reference programs were built from clean local clones of these commits:

| Program | Repository | Commit |
|---|---|---|
| xterm snapshot 412 | https://github.com/xterm-x11/xterm-snapshots | `5c75ead9a75d4b2e666ca06fa94503b5766ed93f` |
| si | https://github.com/dyne/sixel-viz | `e73d09e86fcdf0343b1138b14724ffcc6160f61a` |
| Xsixel | https://github.com/jaromil/xlibre | `97e11279909dd6459ab222bf0bf49c3c2437b75d` |

The headless core adapts source from the xterm pin with its per-file notices
preserved; see [decoder provenance](decoder-provenance.md). The capture scripts,
synthetic control streams and generated media are new project fixtures under
the project MIT license. The si transcripts retain the producer's
printed notice: “Sixel-Viz v0.4.0 by Jaromil - Copyright (C) 2026 Dyne.org
foundation”. These recordings contain no authentication or remote-session data.

## Observed profiles

Both profiles run in Xvfb with a 24-bit TrueColor visual, fixed `6x13` bitmap
font, 50 columns, 20 rows, no scrollbar and zero internal/window border. The
drawable measures 300×260 pixels; the actual CSI 16t reply reports a 6×13 cell.
The graphic crops exclude window chrome, text and the hidden text cursor.

| Profile | Model/register arguments | Actual XTSMGRAPHICS register reply |
|---|---|---|
| `vt340-bare` | `-xrm '*decTerminalID: vt340'` | `CSI ?1;0;1024S` |
| `vt340-256` | same, plus `-xrm '*numColorRegisters: 256'` | `CSI ?1;0;256S` |

The bare identity does **not** select a historical 16-register VT340 here.
In this pin, `charproc.c` gives `decGraphicsID` its own default `DFT_DECID`
(`420` in `ptyx.h`), while `graphics.c:get_color_register_count` chooses the
register default from `screen->graphics_termid`. This is independent of the
DA1 terminal identity. The fixture manifest records the actual query reply.
The historical VT340 had 16 registers; these fixtures make no hardware claim.

Observed palette behaviour in the explicit 256-register profile:

- Registers are private per image by default. Redefining register 1 in a later
  image leaves an earlier red image red. An undefined register 1 in a new image
  starts at the default `(51,51,204)`.
- `CSI ?1070l` selects shared registers. A later redefinition changes earlier
  graphics from red to green; a later image can reuse the earlier definition.
- Redefinition within one image also recolours the pixels already using that
  register. The `redefine-within-image` fixture preserves this behaviour.

There are 17 synthetic cases per profile. Each was captured in two fresh xterm
processes; cropped RGB bytes and all checkpoint replies matched exactly.
They cover the default palette, RGB/HLS definitions, register reuse and
redefinition, transparent/opaque overlays, aspect/raster attributes, repetition,
carriage return/bands, high registers, clipped edges, scrolling, cancellation
followed by recovery, and a positioned patch over a patterned background.

## Capturing again

First build xterm from the exact pin in a separate build directory:

```sh
../xterm/configure --enable-sixel-graphics --with-x --disable-setuid
make -j4
make check
```

`make check` is an upstream target at `Makefile.in:550`; it runs
`test_charclass`, `test_wcwidth` and `test_ptydata`. It is not a SIXEL golden
comparison suite. Keep its results separate from the capture checks.

On Linux the build needs Xt, Xaw, Xmu and X11 development files. Captures need
Xvfb, the fixed bitmap font and python-xlib. Dependencies can be extracted with
`apt-get download` and `dpkg-deb -x` into a task-local SDK. Supply its include
and library directories through `CPPFLAGS`/`LDFLAGS` during configure, and use
an authorized writable `CCACHE_DIR` for configure and make. Extract runtime
packages as well as development packages so library symlinks resolve. Set
`PYTHONPATH` to an extracted python-xlib package when it is not installed.

```sh
python3 tools/capture_reference.py \
  --xterm /absolute/xterm-build/xterm \
  --font-path /absolute/sdk/usr/share/fonts/X11/misc \
  --output /absolute/new-capture \
  --work /absolute/task-scratch
```

The script starts its own Xvfb, runs both profiles twice per case, queries the
actual palette count, pixel/cell geometry and final cursor, then compares both
captures before writing a hash manifest. It waits for stable pixels and reaps
all subprocesses. The manifest records each crop, host stream, query bytes,
reply stream, observed UTC time and profile command.

Build si from its pin with its documented FFmpeg/libsixel/libmagic development
SDKs. Build Xsixel from its pin using its README command:

```sh
meson setup xsixel-build xserver --buildtype=release \
  -Dxsixel=true -Dxorg=false -Dxvfb=false -Dxnest=false \
  -Dglamor=false -Dglx=false -Ddri1=false -Ddri2=false -Ddri3=false -Ddrm=false
ninja -C xsixel-build hw/xsixel/Xsixel
python3 tools/capture_producers.py \
  --xterm /absolute/xterm-build/xterm \
  --si /absolute/si-build/si \
  --xsixel /absolute/xsixel-build/hw/xsixel/Xsixel \
  --font-path /absolute/sdk/usr/share/fonts/X11/misc \
  --output /absolute/new-producer-capture \
  --work /absolute/task-scratch
```

The producer capture also needs FFmpeg's CLI and XTEST support in the outer
Xvfb. The media is generated locally: tiny two-colour PPMs and a deterministic
seeded-noise MPEG-4 video. File modification dates are fixed for captions.
Xsixel runs with `-extension RANDR`: python-xlib otherwise fails during
extension registration on this fixed-size server. This recorded workaround
does not test RandR or resize. Its stderr goes to a separate diagnostic log;
only its stdout enters the terminal protocol recording.

## Producer exchanges and replay rules

`tests/fixtures/producers/` contains four real PTY exchanges in the 256-register
profile. Each has initial geometry, TERM, producer command/pin, directional byte
offsets and checkpoints in `events.json`:

- `still-caption`: si displays `caption.ppm` with its filename/date caption.
- `gallery-click-exit`: real XTEST press/release at pixel `(30,65)` arrives as
  SGR cell `(6,6)`, selects `gallery/one.ppm`, then `q` exits.
- `video-cancel`: the recorder applies PTY backpressure during the first DCS,
  injects real `q`, releases the held writer and drains it. The producer emits
  CAN/ST before restoring the alternate screen. No writer remains held.
- `xsixel-patch`: a red full frame with a green corner strip is followed by a
  blue 8×16 rectangle at `(35,37)`. Every surrounding pixel in the 280×220 crop
  is checked unchanged. The server then exits cleanly.

Each producer was recorded twice; its selected graphic crops and final cursor
replies matched. Frame timing and output chunk boundaries are observational,
not replay requirements. The video cancellation point can vary while remaining
inside the incomplete DCS. Full text-and-graphics `.ppm` files are diagnostic
screenshots; their manifest entries explicitly exclude cross-font comparison.
Use `still-graphic`, `gallery-first-thumbnail`, `full-frame` and
`positioned-patch` for graphic-only comparisons.

Replay **only `host.bin`** (or synthetic `*.host.bin`). `reply.bin` contains
expected generated replies; `input.bin` contains user events; `terminal.bin`
preserves their observed original order. Reply spans map back to that combined
stream. Never concatenate these expectation streams into host output.
`checkpoint.reply.bin` is the separate capture-controller query result after
the producer exits. For synthetic streams, append the separately recorded
`checkpoint_queries_hex` at the checkpoint and compare generated replies.
Interleave expected input/query handling at the recorded host offsets rather
than injecting recorded responses into the renderer.

## Actual platform coverage

Build, verification and delivery target Linux. The Linux Release
configure/build and CTest fixture contract pass.

A virtual Linux X11 desktop is available through Xvfb. The pinned xterm
captures exercised real XTEST keyboard and pointer input there, including a
gallery click and exit. The current shell is a tty session with neither
`DISPLAY` nor `WAYLAND_DISPLAY` exported, so a physical or user-visible desktop
is not selected or verified. The SDL3 and final Linux desktop acceptance checks
remain required in later milestones; the reference capture does not establish
those results.
