#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Capture VT checkpoints with pinned xterm: printer text, DSR and RGB.

Use an already-built reference and local Xvfb; never connects to a network.
Each checkpoint is captured twice in a fresh terminal and must be identical.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

from capture_reference import PIN, read_until, rgb_crop, wait_for, sixel, RESET


def child(host, work):
    import tty
    tty.setraw(0)
    work = Path(work)
    # DECPEX makes the printer cover the whole screen, including rows outside
    # a producer's scrolling margins. It does not alter screen contents.
    os.write(1, Path(host).read_bytes() + b"\x1b[?19h\x1b[0i\x1b[6n")
    (work / "reply.bin").write_bytes(read_until(0, b"R"))
    (work / "ready").touch()
    wait_for(lambda: (work / "done").exists(), [], "capture release", 30)


def cases(root):
    result = []
    for name in ["still-caption", "gallery-click-exit", "video-cancel", "xsixel-patch"]:
        directory = root / "producers" / name
        events = json.loads((directory / "events.json").read_text())
        host = (directory / "host.bin").read_bytes()
        checkpoints = {c["name"]: c for c in events["checkpoints"] if "name" in c}
        for label in (["gallery-before-click", "final"] if name == "gallery-click-exit" else
                      ["full-frame", "positioned-patch", "final"] if name == "xsixel-patch" else ["final"]):
            c = checkpoints[label]
            result.append((name + "-" + label, host[:c["host_offset"]], False,
                           {"producer": name, "host_offset": c["host_offset"]}))
    image = sixel(b'"1;1;120;96#1;2;100;0;0#1' + b"!120~-" * 16)
    base = RESET + b"\x1b[?80h" + image
    interactions = {
        "text-space-over-image": base + b"\x1b[2;3H ",
        "erase-line-image": base + b"\x1b[3;5H\x1b[K",
        "erase-display-image": base + b"\x1b[4;7H\x1b[J",
        "scroll-image": base + b"\x1b[20;1H\n\n",
        "alternate-image": base + b"\x1b[?1049h" + sixel(b"#2;2;0;100;0!24~") + b"\x1b[?1049l",
        "bottom-margin": RESET + b"top\x1b[2;19r\x1b[19;1Hbottom\nnext\x1b[20;1Houtside",
        "caption-shell": RESET + b"prompt$ \r\n\n\x1b7\x1b[1A" + sixel(b"#2;2;0;0;100!24~") + b"\x1b8caption\r\nprompt$ ",
    }
    pattern = RESET + b"\x1b[?80h" + sixel(b'\"1;1;300;260#1;2;100;0;0#2;2;0;0;100' + b'#1!150~#2!150~-' * 44) + b"\x1b[?80l"
    for i in range(100):
        pattern += b"\x1b[%d;%dH" % (2+i%10,2+(i*7)%45) + sixel(b'\"1;1;8;6#3;2;%d;100;0#3!8~' % (100 if i%2 else 0), True)
    interactions["100-patches"] = pattern
    interactions["100-patches-erase-scroll"] = pattern + b"\x1b[2;2H \x1b[3;3H\x1b[K\x1b[20;1H\n\x1b[?1049hALT\x1b[?1049l"
    result += [(name, host, name != "bottom-margin" and name != "caption-shell", {})
               for name, host in interactions.items()]
    return result


