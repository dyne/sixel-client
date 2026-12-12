#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Capture pinned xterm's drawable RGB pixels and actual PTY replies.

Requires Linux, Xvfb, python-xlib and an already built pinned xterm. No root
installation is needed. All subprocesses are reaped, including on failure.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
import re
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time

PIN = "5c75ead9a75d4b2e666ca06fa94503b5766ed93f"
ESC = b"\x1b"
ST = ESC + b"\\"
RESET = ESC + b"[?25l" + ESC + b"[2J" + ESC + b"[H"
QUERY = ESC + b"[?1;1;0S" + ESC + b"[?2;1;0S" + ESC + b"[16t" + ESC + b"[14t" + ESC + b"[6n"


def sixel(body, transparent=False):
    return ESC + (b"P0;1q" if transparent else b"Pq") + body + ST


def fixtures():
    red = b"#1;2;100;0;0#1"
    blue = b"#2;2;0;0;100#2"
    background = sixel(b'"1;1;120;96' + blue + b"!120~-" * 16)
    cases = {
        "default-palette": sixel(b"".join(b"#%d!%d?!6~$" % (i, i * 6) for i in range(1, 16))),
        "opaque": sixel(b'"1;1;24;12' + red + b"!24~-!24~"),
        "transparent-overlay": background + ESC + b"[1;1H" + sixel(red + b"!24F", True),
        "opaque-overlay": background + ESC + b"[1;1H" + sixel(b'"1;1;24;12' + red + b"!24F"),
        "aspect": sixel(b'"2;1;24;12' + red + b"!24F-!12~"),
        "repeat-bands-cr": sixel(red + b"!32~$" + blue + b"!16B-!20~"),
        "rgb-hls": sixel(red + b"!20~$#2;1;120;50;100#2!10~-#3;1;240;50;100#3!20~"),
        "register-reuse-private": sixel(red + b"!20~") + ESC + b"[1;6H" + sixel(b"#1!20~"),
        "register-reuse-shared": ESC + b"[?1070l" + sixel(red + b"!20~") + ESC + b"[1;6H" + sixel(b"#1!20~"),
        "redefine-private": sixel(red + b"!20~") + ESC + b"[1;6H" + sixel(b"#1;2;0;100;0#1!20~"),
        "redefine-shared": ESC + b"[?1070l" + sixel(red + b"!20~") + ESC + b"[1;6H" + sixel(b"#1;2;0;100;0#1!20~"),
        "high-register": sixel(b"#200;2;100;0;100#200!24~"),
        "redefine-within-image": sixel(red + b"!20~$#1;2;0;100;0#1!10~"),
        "patterned-patch": background + ESC + b"[3;5H" + sixel(red + b"!8~-!8~", True),
        "clipped-edge": ESC + b"[1;49H" + sixel(red + b"!36~"),
        "scrolling": ESC + b"[19;1H" + sixel(b'"1;1;24;48' + red + b"!24~-" * 8),
        "cancel-recover": ESC + b"Pq#1;2;100;0;0!20~\x18" + sixel(blue + b"!12~"),
    }
    return {name: {"host": RESET + data, "crop": [0, 0, 300, 260] if name in
                   ("clipped-edge", "scrolling") else [0, 0, 120, 96]}
            for name, data in cases.items()}


def read_until(fd, suffix, timeout=5):
    data = bytearray()
    deadline = time.monotonic() + timeout
    while not data.endswith(suffix):
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([fd], [], [], remaining)[0]:
            raise RuntimeError(f"terminal reply timed out: {bytes(data)!r}")
        chunk = os.read(fd, 65536)
        if not chunk:
            raise RuntimeError("terminal closed while waiting for reply")
        data.extend(chunk)
    return bytes(data)


def replay_child(host, out):
    import termios
    import tty
    original = termios.tcgetattr(0)
    try:
        tty.setraw(0)
        os.write(1, Path(host).read_bytes() + QUERY)
        reply = read_until(0, b"R")
        Path(out, "reply.bin").write_bytes(reply)
        Path(out, "ready").touch()
        deadline = time.monotonic() + 30
        while not Path(out, "done").exists():
            if time.monotonic() > deadline:
                raise RuntimeError("capture controller did not release child")
            time.sleep(.02)
    finally:
        termios.tcsetattr(0, termios.TCSANOW, original)


def wait_for(predicate, processes, label, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if any(p.poll() is not None for p in processes):
            raise RuntimeError(f"{label}: subprocess exited early")
        value = predicate()
        if value:
            return value
        time.sleep(.02)
    raise RuntimeError(f"{label}: timed out")


def rgb_crop(window, crop, connection):
    from Xlib import X
    x, y, w, h = crop
    image = window.get_image(x, y, w, h, X.ZPixmap, 0xffffffff)
    # Xvfb is deliberately started with a 24-bit TrueColor screen. Validate
    # server layout before converting its BGRX (LSB) or XRGB (MSB) bytes.
    assert image.depth == 24
    assert len(image.data) == w * h * 4
    raw = image.data
    out = bytearray(w * h * 3)
    little = connection.display.info.image_byte_order == X.LSBFirst
    for i in range(w * h):
        pixel = raw[i * 4:i * 4 + 4]
        out[i * 3:i * 3 + 3] = bytes((pixel[2], pixel[1], pixel[0])) if little else pixel[1:4]
    return f"P6\n{w} {h}\n255\n".encode() + out


def capture_one(xterm, display_name, connection, profile, host, crop, work, log):
    args = [str(xterm), "-display", display_name, "-geometry", "50x20+0+0", "+sb",
            "-b", "0", "-bw", "0", "-fn", "6x13", "-fg", "white", "-bg", "black",
            "-xrm", "*decTerminalID: vt340", "-xrm", "*allowWindowOps: true"]
    if profile == "vt340-256":
        args += ["-xrm", "*numColorRegisters: 256"]
    args += ["-e", sys.executable, str(Path(__file__).resolve()), "--child", str(host), str(work)]
    process = subprocess.Popen(args, stdout=log, stderr=log)
    try:
        wait_for(lambda: (work / "ready").exists(), [process], "PTY replay")
        root = connection.screen().root
        windows = root.query_tree().children
        assert len(windows) == 1, f"expected one xterm drawable, got {len(windows)}"
        window = windows[0]
        geometry = window.get_geometry()
        assert (geometry.width, geometry.height) == (300, 260), geometry
        connection.sync()
        previous = None
        same = 0
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            pixels = rgb_crop(window, crop, connection)
            same = same + 1 if pixels == previous else 0
            if same >= 3:
                break
            previous = pixels
            time.sleep(.03)
        else:
            raise RuntimeError("drawable failed to settle")
        reply = (work / "reply.bin").read_bytes()
        (work / "done").touch()
        assert process.wait(timeout=5) == 0
        return pixels, reply, args[:-6]
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)
        connection.sync()


