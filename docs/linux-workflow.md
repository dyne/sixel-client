# Test a Linux desktop over SSH

For everyday use, follow [Connect to your first desktop](../README.md#connect-to-your-first-desktop).
This guide reproduces the original terminal and Window Maker acceptance run
with pinned versions of the graphics tools.

Build and launch the terminal session using [the Linux bundle recipe](linux-delivery.md) and
[explicit SSH enrollment](ssh.md). The tested authentication format is an
unencrypted OpenSSH Ed25519 identity with libssh2's OpenSSL backend. Enroll the
server's verified public host key and the client's public authentication key
before starting; neither file is created or modified by sixel-desktop.

```sh
./bin/sixel-desktop user@host --identity /absolute/private-identity \
  --known-hosts /absolute/known_hosts --size 840x624
```

The first window is 840×624 drawable pixels in the measured scale-1 Linux
configuration, with 120×48 cells of 7×13 pixels. Choosing dimensions that are
whole text cells lets the Xsixel screen reach the entire viewport. Unused edge
pixels at other sizes retain the existing terminal border; the VT host reports
its usable text-grid area while the SSH PTY also carries the full drawable.

On the remote Linux host, use the existing producers unchanged:

```sh
si earth.jpg
si -i photos/ > selection.txt
```

The still displays its filename/date caption and returns to a readable prompt.
Click gallery thumbnails, or move with arrows and press Enter to select;
`q` exits and writes the selected paths. The acceptance test copies a public
NASA Apollo 17 Earth JPEG into a separate server-side fixture directory, then
checks a real mouse selection of `gallery/one.jpg`.
[Photo source and attribution](https://commons.wikimedia.org/wiki/File:The_Earth_seen_from_Apollo_17.jpg).
The photo is verification input and is not part of the client archive.

For Xsixel, use its pinned source's
[`hw/xsixel/README.md`](https://github.com/jaromil/xlibre/blob/97e11279909dd6459ab222bf0bf49c3c2437b75d/hw/xsixel/README.md)
build and authenticated Window Maker recipe. From the remote shell, an
equivalent two-shell trial is:

```sh
export DISPLAY=:90
export XAUTHORITY=$(mktemp)
xauth -f "$XAUTHORITY" add "$DISPLAY" . "$(mcookie)"
/absolute/Xsixel "$DISPLAY" -auth "$XAUTHORITY" -nolisten tcp -colors fixed
```

In a second remote shell with the same DISPLAY and XAUTHORITY:

```sh
wmaker --dont-restore --no-autolaunch --static &
xterm -geometry 40x12+60+70
```

Choose a free remote display and retain its private authority file only for
that session. Diagnostics belong in a separate remote log. Drag the titlebar,
type in the xterm and move to the far screen edge. Ctrl+C in the sixel-desktop
window stops Xsixel and restores normal terminal input. Resize the viewport,
then restart Xsixel: the server in this pinned test reads geometry at startup. Current managed sessions resize automatically.
Remove the trial authority file after the server and clients exit.

## Reproducing the acceptance run

`tools/check_live_desktop.py` is opt-in. Supply the verified client, pinned si
(`e73d09e86fcdf0343b1138b14724ffcc6160f61a`), pinned Xsixel
(`97e11279909dd6459ab222bf0bf49c3c2437b75d`), a task-local Debian Window Maker
SDK and the isolated OpenSSH test build described in `ssh.md`:

```sh
python3 tools/check_live_desktop.py --client /absolute/bin/sixel-desktop \
  --si /absolute/si --xsixel /absolute/Xsixel \
  --wmaker-sdk /absolute/wmaker-sdk --sshd-root /absolute/test-openssh-build \
  --producer-libraries /absolute/producer-runtime/lib \
  --photo /absolute/earth.jpg --output /absolute/evidence
```

It starts a fresh X11/Xvfb desktop and an authenticated localhost SSH PTY.
Native XTEST key and pointer events enter the actual SDL window; inner X11
connections observe frame geometry and pointer state. They do not inject the
tested drag or keyboard events. Private test identities and Xauthority are
removed during cleanup, and all owned processes are released and reaped.
The only preferences written are in the trial directory. The extracted
Window Maker menu and image paths are rebased there, avoiding system-install
symlinks. Python Xlib's extension-opcode map is isolated per display because
Xvfb and Xsixel use different assignments.

The checks cover a photo/caption/prompt, actual gallery selection, Window Maker
reparenting and titlebar drag, inner xterm input, far-edge pixel motion, cursor
blink, fixed-palette patches versus a forced full redraw, Ctrl+C restoration,
and a PTY resize to 1008×702 (144×54 cells) followed by Xsixel restart. A
temporary full-screen X window forces a full damaged frame; after it is
removed, steady desktop pixels must match the prior patched desktop exactly.

The client supports opt-in `--record-host FILE` for received raw VT bytes,
`--replies FILE` for generated replies/input, and `--session-report FILE` for
geometry, payload/upload counters and both negotiated compression directions.
Only host bytes are replay input. Recordings in this acceptance run contain
public media and scripted test text; SSH authentication does not enter the VT
stream. The report timestamps and byte offsets bind captures to that stream.
The test demonstrates Linux-to-Linux operation on one machine via loopback and
a virtual X11 desktop. It makes no separate-host, physical-monitor, Wayland,
or dynamic Xsixel resize claim.
