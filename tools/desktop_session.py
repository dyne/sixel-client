#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Remote side of the opt-in owned Linux desktop acceptance harness."""
import fcntl
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import termios
import time


def main():
    config = json.loads(Path(sys.argv[1]).read_text())
    out = Path(config['output'])
    assets = out / 'server-assets'
    os.chdir(assets)
    os.environ.update(TERM='xterm', LC_ALL='C.UTF-8', TZ='UTC', LD_LIBRARY_PATH=config['producer_libraries'])
    signal.signal(signal.SIGINT, lambda *args: None)
    def state(name, **values):
        values.update(state=name, seconds=time.monotonic())
        temporary = out / 'state.tmp'
        temporary.write_text(json.dumps(values));temporary.replace(out / 'state.json')
    def shell(label, expected):
        line = input(label + '$ ')
        assert line == expected, repr(line)
        subprocess.run(['/bin/sh', '-c', 'printf "SHELL_INPUT:%s\\n" "$1"', 'sh', line], check=True)
        (out / (label + '-input.json')).write_text(json.dumps(dict(received=line)))
    subprocess.run([config['si'], 'earth.jpg'], check=True)
    print('\033[?25l',end='',flush=True)
    state('photo-ready')
    shell('photo', 'photo-ok')
    state('gallery-starting')
    with (out / 'selection.txt').open('wb') as selection:
        subprocess.run([config['si'], '-i', 'gallery'], stdout=selection, check=True)
    state('gallery-finished', selection=(out / 'selection.txt').read_text())
    shell('gallery', 'desktop')
    for phase in (1, 2):
        if phase == 2:
            state('resize-ready')
            shell('resize', 'restart')
        size = struct.unpack('HHHH', fcntl.ioctl(0, termios.TIOCGWINSZ, b'\0' * 8))
        (out / f'pty-{phase}.json').write_text(json.dumps(dict(rows=size[0], columns=size[1], width=size[2], height=size[3])))
        name = ':' + str(config['display'] + phase)
        env = dict(os.environ, DISPLAY=name, XAUTHORITY=config['authority'], WMAKER_USER_ROOT=config['preferences'])
        display_path = out / f'display-{phase}'
        xsixel = wm = terminal = None
        try:
            with display_path.open('wb') as ready, (out / f'xsixel-{phase}.log').open('wb') as log:
                xsixel = subprocess.Popen([config['xsixel'], name, '-auth', config['authority'], '-nolisten', 'tcp', '-colors', 'fixed', '-extension', 'RANDR', '-displayfd', str(ready.fileno())], stdin=0, stdout=1, stderr=log, pass_fds=[ready.fileno()], env=env)
            deadline = time.monotonic() + 10
            while not display_path.read_text().strip():
                assert xsixel.poll() is None and time.monotonic() < deadline
                time.sleep(.01)
            with (out / f'wmaker-{phase}.log').open('wb') as log:
                wm = subprocess.Popen([config['wmaker'], '--dont-restore', '--no-autolaunch', '--static'], stdin=subprocess.DEVNULL, stdout=log, stderr=log, env=env)
            with (out / f'xterm-{phase}.log').open('wb') as log:
                terminal = subprocess.Popen([config['xterm'], '-title', 'SSH Window Maker acceptance', '-geometry', '40x12+60+70', '-fn', 'fixed', '-bc', '-xrm', '*cursorOnTime: 300', '-xrm', '*cursorOffTime: 300', '-e', '/usr/bin/python3', '-u', config['prompt'], str(out / f'prompt-{phase}')], stdin=subprocess.DEVNULL, stdout=log, stderr=log, env=env)
            state(f'desktop-{phase}', display=name)
            xsixel.wait(timeout=100)
        finally:
            for process in (terminal, wm, xsixel):
                if process and process.poll() is None:
                    process.terminate()
                    try:process.wait(timeout=3)
                    except subprocess.TimeoutExpired:process.kill();process.wait(timeout=3)
        state(f'desktop-{phase}-finished')
    shell('return', 'terminal-ok')
    state('complete')
    # Keep the actual client available for a final native close and report.
    deadline = time.monotonic() + 10
    while not (out / 'release').exists() and time.monotonic() < deadline:
        time.sleep(.02)


if __name__ == '__main__':
    main()