def capture(args):
    from Xlib import display
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    manifest = {"schema": 1, "reference": {"repository": "xterm-x11/xterm-snapshots",
                "commit": PIN, "binary_sha256": hashlib.sha256(args.xterm.read_bytes()).hexdigest(),
                "font_sha256": hashlib.sha256((args.font_path / "6x13.pcf.gz").read_bytes()).hexdigest(),
                "version": subprocess.check_output([str(args.xterm), "-version"], text=True).strip()},
                "observed_at": datetime.now(timezone.utc).isoformat(),
                "geometry": {"rows": 20, "columns": 50, "drawable": [300, 260], "cell": [6, 13]},
                "capture": "XGetImage on xterm drawable, 24-bit TrueColor; RGB P6 crops; cursor hidden",
                "term": "xterm", "runs_per_fixture": 2, "profiles": {}, "cases": [], "files": []}
    with tempfile.TemporaryDirectory(prefix="reference-", dir=args.work) as temp:
        temp = Path(temp)
        display_file = temp / "display"
        with display_file.open("wb") as number, (temp / "xvfb.log").open("wb") as log:
            server = subprocess.Popen(["Xvfb", "-displayfd", str(number.fileno()), "-screen", "0", "800x600x24",
                                       "-fp", str(args.font_path), "-nolisten", "tcp", "-ac"],
                                      pass_fds=[number.fileno()], stdout=log, stderr=log)
        connection = None
        try:
            name = wait_for(lambda: display_file.read_text().strip(), [server], "Xvfb display")
            connection = display.Display(":" + name)
            for profile in ["vt340-bare", "vt340-256"]:
                directory = output / profile
                directory.mkdir(exist_ok=True)
                for case, spec in fixtures().items():
                    host = directory / (case + ".host.bin")
                    host.write_bytes(spec["host"])
                    results = []
                    for repeat in range(2):
                        work = temp / f"{profile}-{case}-{repeat}"
                        work.mkdir()
                        with (work / "xterm.log").open("wb") as log:
                            results.append(capture_one(args.xterm, ":" + name, connection, profile,
                                                       host, spec["crop"], work, log))
                    assert results[0][:2] == results[1][:2], f"nonrepeatable {profile}/{case}"
                    pixels, reply, command = results[0]
                    registers = re.search(rb"\x1b\[\?1;0;([0-9]+)S", reply)
                    assert registers, f"missing successful color-register query: {reply!r}"
                    if profile == "vt340-256":
                        assert int(registers[1]) == 256
                    (directory / (case + ".ppm")).write_bytes(pixels)
                    (directory / (case + ".reply.bin")).write_bytes(reply)
                    manifest["profiles"][profile] = {"command": command, "observed_reply_hex": reply.hex(),
                        "num_color_registers": int(registers[1]),
                        "private_color_registers": "xterm default true, fixture shared override DEC 1070l"}
                    manifest["cases"].append({"profile": profile, "name": case, "crop": spec["crop"],
                        "host": f"{profile}/{case}.host.bin", "reply": f"{profile}/{case}.reply.bin",
                        "pixels": f"{profile}/{case}.ppm", "checkpoint_queries_hex": QUERY.hex(),
                        "cursor_reply_hex": reply[reply.rfind(ESC + b"["):].hex()})
                    print(f"{profile}/{case}: two captures identical", flush=True)
        finally:
            if connection:
                connection.close()
            server.terminate()
            server.wait(timeout=5)
    write_manifest(output, manifest)


def write_manifest(output, manifest):
    manifest["files"] = []
    manifest["producers"] = []
    for events_path in sorted((output / "producers").glob("*/events.json")):
        events = json.loads(events_path.read_text())
        manifest["producers"].append({"name": events_path.parent.name,
            "events": str(events_path.relative_to(output)), "commit": events["producer_pin"],
            "observed_at": events["observed_at"]})
    for path in sorted(output.rglob("*")):
        if path.is_file() and path.name != "manifest.json":
            data = path.read_bytes()
            manifest["files"].append({"path": str(path.relative_to(output)), "bytes": len(data),
                                      "sha256": hashlib.sha256(data).hexdigest()})
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "--child":
        replay_child(sys.argv[2], sys.argv[3])
        return
    if len(sys.argv) == 3 and sys.argv[1] == "--refresh-manifest":
        output = Path(sys.argv[2])
        write_manifest(output, json.loads((output / "manifest.json").read_text()))
        return
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xterm", type=Path, required=True)
    parser.add_argument("--font-path", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    capture(parser.parse_args())


if __name__ == "__main__":
    main()
