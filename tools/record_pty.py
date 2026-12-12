#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run an unchanged producer on a PTY inside xterm; record both byte directions.

Invoked by capture_producers.py, not by fixture replay. Captured replies and
input are evidence/expectations only and must never be replayed as host output.
"""
import errno
import fcntl
import json
import os
from pathlib import Path
import pty
import select
import signal
import struct
import sys
import termios
import time
import tty

from capture_reference import QUERY, read_until


def write_all(fd, data):
    while data:
        count = os.write(fd, data)
        if not count:
            raise RuntimeError("PTY write made no progress")
        data = data[count:]


def interrupted(signum, frame):
    raise InterruptedError(f"recorder interrupted by signal {signum}")


def record(work, directory, command):
    work = Path(work)
    stderr_path = None
    hold_frame = False
    while command[0].startswith("--"):
        if command[0] == "--stderr":
            stderr_path, command = command[1], command[2:]
        elif command[0] == "--hold-frame":
            hold_frame, command = True, command[1:]
        else:
            raise ValueError(command[0])
    original = termios.tcgetattr(0)
    pid = None
    events = []
    offsets = {"host": 0, "terminal": 0}
    started = time.monotonic()
    try:
        tty.setraw(0)
        pid, master = pty.fork()
        if pid == 0:
            os.chdir(directory)
            fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", 20, 50, 300, 260))
            os.environ["TERM"] = "xterm"
            os.environ["LC_ALL"] = "C.UTF-8"
            os.environ["TZ"] = "UTC"
            if stderr_path:
                errorfd = os.open(stderr_path, os.O_WRONLY | os.O_CREAT, 0o600)
                os.dup2(errorfd, 2)
                os.close(errorfd)
            if "{displayfd}" in command:
                displayfd = os.open(work / "producer-display", os.O_WRONLY | os.O_CREAT, 0o600)
                os.set_inheritable(displayfd, True)
                command = [str(displayfd) if arg == "{displayfd}" else arg for arg in command]
            os.execv(command[0], command)
        signal.signal(signal.SIGTERM, interrupted)
        signal.signal(signal.SIGHUP, interrupted)
        (work / "producer-pid").write_text(str(pid))
        (work / "ready").touch()
        with (work / "host.bin").open("wb", buffering=0) as host, (work / "terminal.bin").open("wb", buffering=0) as terminal:
            deadline = time.monotonic() + 25
            holding = False
            prefix = b""
            while time.monotonic() < deadline:
                readers, _, _ = select.select([0] if holding else [master, 0], [], [], .05)
                for fd in readers:
                    try:
                        data = os.read(fd, 256 if hold_frame and fd == master else 65536)
                    except OSError as error:
                        if fd == master and error.errno == errno.EIO:
                            data = b""
                        else:
                            raise
                    if not data:
                        break
                    kind = "host" if fd == master else "terminal"
                    (host if fd == master else terminal).write(data)
                    events.append({"direction": kind, "offset": offsets[kind], "length": len(data),
                                   "host_offset": offsets["host"], "seconds": round(time.monotonic() - started, 6)})
                    offsets[kind] += len(data)
                    write_all(1 if fd == master else master, data)
                    if hold_frame and fd == master:
                        prefix += data
                        if b"\x1bP" in prefix:
                            holding = True
                            (work / "frame-held").touch()
                    if holding and fd == 0 and b"q" in data:
                        holding = hold_frame = False
                else:
                    continue
                break
            else:
                raise RuntimeError("producer exceeded 25-second recording budget")
        _, status = os.waitpid(pid, 0)
        pid = None
        (work / "events.json").write_text(json.dumps({"command": command, "cwd": directory,
            "term": "xterm", "rows": 20, "columns": 50, "drawable": [300, 260],
            "exit_code": os.waitstatus_to_exitcode(status), "events": events}, indent=2) + "\n")
        os.write(1, b"\x1b[?25l" + QUERY)
        (work / "checkpoint.reply.bin").write_bytes(read_until(0, b"R"))
        (work / "complete").touch()
        deadline = time.monotonic() + 20
        while not (work / "done").exists():
            if time.monotonic() > deadline:
                raise RuntimeError("controller did not release recorder")
            time.sleep(.02)
    finally:
        if pid:
            os.kill(pid, signal.SIGTERM)
            os.waitpid(pid, 0)
        termios.tcsetattr(0, termios.TCSANOW, original)


if __name__ == "__main__":
    record(sys.argv[1], sys.argv[2], sys.argv[3:])
