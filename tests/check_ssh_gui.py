#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Native close and resize while an owned loopback peer stalls SSH handshake."""
import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import time
from Xlib import display, X, protocol
from check_sdl import wait, native_rgb, png, terminal_windows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('client', type=Path)
    parser.add_argument('evidence', type=Path)
    args = parser.parse_args()
    args.evidence.mkdir(parents=True, exist_ok=True)
    number = args.evidence / 'display'
    with number.open('wb') as fd, (args.evidence / 'xvfb.log').open('wb') as log:
        server = subprocess.Popen(['Xvfb', '-displayfd', str(fd.fileno()), '-screen', '0', '1000x800x24', '-nolisten', 'tcp', '-ac'], pass_fds=[fd.fileno()], stdout=log, stderr=log)
    connection = client = peer = None
    try:
        connection = display.Display(':' + wait(lambda: number.read_text().strip(), server, 'Xvfb'))
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0));listener.listen(1);listener.settimeout(4)
            env = dict(os.environ, DISPLAY=':' + number.read_text().strip(), SDL_VIDEODRIVER='x11')
            command = [str(args.client.resolve()), 'test@127.0.0.1', '--port', str(listener.getsockname()[1]), '--identity', str(args.evidence / 'never-read-key'), '--known-hosts', str(args.evidence / 'never-read-hosts')]
            with (args.evidence / 'client.log').open('wb') as log:
                client = subprocess.Popen(command, env=env, stdout=log, stderr=log)
            peer, _ = listener.accept()
            peer.settimeout(4)
            assert peer.recv(1024).startswith(b'SSH-2.0-'), 'Handshake precondition absent'
            window = wait(lambda: next(iter(terminal_windows(connection)), None), client, 'window')
            window.configure(width=640, height=480);connection.sync()
            wait(lambda: window.get_geometry().width == 640, client, 'native resize')
            window.clear_area(exposures=True);connection.sync();time.sleep(.1)
            assert client.poll() is None
            rgb = native_rgb(window, 640, 480, connection)
            assert any(rgb), 'No rendered cursor during stalled handshake'
            png(args.evidence / 'handshake.png', 640, 480, rgb)
            close = protocol.event.ClientMessage(window=window, client_type=connection.intern_atom('WM_PROTOCOLS'), data=(32, [connection.intern_atom('WM_DELETE_WINDOW'), X.CurrentTime, 0, 0, 0]))
            began = time.monotonic();window.send_event(close, event_mask=0);connection.sync()
            assert client.wait(timeout=2) == 0
            elapsed = time.monotonic() - began
            assert elapsed < 1, elapsed
            (args.evidence / 'report.json').write_text(json.dumps(dict(passed=3, failed=0, skipped=0, close_seconds=elapsed, checks=['handshake-held-native-resize', 'handshake-held-expose', 'handshake-held-native-close'], processes_reaped=True), indent=2))
            print('SSH GUI: 3 passed, 0 failed, 0 skipped')
    finally:
        if peer:peer.close()
        if client and client.poll() is None:client.terminate();client.wait(timeout=3)
        if connection:connection.close()
        server.terminate();server.wait(timeout=3)


if __name__ == '__main__':
    main()
