#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the bundled Xsixel through OpenSSH, SCP, and the SDL terminal."""
import getpass
import os
from contextlib import suppress
from pathlib import Path
import re
import shlex
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

from Xlib import X, display, ext
from Xlib.error import BadWindow, ConnectionClosedError, DisplayConnectionError
from Xlib.ext import xtest

from check_connect import close, fill, named_window, painted_form, press, stop
from check_sdl import native_rgb, png, terminal_windows, wait


def listening(port):
    try:
        with socket.create_connection(('127.0.0.1', port), timeout=.1):
            return True
    except OSError:
        return False


def server_config(root, port, remote_home, privileged):
    wrapper = root / 'remote.sh'
    tools = root / 'bin'
    tools.mkdir()
    search_path = os.environ.get('SIXEL_TEST_XSIXEL_PATH', os.defpath)
    assert shutil.which('xmessage', path=search_path), 'xmessage is required for the Xsixel integration test'
    sdk = os.getenv('SIXEL_TEST_XSIXEL_WMAKER_SDK')
    preferences = root / 'preferences'
    if sdk:
        sdk = Path(sdk).resolve()
        wmaker = sdk / 'usr/libexec/WindowMaker/wmaker'
        shutil.copytree(sdk / 'etc/GNUstep/Defaults', preferences / 'Defaults')
        shutil.copytree(sdk / 'usr/share/WindowMaker', preferences / 'Library/WindowMaker', symlinks=True)
    else:
        wmaker = shutil.which('wmaker', path=search_path)
    (preferences / 'Defaults').mkdir(parents=True, exist_ok=True)
    (preferences / 'Defaults/WMRootMenu').write_text(
        '("Applications", ("Terminal", SHORTCUT, "Control+F9", EXEC, "xterm -fn fixed"), '
        '("Exit", SHORTCUT, "Control+F10", EXIT, QUICK))\n')
    assert wmaker, 'Window Maker is required for the Xsixel integration test'
    (tools / 'wmaker').write_text(
        '#!/bin/sh\nprintf "wmaker stderr fixture\\n" >&2\n'
        f'exec {shlex.quote(str(wmaker))} "$@"\n')
    (tools / 'wmaker-test').write_text(
        '#!/bin/sh\nprintf "custom window manager fixture\\n" >&2\n'
        f'exec {shlex.quote(str(wmaker))} --dont-restore --no-autolaunch --static\n')
    (tools / 'uname').write_text(
        '#!/bin/sh\n'
        f'if [ "$1" = -m ] && [ -f {shlex.quote(str(root / "machine"))} ]; then\n'
        f'  exec cat {shlex.quote(str(root / "machine"))}\n'
        'fi\nexec /usr/bin/uname "$@"\n')
    for tool in tools.iterdir():
        tool.chmod(0o700)

    wrapper.write_text(
        f'export HOME={shlex.quote(str(remote_home))}\n'
        f'export WMAKER_USER_ROOT={shlex.quote(str(preferences))}\n'
        'printf "command: %s\\n" "$SSH_ORIGINAL_COMMAND" >> '
        + shlex.quote(str(root / 'commands.log'))
        + '\nif [ -n "${SSH_TTY:-}" ]; then\n'
        + f'  [ ! -f {shlex.quote(str(root / "capture-upload"))} ] || exit 91\n'
        + f'  [ ! -f {shlex.quote(str(root / "bad-term"))} ] || export TERM=sixel-test-absent\n'
        + f'elif [ -f {shlex.quote(str(root / "capture-upload"))} ]; then\n'
        + '  case "$SSH_ORIGINAL_COMMAND" in\n'
        + '    scp\\ -t*) /bin/sh -c "$SSH_ORIGINAL_COMMAND" &&\n'
        + '        cp "$HOME"/.local/lib/sixel-desktop/.upload.*/Xsixel '
        + shlex.quote(str(root / 'uploaded'))
        + '\n        exit $?;;\n'
        + '  esac\nfi\nexec /bin/sh -c "$SSH_ORIGINAL_COMMAND"\n'
    )
    options = {
        'Port': port, 'ListenAddress': '127.0.0.1', 'HostKey': root / 'host',
        'PidFile': root / 'pid', 'AuthorizedKeysFile': root / 'identity.pub',
        'StrictModes': 'no', 'PasswordAuthentication': 'no', 'KbdInteractiveAuthentication': 'no',
        'UsePAM': 'yes' if privileged else 'no', 'PermitRootLogin': 'no',
        'AllowUsers': getpass.getuser(), 'ForceCommand': f'/bin/sh {shlex.quote(str(wrapper))}'
    }
    for option, variable in [('SshdSessionPath', 'SIXEL_TEST_SSHD_SESSION'),
                             ('SshdAuthPath', 'SIXEL_TEST_SSHD_AUTH')]:
        if os.environ.get(variable):
            options[option] = os.environ[variable]
    options['SetEnv'] = f'"PATH={tools}:{search_path}"'
    if libraries := os.getenv('SIXEL_TEST_XSIXEL_LD_LIBRARY_PATH'):
        options['SetEnv'] += f' "LD_LIBRARY_PATH={libraries}"'
    config = root / 'sshd_config'
    config.write_text(''.join(f'{key} {value}\n' for key, value in options.items()))
    return config


