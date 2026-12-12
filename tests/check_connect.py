#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual SDL connection form against a disposable loopback sshd."""
import getpass
import json
import os
from pathlib import Path
import re
import shlex
import socket
import subprocess
import sys
import tempfile

from Xlib import X, XK, display, protocol
from Xlib.error import BadDrawable, BadMatch, BadWindow
from Xlib.ext import xtest

from check_sdl import native_rgb, png, settled_native, wait


def stop(process):
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=3)


def named_window(connection, title, *earlier):
    for window in connection.screen().root.query_tree().children:
        try:
            if (window.id not in earlier and window.get_attributes().map_state == X.IsViewable and
                    window.get_wm_name() == title and window.get_wm_protocols()):
                return window
        except BadWindow:
            continue
    return None


def painted_form(connection, *earlier):
    window = named_window(connection, 'sixel-desktop | Connect', *earlier)
    try:
        if window and native_rgb(window, 1, 1, connection) == bytes((17, 22, 27)):
            return window
    except (BadDrawable, BadMatch, BadWindow):
        pass
    return None


def press(connection, key, modifier=None):
    symbol = XK.string_to_keysym(key)
    if not symbol and len(key) == 1:
        symbol = ord(key)
    code, index = next((c, i) for c, i in connection.keysym_to_keycodes(symbol) if i in (0, 1))
    if index == 1:
        modifier = 'Shift_L'
    mod = connection.keysym_to_keycode(XK.string_to_keysym(modifier)) if modifier else None
    if mod:
        xtest.fake_input(connection, X.KeyPress, mod)
    xtest.fake_input(connection, X.KeyPress, code)
    xtest.fake_input(connection, X.KeyRelease, code)
    if mod:
        xtest.fake_input(connection, X.KeyRelease, mod)


def fill(connection, text):
    press(connection, 'a', 'Control_L')
    for char in text:
        press(connection, char)
    press(connection, 'Tab')


def close(connection, window):
    event = protocol.event.ClientMessage(
        window=window, client_type=connection.intern_atom('WM_PROTOCOLS'),
        data=(32, [connection.intern_atom('WM_DELETE_WINDOW'), X.CurrentTime, 0, 0, 0]))
    window.send_event(event, event_mask=0)
    connection.sync()


def click_connect(connection, window):
    geometry = window.get_geometry()
    xtest.fake_input(connection, X.MotionNotify, x=geometry.x + geometry.width - 80,
                     y=geometry.y + geometry.height - 44)
    xtest.fake_input(connection, X.ButtonPress, 1)
    xtest.fake_input(connection, X.ButtonRelease, 1)
    connection.sync()


def capture(connection, process, window, path):
    geometry = window.get_geometry()
    pixels = settled_native(window, geometry.width, geometry.height, connection, process, path.stem)
    png(path, geometry.width, geometry.height, pixels)
    return pixels


