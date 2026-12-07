# Streaming VT host

This is the terminal engine inside sixel-desktop. It turns bytes from SSH or
a recording into text and graphics, and sends keyboard and mouse input back
to the remote application.

`sixel-vt` is a C11 library with no window, font, X11, Xt, SDL or network
dependency. `src/vt/vt.h` defines its API. Each instance owns a normal and
alternate text grid and decoder. Feed host output only, in arbitrary chunks.
The synchronous output callback receives generated terminal replies and encoded
input, in order. The caller owns buffering and transport backpressure. Callbacks
must not mutate the terminal. Cell and state inspection is read-only until the
next mutation. Coordinates in this API are zero based; protocol coordinates are
one based. `st_vt_resize` preserves the top-left grid, clamps cursors, resets
scrolling margins and updates decoder clipping/cell anchors without reflow.

The UTF-8 grid stores Unicode scalar values, foreground/background RGB, basic
attributes, cell width, and up to three combining marks. Invalid UTF-8 becomes
U+FFFD. Wide CJK/Hangul and common emoji use two cells; ambiguous characters use
one. Combining ranges U+0300–036F, U+1AB0–1AFF, U+1DC0–1DFF and variation
selectors U+FE00–FE0F occupy no extra cell. Full grapheme shaping and emoji ZWJ
sequences are not implemented. Glyph rasterization belongs to the frontend;
headless tests compare the text grid independently from graphic pixels.

## Supported controls

- UTF-8, CR, LF/VT/FF, backspace, default eight-column tabs, delayed wrapping.
- CUP/HVP, CUU/CUD/CUF/CUB, CNL/CPL, CHA/HPA and VPA; DECSTBM and origin mode.
- ED, EL and ECH; basic SGR reset, bold, underline, reverse, default colors and
  16 ANSI colors. Extended SGR colors, editing/insert controls and scrollback
  are outside the current subset.
- DEC ESC 7/8 saves/restores position, pending wrap and rendition. DEC 1049
  enters a cleared alternate grid and restores the normal grid, cursor and
  graphics on exit. Cursor visibility, application cursor keys and autowrap.
- Streaming SIXEL DCS, 7-bit and C1 ST, CAN/SUB cancellation and recovery.
  DECSDM 80 set/reset/save/restore selects screen-origin or cursor-relative
  graphics. DEC 1070 selects private/shared palettes. Text and erase operations
  remove overlapping graphic pixels; LF scrolling moves graphics and text.
- DA1 replies `ESC[?63;4c`: VT300-family identity with SIXEL option 4. This
  intentionally differs from pinned xterm's longer option list: unimplemented
  capabilities are not advertised. Xsixel checks option 4 and successful 1016
  DECRQM, which this host supplies. DSR 5/6 and CSI 14t/16t report status,
  cursor, drawable pixels and cell pixels. Unknown DEC modes report state 0.
- Mouse tracking 1000 (buttons), 1002 (button motion), 1003 (all motion) is
  independent of encoding 1006 (SGR cells), 1016 (SGR pixels), or 1015 (urxvt
  cells). The most recently selected mode in each group wins, matching xterm.
  DECRQM reports current mode state. Reset returns that group to its default.
  Out-of-grid mouse events are dropped; identical motion reports are coalesced.
  Buttons, release, drag, wheel and Shift/Alt/Ctrl modifiers are encoded.
  Callers convert coordinates to drawable pixels relative to the grid once.
- Committed UTF-8 input is sent once through `st_vt_text_input`; arrows,
  Home/End, Enter, Backspace, Tab, Escape and Delete use `st_vt_key`.

Unknown CSI functions are consumed through their final byte. Unsupported DCS,
OSC, APC, PM and SOS payloads are discarded through ST; OSC also accepts BEL.
Termbox2's charset/keypad and title-stack entry/exit controls are consumed.
DEC 1015 is handled even though the gallery subsequently selects SGR 1006.
Unsupported control strings use constant parser storage. SIXEL allocation and numeric
limits remain those of the core. On a decoder error `feed` returns its error
and consumes the remaining string through cancellation/ST before recovery.

## SIXEL+

Xsixel sends `CSI = 1 s` before querying standard primary device attributes.
A SIXEL+ version 1 client replies `CSI = 1 ; mask ; dpi s` before its primary
device attributes reply. `dpi` is an integer from 48 through 768. The mask
adds the following values for supported features.

| Bit value | Feature |
|---|---|
| 1 | Lossless RGB24 rectangles and preferred X11 DPI |
| 2 | Vertical scroll copies |
| 4 | Decoded-frame acknowledgments and adaptive pacing |
| 8 | Local pointer shapes and hotspots |
| 16 | Live desktop resize |

Xsixel replies `CSI = 1 ; selectedMask s` before sending extended data. It
selects from the advertised bits and honors its command-line overrides.
Scroll copies require bits 1 and 4. A terminal that sends only standard
device attributes (including SIXEL feature 4) receives plain SIXEL.