def main(workload=None):
    client, payload, evidence = [Path(arg).resolve() for arg in sys.argv[1:4]]
    alternate = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 else None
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
        install_dir = remote_home / '.local/lib/sixel-desktop'
        installed = install_dir / 'Xsixel'
        expected = payload.read_bytes()
        privileged = os.getenv('SIXEL_TEST_SSHD_SUDO') == '1'
        config = server_config(root, port, remote_home, privileged)
        daemon_port = port
        known = root / 'known_hosts'
        record = evidence / 'host.bin'
        replies = evidence / 'terminal.bin'
        diagnostics = evidence / 'remote-stderr.log'
        diagnostics.unlink(missing_ok=True)

        def enroll(key):
            public = (root / f'{key}.pub').read_text().split()[:2]
            known.write_text(f'[127.0.0.1]:{port} {" ".join(public)}\n')

        command = [client, f'{getpass.getuser()}@127.0.0.1', '--port', str(port),
                   '--identity', root / 'identity', '--known-hosts', known, '--xsixel',
                   '--record-host', record, '--replies', replies, '--size', '800x600',
                   '--xsixel-log', diagnostics]
        sshd = xvfb = app = gui = local = remote = None
        try:
            if workload:
                port = workload.connect(port)
                command[command.index('--port') + 1] = str(port)
                command.extend(getattr(workload, 'client_arguments', []))
            daemon = [os.environ.get('SIXEL_TEST_SSHD', '/usr/sbin/sshd'), '-D', '-e', '-f', config]
            if privileged:
                # The packaged daemon requires privileges to assign the PTY to the test account.
                daemon = ['sudo', '-n', '--', *daemon]
            with (evidence / 'sshd.log').open('wb') as log:
                sshd = subprocess.Popen(daemon, stdout=log, stderr=log)
            wait(lambda: listening(daemon_port), sshd, 'OpenSSH listener', timeout=5)

            number = root / 'local-display'
            with number.open('wb') as fd, (evidence / 'xvfb.log').open('wb') as log:
                xvfb = subprocess.Popen(['Xvfb', '-displayfd', str(fd.fileno()), '-screen', '0',
                                         '3840x2160x24', '-nolisten', 'tcp', '-ac'],
                                        pass_fds=[fd.fileno()], stdout=log, stderr=log)
            local_display = ':' + wait(lambda: number.read_text().strip(), xvfb, 'Xvfb')
            local = display.Display(local_display)
            # python-xlib shares this dictionary unless copied. The servers use different opcodes.
            local.display.extension_major_opcodes = dict(local.display.extension_major_opcodes)
            env = dict(os.environ, SDL_VIDEODRIVER='x11', DISPLAY=local_display,
                       XDG_DATA_HOME=str(root / 'client-data'))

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
                    match = re.search(r'(?m)^command: scp .*?(/tmp/sixel-desktop\.[A-Za-z0-9]{10})/upload/Xsixel',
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

            def managed_window(matches):
                listing = remote_root.get_full_property(remote.intern_atom('_NET_CLIENT_LIST'), X.AnyPropertyType)
                if listing:
                    for xid in listing.value:
                        candidate = remote.create_resource_object('window', xid)
                        with suppress(BadWindow):
                            if matches(candidate) and candidate.query_tree().parent.id != remote_root.id:
                                return candidate

            wait(lambda: b'wmaker stderr fixture' in diagnostics.read_bytes(), app, 'Window Maker stderr')
            rgb_frame = rb'\x1bP=1;0;0;\d+;\d+;\d+r[A-Za-z0-9+/]+\x1b\\'
            wait(lambda: re.search(rgb_frame, record.read_bytes()), app, 'complete RGB desktop')
            frame_marker = rb'\x1b\[=[1-9][0-9]*n'
            marker = wait(lambda: re.search(frame_marker, record.read_bytes()),
                          app, 'numbered Xsixel frame')
            wait(lambda: marker.group() in replies.read_bytes(), app, 'client frame acknowledgement')
            window = wait(lambda: next(iter(terminal_windows(local)), None), app, 'native SDL terminal')
            geometry = window.get_geometry()
            png(evidence / 'session.png', geometry.width, geometry.height,
                native_rgb(window, geometry.width, geometry.height, local))
            window.set_input_focus(X.RevertToParent, X.CurrentTime)
            local.sync()
            wm_ready = remote.intern_atom('_NET_SUPPORTING_WM_CHECK')
            wait(lambda: remote_root.get_full_property(wm_ready, X.AnyPropertyType),
                 app, 'Window Maker on the empty desktop')

            def find_xterm():
                return managed_window(lambda candidate: candidate.get_wm_class() == ('xterm', 'XTerm'))

            assert not find_xterm(), 'Desktop opened an unsolicited xterm'
            press(remote, 'F9', 'Control_L')
            remote.sync()
            xterm = wait(find_xterm, app, 'xterm opened from Window Maker')
            canvas = remote_root.get_geometry()
            announcement = rb'\x1b\[=1;(\d+);(\d+);(\d+);(\d+)t'
            initial = wait(lambda: re.search(announcement, record.read_bytes()), app, 'Xsixel resize support')
            pixel_width, pixel_height, columns, rows = map(int, initial.groups())
            assert (pixel_width, pixel_height) == (canvas.width, canvas.height)
            offer = re.search(rb'\x1b\[=1;(\d+);(\d+)s', replies.read_bytes())
            selection = re.search(rb'\x1b\[=1;(\d+)s', record.read_bytes())
            assert offer and selection, 'Missing SIXEL+ negotiation'
            features, dpi = map(int, offer.groups())
            assert features in (29, 31) and int(selection[1]) == features
            assert abs(remote.screen().width_in_mms - pixel_width * 25.4 / dpi) <= 1
            cell_width, cell_height = pixel_width // columns, pixel_height // rows

            if workload:
                workload.run(local, remote, window, xterm, app, record, replies, evidence, directory)
                return

            def resize_view(width, height):
                window.configure(x=0, y=0, width=width, height=height)
                local.sync()
                assert (window.get_geometry().width, window.get_geometry().height) == (width, height)
                if 0 <= width - canvas.width < cell_width and 0 <= height - canvas.height < cell_height:
                    view_width, view_height = canvas.width, canvas.height
                elif width * canvas.height > height * canvas.width:
                    view_width, view_height = height * canvas.width // canvas.height, height
                else:
                    view_width, view_height = width, width * canvas.height // canvas.width
                return width, height, (width - view_width) // 2, (height - view_height) // 2, view_width, view_height

            def wait_for_resize(width, height, offset):
                want = width // cell_width * cell_width, height // cell_height * cell_height

                def complete():
                    data = record.read_bytes()[offset:]
                    match = re.search(announcement + rgb_frame, data)
                    size = remote_root.get_geometry()
                    if match and tuple(map(int, match.groups()[:2])) == want and (size.width, size.height) == want:
                        assert len(re.findall(announcement, data)) == 1, 'Expected one settled resize'
                        return size

                return wait(complete, app, 'new X11 geometry and full RGB frame')

            def local_point(view, x, y):
                _, _, left, top, width, height = view
                return left + int(x * width / canvas.width), top + int(y * height / canvas.height)

            def point_to(view, x, y):
                _, _, left, top, width, height = view
                position = local.screen().root.translate_coords(
                    window, left + round(x * width / canvas.width), top + round(y * height / canvas.height))
                xtest.fake_input(local, X.MotionNotify, x=position.x, y=position.y)
                local.sync()

            target = remote_root.translate_coords(xterm, 35, 40)

            def pointer_inside_xterm():
                pointer = remote_root.query_pointer()
                return abs(pointer.root_x - target.x) <= 1 and abs(pointer.root_y - target.y) <= 1

            local.xfixes_query_version()

            def native_cursor():
                return local.xfixes_get_cursor_image(local.screen().root)

            def native_cursor_visible():
                return any(pixel >> 24 for pixel in native_cursor().cursor_image)

            initial_view = resize_view(geometry.width, geometry.height)
            point_to(initial_view, target.x, target.y)
            wait(pointer_inside_xterm, app, 'mouse position before resizing', timeout=4)
            wait(native_cursor_visible, app, 'local cursor visible over Xsixel')

            # A quiet X11 window with its own cursor lets us attribute every
            # outbound byte to the sprite rather than a hover redraw.
            bitmap = remote_root.create_pixmap(16, 16, 1)
            cursor_gc = bitmap.create_gc(foreground=1)
            bitmap.fill_rectangle(cursor_gc, 0, 0, 16, 16)
            cursor = bitmap.create_cursor(bitmap, (65535, 65535, 65535), (0, 0, 0), 3, 5)
            overlay = remote_root.create_window(
                0, 0, canvas.width, canvas.height, 0, remote.screen().root_depth,
                background_pixel=0x123456, override_redirect=True, cursor=cursor,
                event_mask=X.ButtonPressMask | X.ButtonReleaseMask)
            overlay.map()
            overlay.configure(stack_mode=X.Above)
            remote.sync()
            center_x, center_y = local_point(initial_view, canvas.width // 2, canvas.height // 2)
            center = 3 * (center_y * geometry.width + center_x)
            wait(lambda: native_rgb(window, geometry.width, geometry.height, local)[center:center + 3] == b'\x12\x34\x56',
                 app, 'exact X11 RGB on the SDL window')
            # Adjacent one-pixel samples catch both quantization and resampling.
            ramp = [((i & 255) << 16) | ((i >> 8) << 8) | (255 - (i & 255)) for i in range(513)]
            gc = overlay.create_gc()
            for x, color in enumerate(ramp, 8):
                gc.change(foreground=color)
                overlay.fill_rectangle(gc, x, 12, 1, 1)
            gc.free()
            remote.sync()
            x, y = local_point(initial_view, 8, 12)
            start = 3 * (y * geometry.width + x)
            samples = b''.join(color.to_bytes(3, 'big') for color in ramp)
            wait(lambda: native_rgb(window, geometry.width, geometry.height, local)[start:start + len(samples)] == samples,
                 app, '513 distinct adjacent RGB pixels match X11 byte for byte')
            replay = root / 'ramp.bin'
            replay.write_bytes(record.read_bytes())
            wait(lambda: (native_cursor().xhot, native_cursor().yhot) == (3, 5), app,
                 'remote cursor hotspot installed in the native cursor')
            size = record.stat().st_size
            for x, y in ((110, 150), (210, 170), (310, 190)):
                point_to(initial_view, x, y)
                wait(lambda: abs(remote_root.query_pointer().root_x - x) <= 1 and
                     abs(remote_root.query_pointer().root_y - y) <= 1, app, 'remote cursor moved')
            for button in (1, 4):
                xtest.fake_input(local, X.ButtonPress, detail=button)
                xtest.fake_input(local, X.ButtonRelease, detail=button)
            local.sync()
            mouse_events = []

            def received_buttons():
                while remote.pending_events():
                    event = remote.next_event()
                    if event.type in (X.ButtonPress, X.ButtonRelease):
                        mouse_events.append((event.type, event.detail))
                return all((kind, button) in mouse_events for button in (1, 4)
                           for kind in (X.ButtonPress, X.ButtonRelease))

            wait(received_buttons, app, 'native click and scroll reached X11')
            assert record.stat().st_size == size, 'Pointer motion on a static screen generated terminal output'
            print('Xsixel local cursor: native shape and hotspot, X11 input, zero output bytes on static motion',
                  flush=True)
            xtest.fake_input(local, X.MotionNotify, x=1180, y=880)
            local.sync()
            wait(native_cursor_visible, app, 'local cursor restored outside the Xsixel window')
            outside_cursor = native_cursor()
            assert (outside_cursor.xhot, outside_cursor.yhot) != (3, 5)
            overlay.destroy()
            cursor.free()
            cursor_gc.free()
            bitmap.free()
            remote.sync()

            offset = record.stat().st_size
            for width, height in ((910, 680), (980, 740)):
                resize_view(width, height)
                time.sleep(.06)
                size = remote_root.get_geometry()
                assert (size.width, size.height) == (canvas.width, canvas.height), 'X11 resized during active dragging'
            resize_view(1050, 800)
            canvas = wait_for_resize(1050, 800, offset)
            view = resize_view(1050, 800)
            wait(lambda: managed_window(lambda candidate: candidate.id == xterm.id), app,
                 'Window Maker still managing the same xterm after growing')
            point_to(view, canvas.width - 12, canvas.height - 12)
            wait(lambda: abs(remote_root.query_pointer().root_x - (canvas.width - 12)) <= 1 and
                 abs(remote_root.query_pointer().root_y - (canvas.height - 12)) <= 1,
                 app, 'mouse reaches the newly exposed desktop')
            target = remote_root.translate_coords(xterm, 45, 50)
            point_to(view, target.x, target.y)
            wait(pointer_inside_xterm, app, 'mouse position in the enlarged Xsixel viewport', timeout=4)
            wait(native_cursor_visible, app, 'local cursor visible after re-entry')
            xtest.fake_input(local, X.ButtonPress, detail=1)
            xtest.fake_input(local, X.ButtonRelease, detail=1)
            local.sync()

            def send_keys(keys):
                for key in keys:
                    press(local, key)
                    local.sync()
                    time.sleep(.02)

            # Start a new X11 client from the remote xterm through the SDL keyboard path.
            confirmation = 'XsixelProbe'
            probe_command = f'xmessage -center -timeout 10 -bg green -title {confirmation} Xsixel-ready'
            patch_start = record.stat().st_size
            width, height = view[:2]
            before = native_rgb(window, width, height, local)
            send_keys([*probe_command, 'Return'])
            find_probe = lambda: managed_window(lambda candidate: candidate.get_wm_name() == confirmation)
            probe = wait(find_probe, app, 'remote X11 confirmation window')
            probe_geometry = probe.get_geometry()
            origin = remote_root.translate_coords(probe, 0, 0)

            def confirmation_pixels():
                # The exact X client rectangle must show new green pixels on the outer SDL window.
                pixels = native_rgb(window, width, height, local)
                green = b'\x00\xff\x00' * 8
                left, top = local_point(view, origin.x, origin.y)
                right, bottom = local_point(view, origin.x + probe_geometry.width, origin.y + probe_geometry.height)
                for y in range(max(0, top), min(height, bottom)):
                    start, end = (y * width + max(0, left)) * 3, (y * width + min(width, right)) * 3
                    match = pixels[start:end].find(green)
                    if match >= 0 and match % 3 == 0 and before[start + match:start + match + len(green)] != green:
                        return pixels

            proof = wait(confirmation_pixels, app, 'Xsixel-ready pixels rendered by sixel-desktop')
            png(evidence / 'xsixel-confirmation.png', width, height, proof)
            patches = re.findall(rb'\x1bP=1;(\d+);(\d+);(\d+);(\d+);\d+r', record.read_bytes()[patch_start:])
            assert any(int(w) < canvas.width or int(h) < canvas.height for _, _, w, h in patches), 'Expected RGB damage'
            print('Xsixel confirmation: remote xmessage ran on the new DISPLAY and painted in the SIXEL window',
                  flush=True)
            wait(lambda: not find_probe(), app, 'xmessage exit', timeout=12)
            offset = record.stat().st_size
            resize_view(3840, 2160)
            canvas = wait_for_resize(3840, 2160, offset)
            offset = record.stat().st_size
            resize_view(630, 468)
            canvas = wait_for_resize(630, 468, offset)
            view = resize_view(630, 468)
            wait(lambda: managed_window(lambda candidate: candidate.id == xterm.id), app,
                 'Window Maker still managing the same xterm after shrinking')
            target = remote_root.translate_coords(xterm, 55, 60)
            point_to(view, target.x, target.y)
            wait(pointer_inside_xterm, app, 'mouse position in the smaller Xsixel viewport', timeout=4)
            print('Xsixel resize: one settled screen resize per drag, same xterm, aligned pointer and redraw', flush=True)
            xtest.fake_input(local, X.ButtonPress, detail=1)
            xtest.fake_input(local, X.ButtonRelease, detail=1)
            local.sync()
            send_keys(('e', 'x', 'i', 't', 'Return'))
            wait(lambda: not managed_window(lambda candidate: candidate.id == xterm.id),
                 app, 'xterm exit')
            offset = record.stat().st_size
            resize_view(800, 600)
            wait_for_resize(800, 600, offset)
            assert not find_xterm(), 'An extra xterm remained after closing the test terminal'
            press(remote, 'F10', 'Control_L')
            remote.sync()
            assert app.wait(timeout=10) == 0, (evidence / 'client.log').read_text()
            assert b'exit\r' in re.sub(frame_marker, b'', replies.read_bytes())
            assert b'wmaker stderr fixture' not in record.read_bytes()
            assert not directory.exists(), 'Remote session directory survived session exit'
            assert not staging.exists(), 'Remote upload staging survived session exit'
            assert installed.read_bytes() == expected, 'Installed binary did not persist'
            commands.rename(root / 'cli-commands.log')

            app = subprocess.Popen([client, '--replay', replay, '--size', '800x600'], env=env)
            playback = wait(lambda: next(iter(terminal_windows(local)), None), app, 'RGB replay window')
            wait(lambda: native_rgb(playback, geometry.width, geometry.height, local)[start:start + len(samples)] == samples,
                 app, 'recorded RGB samples survive local playback')
            close(local, playback)
            assert app.wait(timeout=5) == 0

            manual_record = evidence / 'manual-host.bin'
            manual = command[:command.index('--xsixel')] + [
                '--sixel-plus', '--record-host', manual_record, '--command',
                f'exec {shlex.quote(str(installed))} -ac -nolisten tcp -displayfd 3 '
                '-sixel-plus -no-scroll-copy 3>/dev/null',
            ]
            with (evidence / 'manual.log').open('wb') as log:
                app = subprocess.Popen(manual, env=env, stdout=log, stderr=log)
            manual_window = wait(lambda: next(iter(terminal_windows(local)), None), app, 'manual Xsixel window')
            wait(lambda: manual_record.is_file() and b'\x1b[=1;29s' in manual_record.read_bytes(),
                 app, 'manual SIXEL+ selection without scroll copies')
            wait(lambda: re.search(rb'\x1bP=1;(?:\d+;){4}\d+r', manual_record.read_bytes()),
                 app, 'manual lossless RGB frame')
            close(local, manual_window)
            assert app.wait(timeout=5) == 0

            with (evidence / 'gui.log').open('wb') as log:
                gui = subprocess.Popen([client], env=env, stdout=log, stderr=log)
            form = wait(lambda: painted_form(local), gui, 'connection form')
            form.set_input_focus(X.RevertToParent, X.CurrentTime)
            for value in ('127.0.0.1', getpass.getuser(), str(port), str(root / 'identity'), str(known)):
                fill(local, value)
            press(local, 'Tab')  # From the command field to the Xsixel option.
            press(local, 'space')
            press(local, 'Tab', 'Shift_L')  # The same field now selects the window manager.
            fill(local, 'wmaker-test')
            press(local, 'Return')
            local.sync()
            gui_terminal = wait(lambda: named_window(local, f'sixel-desktop | Xsixel | {getpass.getuser()}@127.0.0.1'),
                                gui, 'GUI Xsixel session')
            gui_directory = wait(uploaded_directory, gui, 'GUI SCP command')
            assert gui_directory != directory
            gui_display = gui_directory / 'display'
            wait(lambda: gui_display.read_text().strip() if gui_display.is_file() else '',
                 gui, 'GUI Xsixel display')
            gui_log = root / 'client-data/dyne/sixel-desktop/xsixel.log'
            wait(lambda: gui_log.is_file() and b'custom window manager fixture' in gui_log.read_bytes(),
                 gui, 'selected GUI window manager log')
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

            state = commands.stat().st_size
            missing_manager = subprocess.run(command + ['--window-manager', 'wmaker-missing'], env=env,
                                             capture_output=True, timeout=15)
            assert missing_manager.returncode and b'Xsixel requires wmaker-missing on the SSH host' in missing_manager.stderr
            assert not re.search(rb'^command: scp ', commands.read_bytes()[state:], re.MULTILINE)

            (root / 'bad-term').touch()
            failed = subprocess.run(command, env=env, capture_output=True, timeout=15)
            assert failed.returncode and b'Could not initialize terminal' in diagnostics.read_bytes()
            assert b'Could not initialize terminal' not in record.read_bytes()
            (root / 'bad-term').unlink()

            (root / 'machine').write_text('loongarch64\n')
            state = commands.stat().st_size
            missing = subprocess.run(command, env=env, capture_output=True, timeout=10)
            assert missing.returncode and b'Xsixel requires a supported Linux SSH host' in missing.stderr
            assert not re.search(rb'^command: scp ', commands.read_bytes()[state:], re.MULTILINE)

            if alternate:
                (root / 'machine').write_text('aarch64\n')
                (root / 'capture-upload').touch()
                selected = subprocess.run(command, env=env, capture_output=True, timeout=15)
                assert selected.returncode and (root / 'uploaded').read_bytes() == alternate.read_bytes()
                assert installed.read_bytes() == expected

            print('Xsixel: verified payload selection, private X11, Window Maker, separate stderr, SIXEL input and cleanup')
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
            if workload:
                workload.close()


if __name__ == '__main__':
    main()