def main():
    client = Path(sys.argv[1]).resolve()
    evidence = Path(sys.argv[2]).resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='connect-', dir=evidence) as temp:
        root = Path(temp)
        keys = root / '.ssh'
        keys.mkdir()
        for key in ('id_ed25519', 'host', 'other-host'):
            subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(keys / key)], check=True)
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            port = listener.getsockname()[1]

        config = root / 'sshd_config'
        privileged = os.getenv('SIXEL_TEST_SSHD_SUDO') == '1'
        options = {
            'Port': port, 'ListenAddress': '127.0.0.1', 'HostKey': keys / 'host',
            'PidFile': root / 'pid', 'AuthorizedKeysFile': keys / 'id_ed25519.pub',
            'StrictModes': 'no', 'PasswordAuthentication': 'no', 'KbdInteractiveAuthentication': 'no',
            'AllowUsers': getpass.getuser(), 'PermitRootLogin': 'no',
            'UsePAM': 'yes' if privileged else 'no', 'Compression': 'yes', 'LogLevel': 'DEBUG1'
        }
        for option, variable in [('SshdSessionPath', 'SIXEL_TEST_SSHD_SESSION'), ('SshdAuthPath', 'SIXEL_TEST_SSHD_AUTH')]:
            if os.environ.get(variable):
                options[option] = os.environ[variable]
        known = keys / 'known_hosts'
        sshd_log = root / 'sshd.log'

        def start_sshd():
            config.write_text(''.join(f'{key} {value}\n' for key, value in options.items()))
            daemon = [os.environ.get('SIXEL_TEST_SSHD', '/usr/sbin/sshd'), '-D', '-e', '-f', config]
            if privileged:
                daemon = ['sudo', '-n', '--', *daemon]
            with sshd_log.open('ab') as log:
                return subprocess.Popen(daemon, stdout=log, stderr=log)

        def enroll(key):
            kind, public = (keys / f'{key}.pub').read_text().split()[:2]
            known.write_text(f'[127.0.0.1]:{port} {kind} {public}\n')

        def listening():
            try:
                with socket.create_connection(('127.0.0.1', port), timeout=.1):
                    return True
            except OSError:
                return False

        enroll('other-host')
        server = xvfb = app = connection = None
        try:
            server = start_sshd()
            wait(listening, server, 'loopback sshd', timeout=5)

            display_file = root / 'display'
            with display_file.open('wb') as fd, (root / 'xvfb.log').open('wb') as log:
                xvfb = subprocess.Popen(['Xvfb', '-displayfd', str(fd.fileno()), '-screen', '0', '1200x900x24',
                                         '-nolisten', 'tcp', '-ac'], pass_fds=[fd.fileno()], stdout=log, stderr=log)
            number = ':' + wait(lambda: display_file.read_text().strip(), xvfb, 'Xvfb')
            connection = display.Display(number)
            env = dict(os.environ, DISPLAY=number, SDL_VIDEODRIVER='x11', HOME=str(root))
            with (evidence / 'client.log').open('wb') as log:
                app = subprocess.Popen([client], env=env, stdout=log, stderr=log)

            form = wait(lambda: painted_form(connection), app, 'connection form')
            capture(connection, app, form, evidence / 'connection-form.png')
            form.configure(width=550, height=516)
            connection.sync()
            wait(lambda: form.get_geometry().width == 550, app, 'minimum-width form')
            capture(connection, app, form, evidence / 'connection-form-compact.png')
            form.set_input_focus(X.RevertToParent, X.CurrentTime)
            press(connection, 'Return')  # Empty host shows a local validation error.
            connection.sync()
            geometry = form.get_geometry()
            wait(lambda: bytes((255, 170, 155)) in native_rgb(form, geometry.width, geometry.height, connection),
                 app, 'required-field validation')
            marker = root / 'executed'
            for value in ('127.0.0.1', getpass.getuser(), str(port), '~/.ssh/id_ed25519', '~/.ssh/known_hosts',
                          f"printf 'GUI OUTPUT'; touch {shlex.quote(str(marker))}; exit 7"):
                fill(connection, value)
            press(connection, 'Return')
            connection.sync()

            rejected = wait(lambda: painted_form(connection, form.id), app, 'host-key rejection', timeout=20)
            rejected.set_input_focus(X.RevertToParent, X.CurrentTime)
            capture(connection, app, rejected, evidence / 'connection-refused.png')
            assert not marker.exists()
            assert 'Accepted publickey' not in sshd_log.read_text()

            enroll('host')
            log_offset = sshd_log.stat().st_size
            click_connect(connection, rejected)
            result = wait(lambda: named_window(connection, 'Command finished with exit status 7.'), app, 'remote command outcome')
            assert marker.is_file()
            negotiation = sshd_log.read_bytes()[log_offset:]
            for direction in (b'client->server', b'server->client'):
                assert re.search(rb'kex: ' + direction + rb' cipher: .* compression: zlib@openssh\.com\b',
                                 negotiation), f'GUI did not negotiate compression for {direction.decode()}'
            capture(connection, app, result, evidence / 'command-output.png')
            close(connection, result)

            returned = wait(lambda: painted_form(connection, form.id, rejected.id, result.id), app, 'return to connection form')
            capture(connection, app, returned, evidence / 'connection-returned.png')
            assert app.poll() is None
            close(connection, returned)
            assert app.wait(timeout=5) == 0

            recorded = root / 'command.vt'
            report = root / 'session.json'
            command = [client, f'{getpass.getuser()}@127.0.0.1', '--identity', str(keys / 'id_ed25519'),
                       '--known-hosts', str(known), '--port', str(port), '--record-host', str(recorded),
                       '--session-report', str(report), '--command', "printf 'DIRECT OUTPUT'; exit 11"]

            def check_cli(expected, *flags):
                direct = subprocess.run([*command, *flags], env=env, capture_output=True, timeout=7)
                assert direct.returncode == 11 and b'DIRECT OUTPUT' in recorded.read_bytes(), direct
                negotiated = json.loads(report.read_text())
                methods = (negotiated['compression_inbound'], negotiated['compression_outbound'])
                assert methods == (expected, expected), methods

            check_cli('zlib@openssh.com')
            check_cli('none', '--no-compress')
            stop(server)
            options['Compression'] = 'no'
            server = start_sshd()
            wait(listening, server, 'loopback sshd without compression', timeout=5)
            check_cli('none')
            print('Connection form and CLI: default compression, CLI opt-out, and server fallback passed')
        finally:
            stop(app)
            if connection:
                connection.close()
            stop(xvfb)
            stop(server)


if __name__ == '__main__':
    main()