def capture(args):
    from Xlib import display
    args.work.mkdir(parents=True, exist_ok=True)
    args.output.mkdir(parents=True, exist_ok=True)
    display_file = args.work / "display"
    with display_file.open("wb") as fd, (args.work / "xvfb.log").open("wb") as log:
        server = subprocess.Popen(["Xvfb", "-displayfd", str(fd.fileno()), "-screen", "0", "800x600x24",
                                   "-fp", str(args.font_path), "-nolisten", "tcp", "-ac"],
                                  pass_fds=[fd.fileno()], stdout=log, stderr=log)
    connection = None
    records = []
    try:
        number = wait_for(lambda: display_file.read_text().strip(), [server], "Xvfb")
        connection = display.Display(":" + number)
        for name, host, compare_pixels, source in cases(args.fixtures):
            if args.only and name not in args.only.split(','): continue
            path = args.output / (name + ".host.bin")
            path.write_bytes(host)
            runs = []
            for repeat in range(2):
                work = args.work / (name + "-" + str(repeat)); work.mkdir()
                command = [str(args.xterm), "-display", ":" + number, "-geometry", "50x20+0+0", "+sb", "-b", "0",
                           "-bw", "0", "-fn", "6x13", "-fg", "white", "-bg", "black", "-u8",
                           "-xrm", "*decTerminalID: vt340", "-xrm", "*numColorRegisters: 256",
                           "-xrm", "*printerCommand: cat > " + str(work / "grid.txt"),
                           "-xrm", "*printerAutoClose: true", "-xrm", "*printAttributes: 0",
                           "-e", sys.executable, str(Path(__file__).resolve()), "--child", str(path), str(work)]
                with (work / "xterm.log").open("wb") as log:
                    p = subprocess.Popen(command, stdout=log, stderr=log)
                try:
                    wait_for(lambda: (work / "ready").exists(), [p], name)
                    wait_for(lambda: (work / "grid.txt").exists() and (work / "grid.txt").stat().st_size > 0,
                             [p], "printer grid")
                    time.sleep(.1)
                    windows = connection.screen().root.query_tree().children
                    assert len(windows) == 1
                    rgb = rgb_crop(windows[0], [0, 0, 300, 260], connection)
                    text = (work / "grid.txt").read_bytes().decode("utf-8").replace("\r", "").replace("\f", "")
                    grid = text.splitlines()
                    assert len(grid) == 20, (name, repr(text))
                    grid = [line.rstrip().ljust(50) for line in grid]
                    assert all(len(line) == 50 for line in grid)
                    reply = (work / "reply.bin").read_bytes()
                    runs.append((grid, reply, rgb))
                    (work / "done").touch(); assert p.wait(timeout=5) == 0
                finally:
                    if p.poll() is None: p.terminate(); p.wait(timeout=5)
                    connection.sync()
            assert runs[0] == runs[1], "nonrepeatable " + name
            grid, reply, rgb = runs[0]
            (args.output / (name + ".ppm")).write_bytes(rgb)
            (args.output / (name + ".reply.bin")).write_bytes(reply)
            (args.output / (name + ".grid.json")).write_text(json.dumps(grid) + "\n")
            records.append({"name": name, "compare_pixels": compare_pixels, "source": source})
            print(name + ": two captures identical", flush=True)
    finally:
        if connection: connection.close()
        server.terminate(); server.wait(timeout=5)
    files = [{"path": str(p.relative_to(args.output)), "sha256": hashlib.sha256(p.read_bytes()).hexdigest(),
              "bytes": p.stat().st_size} for p in sorted(args.output.iterdir()) if p.name != "manifest.json"]
    manifest = {"xterm_pin": PIN, "xterm_sha256": hashlib.sha256(args.xterm.read_bytes()).hexdigest(),
                "observed_at": datetime.now(timezone.utc).isoformat(), "geometry": [20,50,6,13],
                "profile": "vt340-256", "font": "6x13", "runs": 2,
                "text_capture": "CSI 0i via printerCommand, printAttributes=0; 20 rows padded to 50 columns",
                "cases": records, "files": files}
    (args.output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--child":
        child(sys.argv[2], sys.argv[3])
    else:
        p = argparse.ArgumentParser(description=__doc__)
        for name in ["xterm", "font-path", "fixtures", "output", "work"]: p.add_argument("--" + name, type=Path, required=True)
        p.add_argument("--only", help="Comma-separated checkpoint names")
        capture(p.parse_args())
