#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record short PTY exchanges from pinned si and Xsixel inside pinned xterm."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
import re
from pathlib import Path
import signal
import subprocess
import sys
import time

from capture_reference import PIN, rgb_crop, wait_for


def snapshot(connection, directory, name, crop):
    windows = connection.screen().root.query_tree().children
    assert len(windows) == 1
    pixels = rgb_crop(windows[0], crop, connection)
    (directory / (name + ".ppm")).write_bytes(pixels)
    return {"name": name, "crop": crop, "pixels": name + ".ppm"}


def inject(connection, key=None, click=None):
    from Xlib import X, XK
    from Xlib.ext import xtest
    window = connection.screen().root.query_tree().children[0]
    window.set_input_focus(X.RevertToParent, X.CurrentTime)
    if click:
        xtest.fake_input(connection, X.MotionNotify, x=click[0], y=click[1])
        xtest.fake_input(connection, X.ButtonPress, 1)
        xtest.fake_input(connection, X.ButtonRelease, 1)
    if key:
        code = connection.keysym_to_keycode(XK.string_to_keysym(key))
        xtest.fake_input(connection, X.KeyPress, code)
        xtest.fake_input(connection, X.KeyRelease, code)
    connection.sync()


def run_case(args, name, command, cwd, connection, display_name, directory):
    from Xlib import display, X
    directory.mkdir()
    recorder_options = (["--stderr", str(directory / "stderr.log")] if name == "xsixel-patch"
                        else ["--hold-frame"] if name == "video-cancel" else [])
    xterm_command = [str(args.xterm), "-display", display_name, "-geometry", "50x20+0+0", "+sb",
                     "-b", "0", "-bw", "0", "-fn", "6x13", "-fg", "white", "-bg", "black",
                     "-xrm", "*decTerminalID: vt340", "-xrm", "*numColorRegisters: 256",
                     "-xrm", "*allowWindowOps: true", "-e", sys.executable,
                     str(Path(__file__).with_name("record_pty.py")), str(directory), str(cwd)] + recorder_options + command
    checkpoints = []
    inner = None
    with (directory / "xterm.log").open("wb") as log:
        process = subprocess.Popen(xterm_command, stdout=log, stderr=log)
    try:
        wait_for(lambda: (directory / "ready").exists(), [process], name + " startup")
        if name == "xsixel-patch":
            path = directory / "producer-display"
            number = wait_for(lambda: path.read_text().strip() if path.exists() else None,
                              [process], "Xsixel handshake")
            inner = display.Display(":" + number)
            screen = inner.screen()
            window = screen.root.create_window(0, 0, screen.width_in_pixels, screen.height_in_pixels,
                       0, screen.root_depth, background_pixel=0xff0000, event_mask=X.ExposureMask)
            window.map()
            gc = window.create_gc(foreground=0x00ff00)
            window.fill_rectangle(gc, 0, 0, 24, 12)
            inner.sync()
            time.sleep(.3)
            before = snapshot(connection, directory, "full-frame", [0, 0, 280, 220])
            before["host_offset"] = (directory / "host.bin").stat().st_size
            checkpoints.append(before)
            gc.change(foreground=0x0000ff)
            window.fill_rectangle(gc, 35, 37, 8, 16)
            inner.sync()
            # Wait for precisely the expected patch while preserving all surrounding pixels.
            previous = (directory / "full-frame.ppm").read_bytes()
            header, raw = previous.split(b"\n255\n", 1)
            expected = bytearray(raw)
            for y in range(37, 53):
                for x in range(35, 43):
                    expected[(y * 280 + x) * 3:(y * 280 + x) * 3 + 3] = b"\x00\x00\xff"
            windows = connection.screen().root.query_tree().children
            expected = header + b"\n255\n" + expected
            wait_for(lambda: rgb_crop(windows[0], [0, 0, 280, 220], connection) == expected,
                     [process], "positioned Xsixel patch")
            patch = snapshot(connection, directory, "positioned-patch", [0, 0, 280, 220])
            patch["host_offset"] = (directory / "host.bin").stat().st_size
            checkpoints.append(patch)
            os.kill(int((directory / "producer-pid").read_text()), signal.SIGTERM)
        elif name == "gallery-click-exit":
            host = directory / "host.bin"
            wait_for(lambda: host.exists() and b"\x1bP" in host.read_bytes(), [process], "gallery image")
            time.sleep(.3)
            shot = snapshot(connection, directory, "gallery-before-click", [0, 0, 300, 260])
            shot.update(host_offset=host.stat().st_size, comparison="text-and-graphics diagnostic; no cross-font comparison")
            checkpoints.append(shot)
            graphic = snapshot(connection, directory, "gallery-first-thumbnail", [0, 26, 24, 12])
            graphic["host_offset"] = host.stat().st_size
            checkpoints.append(graphic)
            checkpoints.append({"input": "XTEST left click at drawable pixel 30,65", "host_offset": host.stat().st_size})
            inject(connection, click=(30, 65))
            time.sleep(.15)
            inject(connection, key="q")
        elif name == "video-cancel":
            host = directory / "host.bin"
            wait_for(lambda: (directory / "frame-held").exists(), [process], "partial video frame held")
            checkpoints.append({"input": "XTEST q with producer PTY backpressure during first DCS",
                                "host_offset": host.stat().st_size})
            inject(connection, key="q")
        wait_for(lambda: (directory / "complete").exists(), [process], name + " completion")
        final = snapshot(connection, directory, "final", [0, 0, 300, 260])
        final.update(host_offset=(directory / "host.bin").stat().st_size,
                     comparison="text-and-graphics diagnostic; no cross-font comparison")
        checkpoints.append(final)
        if name == "still-caption":
            graphic = snapshot(connection, directory, "still-graphic", [0, 26, 24, 12])
            graphic["host_offset"] = final["host_offset"]
            checkpoints.append(graphic)
        (directory / "done").touch()
        assert process.wait(timeout=5) == 0
        events = json.loads((directory / "events.json").read_text())
        events["command"] = [Path(command[0]).name] + command[1:]
        events["cwd"] = "assets"
        events["checkpoints"] = checkpoints
        events["host_stream"] = "host.bin"
        events["expected_terminal_replies_and_input"] = "terminal.bin"
        inbound = (directory / "terminal.bin").read_bytes()
        pattern = rb"\x1b\[(?:\?[0-9;]+(?:\$y|c|S)|[0-9;]+[tR])"
        matches = list(re.finditer(pattern, inbound))
        (directory / "reply.bin").write_bytes(b"".join(match[0] for match in matches))
        (directory / "input.bin").write_bytes(re.sub(pattern, b"", inbound))
        events["reply_stream"] = "reply.bin"
        events["input_stream"] = "input.bin"
        events["reply_spans_in_terminal_stream"] = [[m.start(), m.end()] for m in matches]
        if name == "xsixel-patch":
            events["stderr_redirected"] = "stderr.log (not terminal protocol)"
        if name == "video-cancel":
            assert b"\x18\x1b\\" in (directory / "host.bin").read_bytes(), "no cancelled DCS captured"
        events["checkpoint_queries"] = "capture_reference.QUERY (not part of producer output)"
        events["producer_pin"] = ("97e11279909dd6459ab222bf0bf49c3c2437b75d" if name == "xsixel-patch"
                                  else "e73d09e86fcdf0343b1138b14724ffcc6160f61a")
        events["reference"] = {"xterm_pin": PIN, "profile": "vt340-256", "font": "6x13",
            "border": 0, "num_color_registers": 256, "capture": "XGetImage 24-bit TrueColor RGB P6"}
        events["observed_at"] = datetime.now(timezone.utc).isoformat()
        (directory / "events.json").write_text(json.dumps(events, indent=2) + "\n")
        print(f"{name}: host={(directory / 'host.bin').stat().st_size} bytes; producer exit={events['exit_code']}", flush=True)
    finally:
        if inner:
            from Xlib.error import ConnectionClosedError
            try:
                inner.close()
            except ConnectionClosedError:
                pass  # Xsixel has already shut down after the final checkpoint.
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)
        connection.sync()


