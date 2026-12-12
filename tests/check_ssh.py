#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Owned loopback OpenSSH test, with disposable credentials and no user config."""
import argparse
import getpass
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time


def run(args, **kwargs):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20, **kwargs)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('probe')
    parser.add_argument('fixtures')
    parser.add_argument('evidence')
    parser.add_argument('--sshd', default=os.environ.get('SIXEL_TEST_SSHD', '/usr/sbin/sshd'))
    parser.add_argument('--session', default=os.environ.get('SIXEL_TEST_SSHD_SESSION'))
    parser.add_argument('--auth', default=os.environ.get('SIXEL_TEST_SSHD_AUTH'))
    parser.add_argument('--short-io')
    args = parser.parse_args()
    evidence = Path(args.evidence).resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    results = []
    # Keys never leave this private temporary directory; finally removes it.
    with tempfile.TemporaryDirectory(prefix='ssh-', dir=evidence) as temporary:
        root = Path(temporary)
        for name in ('host', 'identity', 'wrong'):
            run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(root / name)])
        authorized = root / 'authorized'
        authorized.write_bytes((root / 'identity.pub').read_bytes())
        fixture = Path(args.fixtures).resolve() / 'producers/still-caption/host.bin'
        server = root / 'server.py'
        server.write_text('''import os, termios, tty, fcntl, struct, time, subprocess
tty.setraw(0)
def size(): return struct.unpack("HHHH",fcntl.ioctl(0,termios.TIOCGWINSZ,b"\\0"*8))
def emit(b): os.write(1,b)
def take(n):
 b=b""
 while len(b)<n:
  x=os.read(0,min(17,n-len(b)))
  if not x: raise RuntimeError("EOF")
  b+=x
 return b
emit(b"SHELL\\n")
subprocess.run(['/bin/sh','-c','IFS= read -r line; printf "ECHO:%s\\n" "$line"'], check=True)
emit(("SIZE %d %d %d %d\\n" % size()).encode())
assert take(7)==b"RESIZE\\n"
deadline=time.monotonic()+3
while size()!=(51,101,707,663):
 assert time.monotonic()<deadline
 time.sleep(.001)
emit(("RESIZED %d %d %d %d\\n" % size()).encode())
for b in b"\\x1b[14t\\x1b[16t\\x1b[?1003h\\x1b[?1016h":
 emit(bytes([b]));time.sleep(.001)
expected=b"\\x1b[4;663;707t\\x1b[6;13;7t"
assert take(len(expected))==expected
for b in open(FIXTURE,"rb").read(): emit(bytes([b]))
assert take(8)==b"\\x1b[?63;4c"
emit(b"\\nMOUSE\\n")
assert take(11)==b"\\x1b[<0;25;37M"
emit(b"BULK\\n")
expected=bytes(ord('a')+i%26 for i in range(131072))
assert take(len(expected))==expected
emit(b"BULK_OK\\n")
deadline=time.monotonic()+3
while size()!=(52,102,714,676):
 assert time.monotonic()<deadline
 time.sleep(.001)
emit(b"RESIZED_BUSY\\n")
emit(b"\\x1bPq#1!100~") # Disconnect during an unfinished frame.
'''.replace('FIXTURE', repr(str(fixture))))
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            port = listener.getsockname()[1]
        config = root / 'sshd_config'
        config.write_text(f'''Port {port}
ListenAddress 127.0.0.1
HostKey {root / 'host'}
PidFile {root / 'pid'}
AuthorizedKeysFile {authorized}
StrictModes no
PasswordAuthentication no
KbdInteractiveAuthentication no
UsePAM no
Compression yes
LogLevel VERBOSE
ForceCommand /usr/bin/python3 {server}
''')
        if args.session:
            with config.open('a') as stream:
                stream.write(f'SshdSessionPath {args.session}\n')
        if args.auth:
            with config.open('a') as stream:
                stream.write(f'SshdAuthPath {args.auth}\n')
        public = (root / 'host.pub').read_text().split()
        wrong = (root / 'wrong.pub').read_text().split()
        log = open(root / 'sshd.log', 'wb')
        process = subprocess.Popen([args.sshd, '-D', '-e', '-f', str(config)], stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 4
            while True:
                if process.poll() is not None:
                    raise RuntimeError('sshd startup failed: ' + (root / 'sshd.log').read_text())
                try:
                    with socket.create_connection(('127.0.0.1', port), timeout=.1):
                        break
                except OSError:
                    if time.monotonic() > deadline:
                        raise
                    time.sleep(.02)
            cases = [('known', f'[127.0.0.1]:{port}', public, 0, True),
                     ('known-hostname', f'[localhost]:{port}', public, 0, True),
                     ('known-hashed', f'[127.0.0.1]:{port}', public, 0, True),
                     ('compressed', f'[127.0.0.1]:{port}', public, 1, True),
                     ('mismatch', f'[127.0.0.1]:{port}', wrong, 0, False),
                     ('generic-host', '127.0.0.1', public, 0, False),
                     ('wrong-port', f'[127.0.0.1]:{port+1}', public, 0, False)]
            if args.short_io:
                cases.append(('short-io', f'[127.0.0.1]:{port}', public, 0, True))
            for name, host, key, compression, accept in cases:
                known = root / 'known_hosts'
                known.write_text(f'{host} {key[0]} {key[1]}\n')
                if name == 'known-hashed':
                    run(['ssh-keygen', '-H', '-f', str(known)])
                # A missing identity for rejection cases proves host verification
                # wins over authentication even before the credential is read.
                identity = root / ('identity' if accept else 'absent-identity')
                capture = evidence / (name + '.vt')
                target = 'localhost' if name == 'known-hostname' else '127.0.0.1'
                env = dict(os.environ)
                if name == 'short-io':
                    env['LD_PRELOAD'] = args.short_io
                completed = subprocess.run([args.probe, target, getpass.getuser(), str(port), str(identity), str(known), str(compression), str(capture)], capture_output=True, timeout=20, env=env)
                stdout, stderr = completed.stdout.decode(), completed.stderr.decode()
                if accept:
                    assert completed.returncode == 0, stderr + '\n' + '\n'.join(line for line in (root / 'sshd.log').read_text().splitlines() if 'key' not in line.lower())
                    assert 'geometry=1 resize=1 mouse=1 bulk=1 echo=1' in stdout, stdout
                    assert 'offline_match=1' in stdout and 'short_writes=0' not in stdout, stdout
                    assert 'resize_busy=1' in stdout, stdout
                    if name == 'short-io':
                        assert 'write_eagain=0' not in stdout, stdout
                    assert b'BULK_OK' in capture.read_bytes(), capture.read_bytes()[-200:]
                    if compression:
                        assert 'outbound=zlib' in stdout and 'inbound=zlib' in stdout, stdout
                    else:
                        assert 'outbound=none inbound=none' in stdout, stdout
                else:
                    assert completed.returncode != 0 and 'before authentication' in stderr, stderr
                results.append(dict(case=name, passed=True, exit=completed.returncode, stdout=stdout, stderr=stderr))
        finally:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill();process.wait(timeout=3)
            log.close()
    # No host/public/private key files or sshd logs are retained.
    (evidence / 'report.json').write_text(json.dumps(dict(passed=len(results), failed=0, skipped=0, cases=results, credentials_removed=True), indent=2))
    print(f'SSH integration: {len(results)} passed, 0 failed, 0 skipped; credentials removed')


if __name__ == '__main__':
    main()
