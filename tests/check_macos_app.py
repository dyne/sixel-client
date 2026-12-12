# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the relocated desktop executable, its font, and its SSH socket."""
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


def main():
    client = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        replay, replies = root / "host.bin", root / "replies.bin"
        replay.write_bytes(b"Retina\x1b[6n")
        with subprocess.Popen([client, "--replay", replay, "--replies", replies], cwd=root) as app:
            try:
                deadline = time.monotonic() + 15
                while not (replies.exists() and b"\x1b[1;7R" in replies.read_bytes()):
                    if app.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError("The installed app did not open the replay and answer DSR")
                    time.sleep(.05)
            finally:
                app.kill()

        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen(1)
            listener.settimeout(15)
            args = [client, "test@127.0.0.1", "--port", str(listener.getsockname()[1]),
                    "--identity", root / "unused", "--known-hosts", root / "unused"]
            with subprocess.Popen(args, cwd=root) as app:
                try:
                    peer, _ = listener.accept()
                    with peer:
                        peer.settimeout(10)
                        with peer.makefile("rb") as stream:
                            assert stream.readline(256).startswith(b"SSH-2.0-")
                    # The peer stopped at the banner. Failure should reach the
                    # ordinary SSH error path instead of terminating on SIGPIPE.
                    assert app.wait(timeout=15) == 1
                finally:
                    if app.poll() is None:
                        app.kill()


if __name__ == "__main__":
    main()
