# Headless decoder

`sixel-core` is a C11 library with per-session state. It takes SIXEL DCS bodies
through `begin`, any number of `feed` calls, then `finish` or `cancel`. The host
owns VT dispatch and passes the three numeric DCS selector parameters. The
decoder stores operator/numeric state rather than collecting a DCS string.

The host supplies geometry and zero-based cursor callbacks. Decoder-driven
scrolling moves its indexed layers and invokes the host's text-scroll callback.
`st_sixel_scroll` lets an external text scroll move graphics without a second
callback. Damage callbacks and `take_damage` return clipped pixel rectangles;
palette redefinition may conservatively damage an entire affected image.

`render_rgb` paints indexed layers in creation order over the caller's existing
RGB888 framebuffer. Holes preserve the caller's base pixels. Recycled image
pixels are retained internally as RGB plus creation serials, preserving layer
order even when the recycled slot was not the oldest layer. A host can rebuild
its text base without losing those pixels. Frozen retired pixels no longer own
palette registers; live indexed images retain shared/private recolouring.
Scroll refresh drops retired pixels, matching the pinned xterm reference's
16-slot redraw behavior. Text erase removes both live and retired pixels.
Viewport resize preserves top-left pixels; changing cell metrics drops retired
pixels and updates live cell anchors. No font, window, X11, Xt or SDL type
appears in the public API. Borrowed image views expose indices and percentage
palettes for inspection and remain valid only until the next context mutation.

## Source attribution

Adapted from xterm snapshot 412 at commit
`5c75ead9a75d4b2e666ca06fa94503b5766ed93f` in
https://github.com/xterm-x11/xterm-snapshots. The reference checkout remains
unchanged. The source files retain the original copyright/permission notices,
including the restriction on using the copyright holders' names in advertising.
The repository's GNU GPL version 3 or later covers the new project code and
fixtures; the retained notices govern the adapted xterm portions.

| Local file | Reference functions/operations | Changes |
|---|---|---|
| `src/sixel/sixel.c` | `graphics_sixel.c`: `parse_sixel_init`, `parse_sixel_char`, `init_sixel_background`, `set_sixel`, `finished_parsing`, `parse_sixel_finished` | Parser globals become context fields; host callbacks replace widget/screen operations; explicit begin/feed/finish/cancel status API; bounded integer parsing and allocation errors |
| `src/sixel/sixel.c` | `graphics.c`: `init_graphic`, `get_new_graphic`, `update_color_register`, `refresh_graphic`, `scroll_displayed_graphics` | Indexed surfaces and per-image/shared palettes live in the context; CPU RGB composition replaces Xlib painting; pixel damage replaces refresh calls; retain the 16-slot recycling policy |
| `src/sixel/palette.c` | `graphics.c`: VT340/default branch of `init_color_registers`, `hls2rgb` | Remove screen dependency; keep RGB percentages and HLS hue rotation/rounding; zero unused registers |

The selected profiles explicitly use 1024 or 256 registers and the pinned
default palette. Register selection wraps after the reference's 16-bit cast.
Private palettes start afresh per DCS; shared palettes belong to the session.
Redefinitions recolour stored indices, including earlier shared images.
Percentage channels use the same 16-bit-to-8-bit conversion observed in Xvfb.

The pin's `update_sixel_aspect` explicitly forces pixel width and height to 1.
This port preserves that behaviour, including raster/aspect fixtures, rather
than claiming historical VT340 aspect scaling. A default opaque image fills
its declared rectangle with register zero when its first sixel arrives; an
undeclared image retains holes between written pixels, matching the reference.
Cursor rounding, scrolling on new bands, and optional rightward cursor motion
follow `finished_parsing`. Screen-origin mode leaves the text cursor untouched.

Cancellation retains already decoded indexed pixels and does not move the
cursor. A later image can expose those pixels, as the captured cancel/recover
case demonstrates. Every begin/finish/cancel resets partial color, raster and
repeat parsing state, preventing state leaking from an interrupted DCS.

## Limits and error contract

Default raster allocation is 1000×1000 indices per image, as in the reference
setup. The library retains at most 16 image slots. Configurable dimensions are
bounded to 4096×4096; an explicit indexed-storage budget defaults to 64 MiB.
Allocation multiplication is checked before allocation, and storage is lazy.
The viewport-sized retired backing uses eight bytes per pixel and counts
against the same explicit storage budget. It is allocated only on recycling,
grows within that budget, and never exceeds the geometry limits. A context
rejects a new image at UINT32_MAX creation serials until cleared, rather than
wrapping layer order. The desktop explicitly selects a 128 MiB budget and
2048×1024 maximum rasters; the headless default dimensions/budget are unchanged.
Recycling chooses the furthest-scrolled graphic, preferring the first physical
slot on ties. There is no scrollback renderer: fully offscreen origins saturate
at an offscreen sentinel, preventing long sessions from overflowing coordinates.

Oversized declared rasters return `ST_SIXEL_LIMIT`; allocation failure returns
`ST_SIXEL_NOMEM`; malformed color/raster operands return `ST_SIXEL_INVALID`.
The host discards the remaining DCS through ST/CAN and calls `cancel` after a
feed error. `finish` also returns a pending error and resets parsing. Invalid
cursor callbacks or nested begin calls are rejected without allocating another
image. These explicit errors replace the widget's implicit early finishes.
Decimal accumulation saturates at `INT_MAX`; repeats and undeclared offscreen
pixel coordinates are bounded. A sixel clipped at the allocation's bottom still
reports damage for every row it wrote.

## Verification boundary

The C unit test checks indices, private/shared palette isolation, dirty bounds,
cursor callbacks, interleaved parsing, interrupted operators, raster/budget
limits, clipped bands, huge numbers and repeated slot reuse. The golden matrix
has 126 checks across whole, bytewise and irregular reads: 34 synthetic
profile/case combinations, four producer graphic checkpoints and four complete
producer cursor results, each in three read modes.

`tests/replay_sixel.c` is a fixture-only envelope for positioning those decoder
calls. It tracks the captured ASCII cursor/control subset and does not paint
text or generate DA/mouse/geometry replies. The [VT host](vt-host.md) supplies the production text grid, terminal replies
and input encoding. The SDL frontend draws the result.
Diagnostic screenshots containing text are not used for graphic comparisons.

The Linux Release and ASan/UBSan configurations run the same CTest suite. The
sanitizer option instruments both library sources and the unit/replay test
executables at compilation and final linking. The unchanged fixture-comparison
utility is outside that instrumentation. Sanitizers cover the executed matrix
and unit paths; they do not establish correctness of unexecuted VT behaviour.
