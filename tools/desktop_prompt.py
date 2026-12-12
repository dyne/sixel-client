#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""An ordinary xterm child that exposes input and cursor-blink checkpoints."""
import json
import select
import sys
from pathlib import Path

prefix = Path(sys.argv[1])
print('\033[?12h\033[?25hremote xterm ready\r\ninput> ', end='', flush=True)
hidden = False
while True:
    if not hidden and Path(str(prefix) + '.hide').exists():
        print('\033[?25l', end='', flush=True);hidden = True
    if select.select([sys.stdin], [], [], .05)[0]:
        line = sys.stdin.readline()
        if not line:break
        Path(str(prefix) + '.input.json').write_text(json.dumps(dict(input=line.rstrip('\n'))))
        print('remote received: ' + line.rstrip('\n') + '\r\ninput> ', end='', flush=True)
