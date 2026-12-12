# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the headless decoder with captured xterm graphic/cursor results."""
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def ppm(path):
    header, rgb = path.read_bytes().split(b"\n255\n", 1)
    width, height = map(int, header.splitlines()[1].split())
    assert len(rgb) == width * height * 3
    return width, height, rgb


def cursor(reply):
    row, column = re.findall(rb"\x1b\[([0-9]+);([0-9]+)R", reply)[-1]
    return int(row) - 1, int(column) - 1


def main():
    executable, root, report = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    manifest = json.loads((root / "manifest.json").read_text())
    failures, executed = [], 0
    modes = [("whole", 0), ("byte", 1), ("irregular", 7)]
    with tempfile.TemporaryDirectory(prefix="sixel-goldens-") as scratch:
        output, meta = Path(scratch) / "actual.ppm", Path(scratch) / "actual.json"

        def run(name, host, registers, chunk, limit, crop=None, expected=None, position=None):
            nonlocal executed
            executed += 1
            result = subprocess.run([executable, str(host), str(output), str(meta), str(registers),
                                     str(chunk), str(limit)], capture_output=True)
            try:
                assert result.returncode == 0, f"exit {result.returncode}: {result.stderr.decode(errors='replace')}"
                actual = json.loads(meta.read_text())
                x, y, w, h = actual["dirty"]
                assert 0 <= x <= 300 and 0 <= y <= 260 and 0 <= w <= 300 - x and 0 <= h <= 260 - y, actual
                if position is not None:
                    assert (actual["row"], actual["column"]) == position, f"cursor {actual} != {position}"
                if crop is not None:
                    width, _, rgb = ppm(output)
                    ex_width, ex_height, expected_rgb = ppm(expected)
                    x, y, w, h = crop
                    assert (w, h) == (ex_width, ex_height)
                    cropped = b"".join(rgb[((y + row) * width + x) * 3:((y + row) * width + x + w) * 3]
                                       for row in range(h))
                    if cropped != expected_rgb:
                        pixels = [i // 3 for i in range(0, len(cropped), 3)
                                  if cropped[i:i + 3] != expected_rgb[i:i + 3]]
                        i = pixels[0] * 3
                        raise AssertionError(f"{len(pixels)} pixels differ; first at {pixels[0] % w},{pixels[0] // w}: "
                                             f"{cropped[i:i+3].hex()} != {expected_rgb[i:i+3].hex()}")
            except Exception as error:
                failures.append({"id": name, "cause": str(error)})

        for case in manifest["cases"]:
            registers = manifest["profiles"][case["profile"]]["num_color_registers"]
            position = cursor((root / case["reply"]).read_bytes())
            for mode, chunk in modes:
                run(f"{case['profile']}/{case['name']}/{mode}", root / case["host"], registers, chunk, -1,
                    case["crop"], root / case["pixels"], position)
        for producer in manifest["producers"]:
            directory = (root / producer["events"]).parent
            events = json.loads((directory / "events.json").read_text())
            for mode, chunk in modes:
                for checkpoint in events["checkpoints"]:
                    if "pixels" in checkpoint and "comparison" not in checkpoint:
                        run(f"{producer['name']}/{checkpoint['name']}/{mode}", directory / "host.bin", 256,
                            chunk, checkpoint["host_offset"], checkpoint["crop"], directory / checkpoint["pixels"])
                run(f"{producer['name']}/final-cursor/{mode}", directory / "host.bin", 256, chunk, -1,
                    position=cursor((directory / "checkpoint.reply.bin").read_bytes()))
    result = {"observed_at": datetime.now(timezone.utc).isoformat(), "executed": executed,
              "failed": len(failures), "skipped": 0, "failures": failures}
    report.write_text(json.dumps(result, indent=2) + "\n")
    print(f"decoder goldens: {executed - len(failures)}/{executed} passed; {len(failures)} failed, 0 skipped")
    for failure in failures[:8]:
        print(f"{failure['id']}: {failure['cause']}")
    print(f"complete results: {report}")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
