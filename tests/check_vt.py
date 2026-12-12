# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify product VT host, directional producer events and pinned xterm text/RGB."""
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

XTERM_DA = b"\x1b[?63;1;2;4;6;9;15;17;22;28c"
HOST_DA = b"\x1b[?63;4c"  # Deliberately advertise only implemented option 4.


def ppm(path):
    head, data = path.read_bytes().split(b"\n255\n", 1)
    w, h = map(int, head.splitlines()[1].split())
    assert len(data) == w*h*3
    return w, h, data


def main():
    executable, root, report = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    failures, count = [], 0
    manifest = json.loads((root / "manifest.json").read_text())
    vt = root / "vt"
    refs = json.loads((vt / "manifest.json").read_text())
    extra=root/'sdl-reference'
    if extra.exists():
        extra_manifest=json.loads((extra/'manifest.json').read_text())
        for item in extra_manifest['files']:
            assert hashlib.sha256((extra/item['path']).read_bytes()).hexdigest()==item['sha256']
    for item in refs["files"]:
        assert hashlib.sha256((vt/item["path"]).read_bytes()).hexdigest() == item["sha256"], item["path"]
    with tempfile.TemporaryDirectory(prefix="vt-goldens-") as work:
        prefix = Path(work)/"result"

        def run(name, host, registers=256, chunk=0, limit=-1, action=0, query=0,
                reply=None, position=None, grid=None, crop=None, pixels=None):
            nonlocal count
            count += 1
            try:
                p = subprocess.run([executable,str(host),str(prefix),str(registers),str(chunk),str(limit),str(action),str(query)],capture_output=True)
                assert p.returncode == 0, f"exit {p.returncode}: {p.stderr.decode(errors='replace')}"
                meta = json.loads(prefix.with_suffix(".json").read_text())
                if reply is not None:
                    actual = prefix.with_suffix(".reply").read_bytes()
                    assert actual == reply, f"reply {actual!r} != {reply!r}"
                if position is not None:
                    assert [meta["row"],meta["column"]] == list(position), f"cursor {meta['row'],meta['column']} != {position}"
                if grid is not None:
                    expected = [[ord(c) for c in line] for line in grid]
                    assert meta["grid"] == expected, next((f"row {i}: {''.join(chr(c) for c in a)!r} != {''.join(chr(c) for c in b)!r}"
                        for i,(a,b) in enumerate(zip(meta["grid"],expected)) if a != b), "grid dimensions")
                if pixels is not None:
                    w,_,rgb = ppm(prefix.with_suffix(".ppm")); ew,eh,expected = ppm(pixels)
                    x,y,cw,ch = crop or [0,0,w,260]
                    assert (ew,eh) == (cw,ch)
                    actual = b"".join(rgb[((y+r)*w+x)*3:((y+r)*w+x+cw)*3] for r in range(ch))
                    assert actual == expected, f"RGB mismatch: {sum(actual[i:i+3]!=expected[i:i+3] for i in range(0,len(actual),3))} pixels"
            except Exception as e:
                failures.append({"id":name,"cause":str(e)})

        for mode,chunk in [("whole",0),("byte",1),("irregular",7)]:
            for case in manifest["cases"]:
                cursor = re.findall(rb"\x1b\[(\d+);(\d+)R",(root/case["reply"]).read_bytes())[-1]
                run(case["profile"]+"/"+case["name"]+"/"+mode,root/case["host"],
                    registers=manifest["profiles"][case["profile"]]["num_color_registers"],chunk=chunk,
                    position=[int(c)-1 for c in cursor],crop=case["crop"],pixels=root/case["pixels"])
            for case in refs["cases"]:
                name=case["name"];captured=(vt/(name+".reply.bin")).read_bytes()
                cursor=re.findall(rb"\x1b\[(\d+);(\d+)R",captured)[-1]
                run(name+"/"+mode,vt/(name+".host.bin"),chunk=chunk,query=1,
                    reply=captured.replace(XTERM_DA,HOST_DA),position=[int(c)-1 for c in cursor],
                    grid=json.loads((vt/(name+".grid.json")).read_text()),
                    pixels=vt/(name+".ppm") if case["compare_pixels"] else None)
            if extra.exists():
                for case in extra_manifest['cases']:
                    name=case['name'];captured=(extra/(name+'.reply.bin')).read_bytes()
                    run(name+'/'+mode,extra/(name+'.host.bin'),chunk=chunk,query=1,
                        reply=captured.replace(XTERM_DA,HOST_DA),grid=json.loads((extra/(name+'.grid.json')).read_text()),
                        pixels=extra/(name+'.ppm') if case['compare_pixels'] else None)
            for producer in manifest["producers"]:
                directory=(root/producer["events"]).parent;events=json.loads((directory/"events.json").read_text())
                terminal=(directory/"terminal.bin").read_bytes()
                spans=events["reply_spans_in_terminal_stream"]
                replies=b""
                for i,event in enumerate(events["events"]):
                    if event["direction"] != "terminal": continue
                    start,end=event["offset"],event["offset"]+event["length"]
                    expected_input=bytearray()
                    for j in range(start,end):
                        if any(a<=j<b for a,b in spans): replies+=terminal[j:j+1]
                        else: expected_input.extend(terminal[j:j+1])
                    action=1 if expected_input.startswith(b"\x1b[<") else 2 if expected_input==b"q" else 0
                    assert not expected_input or action, expected_input
                    run(producer["name"]+f"/event-{i}/"+mode,directory/"host.bin",chunk=chunk,
                        limit=event["host_offset"],action=action,reply=replies.replace(XTERM_DA,HOST_DA)+expected_input)
                for checkpoint in events["checkpoints"]:
                    if "pixels" in checkpoint and "comparison" not in checkpoint:
                        run(producer["name"]+"/"+checkpoint["name"]+"/"+mode,directory/"host.bin",chunk=chunk,
                            limit=checkpoint["host_offset"],pixels=directory/checkpoint["pixels"],crop=checkpoint["crop"])
    result={"observed_at":datetime.now(timezone.utc).isoformat(),"executed":count,"failed":len(failures),"skipped":0,
            "failures":failures,"da1_delta":{"reference":XTERM_DA.hex(),"product":HOST_DA.hex(),"reason":"option 4 only"}}
    report.write_text(json.dumps(result,indent=2)+"\n")
    print(f"VT transcripts: {count-len(failures)}/{count} passed; {len(failures)} failed, 0 skipped")
    for f in failures[:8]: print(f["id"]+": "+f["cause"])
    print("complete results:",report)
    return bool(failures)


if __name__ == "__main__": sys.exit(main())