def main():
    from Xlib import display
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["xterm", "si", "xsixel", "font-path", "output", "work"]:
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    assets = output / "assets"
    assets.mkdir(exist_ok=True)
    gallery = assets / "gallery"
    gallery.mkdir(exist_ok=True)
    ppm = b"P6\n24 12\n255\n" + (b"\xff\x00\x00" * 12 + b"\x00\x00\xff" * 12) * 12
    (assets / "caption.ppm").write_bytes(ppm)
    (gallery / "one.ppm").write_bytes(ppm)
    (gallery / "two.ppm").write_bytes(ppm.replace(b"\xff\x00\x00", b"\x00\xff\x00"))
    for path in [assets / "caption.ppm", gallery / "one.ppm", gallery / "two.ppm"]:
        os.utime(path, (1704067200, 1704067200))
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                    "testsrc=s=300x240:r=5:d=2,noise=all_seed=1:alls=80:allf=t",
                    "-c:v", "mpeg4", str(assets / "cancel.avi")], check=True)
    display_file = args.work / "producer-xvfb-display"
    with display_file.open("wb") as number, (args.work / "producer-xvfb.log").open("wb") as log:
        server = subprocess.Popen(["Xvfb", "-displayfd", str(number.fileno()), "-screen", "0", "800x600x24",
                    "-fp", str(args.font_path), "-nolisten", "tcp", "-ac"],
                    pass_fds=[number.fileno()], stdout=log, stderr=log)
    connection = None
    try:
        number = wait_for(lambda: display_file.read_text().strip(), [server], "Xvfb")
        connection = display.Display(":" + number)
        for name, command in [
            ("still-caption", [str(args.si), "caption.ppm"]),
            ("gallery-click-exit", [str(args.si), "-i", "gallery"]),
            ("video-cancel", [str(args.si), "cancel.avi"]),
            ("xsixel-patch", [str(args.xsixel), "-displayfd", "{displayfd}", "-ac", "-nolisten", "tcp",
                               "-extension", "RANDR"]),
        ]:
            run_case(args, name, command, assets, connection, ":" + number, output / name)
    finally:
        if connection:
            connection.close()
        server.terminate()
        server.wait(timeout=5)


if __name__ == "__main__":
    main()
