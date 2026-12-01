#!/usr/bin/env python3
"""Verify the bundled Xsixel through OpenSSH, SCP, and the SDL terminal."""
import getpass
import os
from contextlib import suppress
from pathlib import Path
import re
import shlex
import socket
import stat
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

from Xlib import X, display, ext
from Xlib.error import ConnectionClosedError, DisplayConnectionError
from Xlib.ext import xtest

from check_connect import close, fill, named_window, painted_form, press, stop
from check_sdl import native_rgb, png, terminal_windows, wait


def listening(port):
    try:
        with socket.create_connection(('127.0.0.1', port), timeout=.1):
            return True
    except OSError:
        return False


def server_config(root, port, remote_home):
    wrapper = root / 'remote.sh'
    wrapper.write_text(
        f'export HOME={shlex.quote(str(remote_home))}\n'
        'printf "command: %s\\n" "$SSH_ORIGINAL_COMMAND" >> '
        + shlex.quote(str(root / 'commands.log'))
        + '\nexec /bin/sh -c "$SSH_ORIGINAL_COMMAND"\n'
    )
    options = {
        'Port': port, 'ListenAddress': '127.0.0.1', 'HostKey': root / 'host',
        'PidFile': root / 'pid', 'AuthorizedKeysFile': root / 'identity.pub',
        'StrictModes': 'no', 'PasswordAuthentication': 'no', 'KbdInteractiveAuthentication': 'no',
        'UsePAM': 'no', 'ForceCommand': f'/bin/sh {shlex.quote(str(wrapper))}'
    }
    for option, variable in [('SshdSessionPath', 'SIXEL_TEST_SSHD_SESSION'),
                             ('SshdAuthPath', 'SIXEL_TEST_SSHD_AUTH')]:
        if os.environ.get(variable):
            options[option] = os.environ[variable]
    for key in ('PATH', 'LD_LIBRARY_PATH'):
        value = os.getenv('SIXEL_TEST_XSIXEL_' + key)
        if value:
            options.setdefault('SetEnv', '')
            options['SetEnv'] += f' "{key}={value}"'
    config = root / 'sshd_config'
    config.write_text(''.join(f'{key} {value}\n' for key, value in options.items()))
    return config