For compatibility, the old `CSI = 1 u` query and `CSI = 1 ; dpi u` reply
remain available. The managed client can answer either query. Frame payload
formats are shared by both handshakes. RGB24 accepts
`DCS = 1 ; x ; y ; width ; height ; compressedBytes r payload ST`.
Coordinates are zero-based drawable pixels. The payload is unpadded base64 of
a single zlib stream containing packed RGB888 rows, top to bottom. A rectangle
must fit the current canvas (each axis at most 4096 pixels). Its compressed
length is bounded by the raw byte count plus one quarter of that count and
128 bytes. Both peers use this wire limit across zlib implementations. The receiver checks the
terminator, checksum and both lengths before committing any pixels or sending
a frame acknowledgement. Each new canvas starts with a full rectangle.

With the legacy handshake, a client offering scroll copies sends
`CSI = 1 ; 1 w` before its RGB reply. In either handshake, Xsixel announces
the active scroll stream with `CSI = 1 w` before announcing canvas geometry.
A copy uses
`CSI = 1 ; reference ; x ; y ; width ; height ; destinationRow ; rows ; sourceRow v`.
The box uses the same drawable coordinates as RGB rectangles. Both row offsets
are relative to its top edge. Source and destination spans stay within the box.
The source is the corresponding span from the immediately preceding acknowledged
frame. The sender verifies the source pixels exactly and follows the copy with
ordinary RGB rectangles for any remaining rows above and below the destination
span, in that order.

The receiver stages the copy and its residual rectangles until the next
`CSI = frameId n` marker. It commits the complete update with overlap-safe row
ordering, then acknowledges the frame. An invalid reference, span, or residual
causes the receiver to discard the update and reply `CSI = frameId x`. The
sender schedules a full RGB refresh. A geometry change invalidates the old
reference. Playback reconstructs copies after the recorded capability and a full
RGB frame, without sending feedback.

## Composition and damage

`st_vt_render_rgb` fills cell backgrounds, calls an optional glyph painter, then
composes graphic layers over the text. Writing text removes graphics under the
affected cells, so old images do not reappear when text is erased. The painter
receives resolved reverse-video colors and must clip glyphs to the grid.
Damage uses drawable pixels and includes changed text, graphic pixels and
cursor positions. Palette redefinitions and scrolling may conservatively
damage larger areas. Frontend cursor blinking and presentation are separate.

The core retains sixteen indexed graphic slots and a bounded persistent RGB
backing for recycled pixels. Creation serials preserve ordering when a recycled
slot was newer than other live layers. This permits rebuilding the text base
without losing old surrounding pixels. Scroll refresh clears retired pixels,
matching the pinned xterm's reconstruction from its surviving indexed slots.
Changing cell metrics also clears retired pixels; live image anchors follow the
new cell metrics. SDL expose and texture recreation retain the CPU image.
See `linux-desktop.md` for the measured 100-patch and delayed-presentation matrix.

## Reference evidence

The host is independently written. Behavioral references are `charproc.c`
(VT controls and replies), `button.c` (tracking and encoding) and `graphics.c`
(`erase_graphic`, `pixelarea_clear_displayed_graphics`, scrolling) from xterm
snapshot 412, pin `5c75ead9a75d4b2e666ca06fa94503b5766ed93f`. The small
`st_sixel_erase` extension follows the existing adapted core's indexed-pixel
representation; original notices remain in that file. No reference checkout
was changed.

The original two-profile fixtures and producer captures are preserved.
`tests/fixtures/vt/manifest.json` records additional captures from the same
pinned binary: every checkpoint is repeated in a fresh xterm, with identical
RGB, cursor replies and text. CSI 0i plus DECPEX prints the full text grid to a
local file with `printAttributes: 0`; capture-only queries never enter the
producer stream. These independently captured grids include caption and shell
checkpoints, gallery entry/exit, Xsixel patches/teardown, cancellation, margins,
and text/erase/scroll across graphics. Glyph screenshots remain diagnostic;
font-independent graphic cases compare full drawable RGB.

`tests/check_vt.py` replays whole, bytewise and irregular reads. It checks the
original decoder graphic crops and cursor results, new grid/DSR checkpoints,
and directional producer terminal events at their exact host offsets. Captured
terminal bytes are expectations only; no recorded reply is fed into the host.
The only expected reply delta is the documented shorter DA1 option list.
Gallery press/release is generated at the captured pixel position and compared
with the actual SGR cell bytes. Unit coverage adds every split of a mixed
UTF-8/control/SIXEL stream, mode queries, pixel motion, drag/wheel, damage,
overflow, large ignored strings and error recovery.
`tests/fixtures/sdl-reference` adds repeated xterm captures for 100 patches and
the subsequent erase/scroll/alternate-screen boundary. Both pass in all three
read modes, alongside the unchanged original profile/producer fixtures.

To recapture, use the dependency preparation in `reference-capture.md`, then:

```sh
python3 tools/capture_vt_reference.py \
  --xterm /absolute/pinned-xterm --font-path /absolute/X11/misc \
  --fixtures tests/fixtures --output /absolute/new-vt-fixtures \
  --work /absolute/task-scratch
```

The capture needs Python Xlib, Xvfb, the fixed 6x13 font and the existing pinned
xterm build. The normal CTest suite only needs Python 3 and the C toolchain;
the optional `SIXEL_DESKTOP_TESTS` matrix additionally launches native X11.
