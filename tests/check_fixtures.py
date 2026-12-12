# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify fixture provenance bytes and the portable pixel comparator contract."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    comparator, root = sys.argv[1], Path(sys.argv[2])
    manifest = json.loads((root / "manifest.json").read_text())
    count = 0
    for item in manifest["files"]:
        path = root / item["path"]
        assert hashlib.sha256(path.read_bytes()).hexdigest() == item["sha256"], path
        if path.suffix == ".ppm":
            subprocess.run([comparator, str(path), str(path)], check=True, stdout=subprocess.DEVNULL)
            count += 1
    # A translated patterned patch must fail, including when dimensions match.
    patch = root / "vt340-256" / "patterned-patch.ppm"
    raw = patch.read_bytes()
    header, payload = raw.split(b"\n255\n", 1)
    width = int(header.splitlines()[1].split()[0])
    row = width * 3
    shifted = b"".join(payload[i + 3:i + row] + payload[i:i + 3]
                       for i in range(0, len(payload), row))
    with tempfile.TemporaryDirectory() as work:
        altered = Path(work) / "shifted.ppm"
        altered.write_bytes(header + b"\n255\n" + shifted)
        result = subprocess.run([comparator, str(patch), str(altered)], capture_output=True)
        assert result.returncode == 1, result
    assert count > 0
    producers = 0
    for producer in manifest["producers"]:
        events_path = root / producer["events"]
        events = json.loads(events_path.read_text())
        directory = events_path.parent
        assert events["exit_code"] == 0
        assert (events["rows"], events["columns"], events["drawable"]) == (20, 50, [300, 260])
        combined = (directory / "terminal.bin").read_bytes()
        replies = bytearray()
        inputs = bytearray()
        offset = 0
        for start, end in events["reply_spans_in_terminal_stream"]:
            inputs.extend(combined[offset:start])
            replies.extend(combined[start:end])
            offset = end
        inputs.extend(combined[offset:])
        assert bytes(inputs) == (directory / "input.bin").read_bytes()
        assert bytes(replies) == (directory / "reply.bin").read_bytes()
        assert replies, "expected actual capability replies"
        host = (directory / "host.bin").read_bytes()
        if producer["name"] == "video-cancel":
            assert inputs == b"q" and b"\x18\x1b\\" in host
        elif producer["name"] == "gallery-click-exit":
            assert b"\x1b[<0;6;6M\x1b[<0;6;6mq" == inputs
            assert b"'gallery/one.ppm'" in host
        else:
            assert not inputs
        for checkpoint in events["checkpoints"]:
            assert 0 <= checkpoint["host_offset"] <= len(host)
        producers += 1
    assert producers == 4
    print(f"{count} PPM fixtures and {producers} producer exchanges verified; deliberately shifted patch rejected")


if __name__ == "__main__":
    main()