def main():
    client, payload, evidence = [Path(arg).resolve() for arg in sys.argv[1:]]
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='xsixel-', dir=evidence) as temp:
        root = Path(temp)
        for key in ('host', 'other-host', 'identity'):
            subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', root / key], check=True)
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            port = listener.getsockname()[1]
        remote_home = root / "remote user's home"
        remote_home.mkdir()
        install_dir = remote_home / '.local/lib/xsixel'
        installed = install_dir / 'Xsixel'
        expected = payload.read_bytes()
        config = server_config(root, port, remote_home)
        known = root / 'known_hosts'
        record = evidence / 'host.bin'
        replies = evidence / 'terminal.bin'

        def enroll(key):
            public = (root / f'{key}.pub').read_text().split()[:2]
            known.write_text(f'[127.0.0.1]:{port} {" ".join(public)}\n')

        command = [client, f'{getpass.getuser()}@127.0.0.1', '--port', str(port),
                   '--identity', root / 'identity', '--known-hosts', known, '--xsixel',
                   '--record-host', record, '--replies', replies, '--size', '840x624']
        sshd = xvfb = app = gui = local = remote = None
        try:
            with (evidence / 'sshd.log').open('wb') as log:
                sshd = subprocess.Popen([os.environ.get('SIXEL_TEST_SSHD', '/usr/sbin/sshd'),
                                         '-D', '-e', '-f', config], stdout=log, stderr=log)
            wait(lambda: listening(port), sshd, 'OpenSSH listener', timeout=5)

            number = root / 'local-display'
            with number.open('wb') as fd, (evidence / 'xvfb.log').open('wb') as log:
                xvfb = subprocess.Popen(['Xvfb', '-displayfd', str(fd.fileno()), '-screen', '0',
                                         '1200x900x24', '-nolisten', 'tcp', '-ac'],
                                        pass_fds=[fd.fileno()], stdout=log, stderr=log)
            local_display = ':' + wait(lambda: number.read_text().strip(), xvfb, 'Xvfb')
            local = display.Display(local_display)
            # python-xlib shares this dictionary unless copied. The servers use different opcodes.
            local.display.extension_major_opcodes = dict(local.display.extension_major_opcodes)
            env = dict(os.environ, SDL_VIDEODRIVER='x11', DISPLAY=local_display)

            enroll('other-host')
            denied = subprocess.run(command, env=env, capture_output=True, timeout=10)
            assert denied.returncode and b'key verification refused' in denied.stderr, denied.stderr
            commands = root / 'commands.log'
            assert not commands.exists(), 'Xsixel setup ran before host verification'
            assert not install_dir.exists()

            enroll('host')
            with (evidence / 'client.log').open('wb') as log:
                app = subprocess.Popen(command, env=env, stdout=log, stderr=log)

            def uploaded_directory():
                if commands.exists():
                    # The SSH server logged the SCP destination. Do not select unrelated /tmp files.
                    match = re.search(r'(?m)^command: scp .*?(/tmp/sixel-client\.[A-Za-z0-9]{10})/upload/Xsixel',
                                      commands.read_text())
                    if match:
                        return Path(match[1])

            directory = wait(uploaded_directory, app, 'SCP command')
            display_file = directory / 'display'
            number = wait(lambda: display_file.read_text().strip() if display_file.is_file() else '',
                          app, 'remote Xsixel display')
            remote_display = ':' + number
            staging = (directory / 'upload').resolve()
            assert staging.parent == install_dir
            assert installed.read_bytes() == expected, 'SCP bytes changed'
            assert (staging / 'session-Xsixel').samefile(installed)
            assert stat.S_IMODE(install_dir.stat().st_mode) == 0o700
            assert stat.S_IMODE(staging.stat().st_mode) == 0o700
            assert stat.S_IMODE(directory.stat().st_mode) == 0o700
            assert stat.S_IMODE(installed.stat().st_mode) == 0o700
            assert stat.S_IMODE((directory / 'authority').stat().st_mode) == 0o600
            original_inode = installed.stat().st_ino

            # The display must reject a local X11 client without the session cookie.
            auth = os.environ.get('XAUTHORITY')
            try:
                os.environ['XAUTHORITY'] = str(root / 'absent')
                try:
                    display.Display(remote_display).close()
                except DisplayConnectionError:
                    pass
                else:
                    raise AssertionError('Unauthenticated X11 access succeeded')
                os.environ['XAUTHORITY'] = str(directory / 'authority')

                def authenticated_display():
                    try:
                        # python-xlib can misregister RANDR events on XLibre; this probe uses core X11.
                        extensions = [entry for entry in ext.__extensions__ if entry[0] != 'RANDR']
                        with patch.object(ext, '__extensions__', extensions):
                            return display.Display(remote_display)
                    except DisplayConnectionError:
                        return None

                remote = wait(authenticated_display, app, 'authorized remote display')
            finally:
                if auth is None:
                    del os.environ['XAUTHORITY']
                else:
                    os.environ['XAUTHORITY'] = auth

            remote_root = remote.screen().root
            xterm = wait(lambda: next((window for window in remote_root.query_tree().children
                                       if window.get_wm_class() == ('xterm', 'XTerm') and
                                       window.get_attributes().map_state == X.IsViewable), None),
                         app, 'remote xterm')
            def rendered_stream():
                data = record.read_bytes().partition(b'\x1b[?1003h')[2]
                return re.search(rb'\x1bP[0-9;]*q[^\x1b]*\x1b\\', data)

            wait(rendered_stream, app, 'complete SIXEL frame')
            window = wait(lambda: next(iter(terminal_windows(local)), None), app, 'native SDL terminal')
            geometry = window.get_geometry()
            png(evidence / 'session.png', geometry.width, geometry.height,
                native_rgb(window, geometry.width, geometry.height, local))
            window.set_input_focus(X.RevertToParent, X.CurrentTime)
            local.sync()
            target = remote_root.translate_coords(xterm, 35, 40)
            position = local.screen().root.translate_coords(window, target.x, target.y)
            xtest.fake_input(local, X.MotionNotify, x=position.x, y=position.y)
            xtest.fake_input(local, X.ButtonPress, detail=1)
            xtest.fake_input(local, X.ButtonRelease, detail=1)
            local.sync()

            def pointer_inside_xterm():
                pointer = remote_root.query_pointer()
                return abs(pointer.root_x - target.x) <= 1 and abs(pointer.root_y - target.y) <= 1

            wait(pointer_inside_xterm, app, 'mouse position through SIXEL terminal', timeout=4)
            for key in ('e', 'x', 'i', 't', 'Return'):
                press(local, key)
                local.sync()
                time.sleep(.02)
            assert app.wait(timeout=10) == 0, (evidence / 'client.log').read_text()
            assert b'exit\r' in replies.read_bytes()
            assert not directory.exists(), 'Remote session directory survived session exit'
            assert not staging.exists(), 'Remote upload staging survived session exit'
            assert installed.read_bytes() == expected, 'Installed binary did not persist'
            commands.rename(root / 'cli-commands.log')

            with (evidence / 'gui.log').open('wb') as log:
                gui = subprocess.Popen([client], env=env, stdout=log, stderr=log)
            form = wait(lambda: painted_form(local), gui, 'connection form')
            form.set_input_focus(X.RevertToParent, X.CurrentTime)
            for value in ('127.0.0.1', getpass.getuser(), str(port), str(root / 'identity'), str(known)):
                fill(local, value)
            press(local, 'Tab')  # From the command field to the Xsixel option.
            press(local, 'space')
            press(local, 'Return')
            local.sync()
            gui_terminal = wait(lambda: named_window(local, f'sixel-client | Xsixel | {getpass.getuser()}@127.0.0.1'),
                                gui, 'GUI Xsixel session')
            gui_directory = wait(uploaded_directory, gui, 'GUI SCP command')
            assert gui_directory != directory
            gui_display = gui_directory / 'display'
            wait(lambda: gui_display.read_text().strip() if gui_display.is_file() else '',
                 gui, 'GUI Xsixel display')
            gui_staging = (gui_directory / 'upload').resolve()
            assert installed.stat().st_ino != original_inode, 'Second upload did not replace the first'
            assert (gui_staging / 'session-Xsixel').samefile(installed)
            close(local, gui_terminal)
            returned = wait(lambda: painted_form(local, form.id, gui_terminal.id), gui, 'return to connection form')
            wait(lambda: not gui_directory.exists(), gui, 'remote cleanup after closing the terminal')
            wait(lambda: not gui_staging.exists(), gui, 'upload staging cleanup after closing the terminal')
            assert installed.read_bytes() == expected
            close(local, returned)
            assert gui.wait(timeout=5) == 0
            print('Xsixel: verified host check, exact SCP payload, private X11 display, SIXEL, input, and CLI and GUI cleanup')
        finally:
            if (root / 'cli-commands.log').exists():
                (evidence / 'cli-commands.log').write_bytes((root / 'cli-commands.log').read_bytes())
            if (root / 'commands.log').exists():
                (evidence / 'commands.log').write_bytes((root / 'commands.log').read_bytes())
            if local and app and app.poll() is None:
                windows = terminal_windows(local)
                if windows:
                    close(local, next(iter(windows)))
            stop(app)
            stop(gui)
            if remote:
                with suppress(ConnectionClosedError):
                    remote.close()
            if local:
                local.close()
            stop(xvfb)
            stop(sshd)


if __name__ == '__main__':
    main()
