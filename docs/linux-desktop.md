# Build sixel-desktop on Linux

Build with a C11 compiler, CMake >= 3.20, SDL3 >= 3.2 and SDL3_ttf >= 3.2, zlib and libssh2 development files. The test suite also uses Python 3.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER_LAUNCHER=ccache
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
./build/sixel-desktop --replay tests/fixtures/producers/still-caption/host.bin
```

Omit the launcher flag if ccache is unavailable. `--size 1280x720` requests a
window size; SDL's measured drawable determines the framebuffer. `--font FILE`
chooses a font and `--replies FILE` records generated replies/input separately
from the replay stream. Replay reads the local file and needs no SSH connection. Close the desktop window to exit. Files are streamed in bounded
chunks and the last frame remains interactive after EOF.

## Build with Xsixel

For a managed desktop, download the standalone Xsixel archive for the
**remote Linux machine’s architecture** from the [release you’re building](https://github.com/dyne/sixel-desktop/releases).
Extract the archive locally. Install the `zstd` command and the Zstd
development package, then point CMake at the extracted executable.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DSIXEL_XSIXEL_BINARY=/absolute/path/to/Xsixel
cmake --build build
./build/sixel-desktop
```

Select **Start an Xsixel X11 session** in the connection form.
The app uploads Xsixel when you connect. To include several host architectures
in one build, use [the multi-architecture build instructions](ssh.md#building-xsixel).

## Fonts and installation

The default bundled font is unmodified DejaVu Sans Mono from fonts-dejavu-core
2.37-8. Its Bitstream Vera permission notice and the Debian package's copyright
metadata are in `assets/fonts/LICENSE.dejavu`; DejaVu changes are public domain.
The client opens it at 10.5 points multiplied by SDL's window display scale.
Measured cells in the tested Linux configuration are 7×13 pixels at scale 1.0
and 10×19 at scale 1.5. UTF-8 text remains Unicode in the grid; characters
missing from this font display its missing-glyph box. Complete font fallback
and complex emoji shaping are outside the supported subset.

`cmake --install build --prefix /desired/prefix` installs the executable and
font/notice under `share/sixel-desktop/fonts`. The executable first looks there
relative to its own `bin/` directory, then uses the source font for build-tree
runs. `--font` remains available. Runtime dependencies must also be present:
SDL3, SDL3_ttf, FreeType, HarfBuzz and their platform/system dependencies. This
Linux X11 run used Debian libsdl3-0 3.2.10+ds-1 and libsdl3-ttf0 3.2.2+ds-1;
the normal X11 client libraries were already present. The project does not
link the headless targets to any of these libraries.

For a task-local SDK without a global install, download the matching
`libsdl3-dev`, `libsdl3-0`, `libsdl3-ttf-dev` and `libsdl3-ttf0` Debian packages
and extract them with `dpkg-deb -x PACKAGE /absolute/sdk`. Configure with
`-DCMAKE_PREFIX_PATH=/absolute/sdk/usr`. Supply extracted runtime library paths
with `LD_LIBRARY_PATH=/absolute/sdk/usr/lib/x86_64-linux-gnu` if needed. This
does not install packages globally. Preserve package versions and hashes with
test evidence. For a headless build use `-DSIXEL_DESKTOP=OFF`; it requires only
the C toolchain, CMake and Python 3 for tests.

## Framebuffer and event handling

The main thread owns SDL window, renderer, persistent streaming texture, font
and CPU RGB framebuffer. Damaged VT pixel bounds are combined between presents.
Each upload locks the changed rectangle and copies every row using SDL's
returned pitch; texture lock memory is write-only. Rendering is 1:1 with nearest
sampling and no logical-resolution scaling. Expose redraws the retained
texture; device/target reset recreates it and uploads the entire framebuffer.
The core's bounded retired-pixel backing prevents the seventeenth and later
patches from erasing their surroundings when the text base is regenerated.
Indexed slots still obey the pinned reference's recycling policy.

The window requests `SDL_WINDOW_HIGH_PIXEL_DENSITY`. Pixel-size, display and
display-scale events remeasure `SDL_GetWindowSizeInPixels` and
`SDL_GetWindowDisplayScale`, the font and the cell grid. Resizing preserves the
top-left grid without text reflow, clamps cursors and resets margins. Grid
origin accounts for partial cells at the window edges. Mouse events pass once
through `SDL_ConvertEventToRenderCoordinates`, then subtract that origin before
the VT host encodes cells or pixels. Committed text comes from SDL text-input
events; printable key-down events do not send another copy. Control keys use
key-down events. Fractional wheel deltas accumulate to whole terminal wheel
reports. See the [SDL high-DPI documentation](https://wiki.libsdl.org/SDL3/README-highdpi),
[coordinate conversion](https://wiki.libsdl.org/SDL3/SDL_ConvertEventToRenderCoordinates)
and [texture locking contract](https://wiki.libsdl.org/SDL3/SDL_LockTexture).
CSI 14t reports the usable text-grid area in pixels (rows×cell height and
columns×cell width); unused edge pixels form the grid's border. The evidence
records both that grid and the complete SDL drawable size. Thus SIXEL clipping,
reported terminal dimensions and mouse coordinates share the same origin.
If a native drawable temporarily becomes smaller than one measured cell, has
zero size, or is minimized, presentation pauses while the last valid terminal
geometry, font metrics, framebuffer and texture remain intact. VT bytes and
keyboard/text input continue to be processed; pointer reporting pauses because
there is no usable rendering coordinate space. Pending damage is retained.
Restoring a usable drawable remeasures geometry and repaints the entire image.
Failures from SDL's geometry, rendering or font APIs still report errors.

## Native verification

The optional matrix requires Xvfb and Python Xlib:

```sh
cmake -S . -B build -DSIXEL_DESKTOP_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Alternatively run the native matrix explicitly:

```sh
python3 tests/check_sdl.py build/sixel-sdl-scenario tests/fixtures \
  /absolute/evidence assets/fonts/DejaVuSansMono.ttf --client build/sixel-desktop
```

When Python Xlib is extracted locally, set `PYTHONPATH` to its dist-packages
directory. Each run retains its own evidence directory; `latest-run.json`
identifies its complete report. The controller starts an owned Xvfb desktop,
captures native client pixels with XGetImage, releases every scenario process
and reaps all children. Renderer readback and CPU PPMs are also retained.

The matrix uses the documented
[`SDL_VIDEO_X11_SCALING_FACTOR`](https://wiki.libsdl.org/SDL3/SDL_HINT_VIDEO_X11_SCALING_FACTOR)
before SDL initialization, and verifies SDL actually reports 1.0 and 1.5.
Both 800×600 and 1280×720 drawable sizes are captured at each reported scale.
This is native Linux X11 interaction in a controlled virtual desktop, not a
physical monitor or Wayland test. Real multi-monitor moves and live display-scale
transitions were not available; the remeasurement event path is exercised at
each actual scale, and native window resizing is observed through SDL events.

Checks compare native pixels with CPU pixels and renderer readback; reference
graphic crops with cursor-relative placement rebased to the measured font cell;
and 100 small patches against an independently constructed patterned canvas.
Two additional repeated pinned-xterm fixtures verify slot recycling and its
erase/scroll boundary. Normal and deliberately delayed presentation must
produce identical final pixels, cursor and replies after consuming all bytes.
The production event handler receives committed UTF-8, printable/control keys,
one-pixel diagonal motion, drag, release and fractional wheel events through
SDL's queue and conversion path. A separate native XTEST key verifies one
committed ASCII byte from the actual CLI; WM_DELETE_WINDOW verifies clean exit.
Every size/scale scenario also receives a forced native X11 8×8 resize, bypassing
window-manager hints, then a restore to its original size. Tests verify cursor
and image preservation, query replies and text/control input while suspended,
and visibility of VT text received during the pause. Zero-size and minimized
SDL events exercise the same suspension/resume path. The production CLI is
separately forced to 8×8 at scale 1.5, accepts a native XTEST key while tiny and
restores identical pixels before cleanly closing.

The following measurements distinguish payload from texture traffic. A full
frame uses one presentation; 100 separate 8×6 interior patches use 100
presentations and 4,800 uploaded pixels. Their last upload is exactly 8×6,
even after indexed-slot recycling. Two cursor blink transitions upload two
cells and carry no new SIXEL payload.

| Drawable | Scale | Full-frame upload (pixels) | SIXEL body (bytes) | Two cursor blinks (pixels) |
|---|---:|---:|---:|---:|
| 800×600 | 1.0 | 477,204 | 1,536 | 182 |
| 800×600 | 1.5 | 471,200 | 1,521 | 380 |
| 1280×720 | 1.0 | 910,910 | 1,837 | 182 |
| 1280×720 | 1.5 | 899,840 | 1,807 | 380 |

Expose adds a presentation without a texture upload. Texture recreation uploads
the complete drawable. Delayed presentation combines the pending patch damage
into one bounding rectangle; its final pixels, cursor and replies agree with
normal presentation. Payload counts exclude DCS selectors/terminators and
ordinary VT controls. No SSH, authentication or Windows coverage is claimed.
