#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Opt-in Linux loopback SSH + native SDL/X11 si/Window Maker acceptance.

Requires explicitly supplied producer/server paths. Never installs packages,
reads user SSH configuration, or connects beyond the owned loopback server.
"""
import argparse
from datetime import datetime, timezone
import getpass
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from Xlib import X, XK, display, protocol
from Xlib.ext import xtest
from Xlib.error import ConnectionClosedError

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests'))
from check_sdl import native_rgb, png, terminal_windows, wait


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('client', 'si', 'xsixel', 'wmaker-sdk', 'sshd-root', 'photo', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--producer-libraries', required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix='run-', dir=args.output)).resolve()
    checks = []
    checkpoints = []
    started = time.monotonic()
    def check(name, condition, **values):
        if not condition:raise AssertionError(name + ': ' + repr(values))
        checks.append(dict(id=name, passed=True, **values))
    assets = out / 'server-assets'
    assets.mkdir();(assets / 'gallery').mkdir()
    shutil.copy2(args.photo, assets / 'earth.jpg')
    shutil.copy2(args.photo, assets / 'gallery/one.jpg')
    shutil.copy2(args.photo, assets / 'gallery/two.jpg')
    prefs = out / 'preferences'
    shutil.copytree(args.wmaker_sdk / 'etc/GNUstep/Defaults', prefs / 'Defaults')
    shutil.copytree(args.wmaker_sdk / 'usr/share/WindowMaker', prefs / 'Library/WindowMaker', symlinks=True)
    # Debian's menu.hook is an absolute symlink into a system install. Use a
    # tiny private menu and rebase image paths for this extracted trial session.
    (prefs/'Defaults/WMRootMenu').write_text('("Applications", ("Exit", EXIT))\n')
    preference=prefs/'Defaults/WindowMaker'
    preference.write_text(preference.read_text().replace('~/GNUstep',str(prefs)).replace('/usr/share/WindowMaker',str(args.wmaker_sdk.resolve()/'usr/share/WindowMaker')))
    private = Path(tempfile.mkdtemp(prefix='private-', dir=out))
    processes = []
    outer = client = sshd = connection = None
    inner = None
    try:
        for name in ('host', 'identity'):
            subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(private / name)], check=True, capture_output=True)
        (private / 'authorized').write_bytes((private / 'identity.pub').read_bytes())
        display_base = next(n for n in range(300, 1000, 3) if not any(Path(f'/tmp/.X11-unix/X{n+k}').exists() for k in (1,2)))
        authority = private / 'authority'
        xauth = args.wmaker_sdk / 'usr/bin/xauth'
        for phase in (1, 2):
            subprocess.run([str(xauth), '-f', str(authority), 'add', ':' + str(display_base + phase), '.', secrets.token_hex(16)], check=True, capture_output=True)
        config = dict(output=str(out), si=str(args.si.resolve()), xsixel=str(args.xsixel.resolve()), wmaker=str((args.wmaker_sdk / 'usr/libexec/WindowMaker/wmaker').resolve()), xterm=str((args.wmaker_sdk / 'usr/bin/xterm').resolve()), prompt=str(Path(__file__).with_name('desktop_prompt.py').resolve()), authority=str(authority), preferences=str(prefs), display=display_base, producer_libraries=args.producer_libraries)
        (out / 'config.json').write_text(json.dumps(config))
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0));port = listener.getsockname()[1]
        ssh_config = private / 'sshd_config'
        ssh_config.write_text(f'''Port {port}
ListenAddress 127.0.0.1
HostKey {private / 'host'}
PidFile {private / 'pid'}
AuthorizedKeysFile {private / 'authorized'}
StrictModes no
PasswordAuthentication no
KbdInteractiveAuthentication no
UsePAM no
Compression yes
SshdSessionPath {args.sshd_root.resolve() / 'sshd-session'}
SshdAuthPath {args.sshd_root.resolve() / 'sshd-auth'}
ForceCommand /usr/bin/python3 {Path(__file__).with_name('desktop_session.py').resolve()} {out / 'config.json'}
''')
        public = (private / 'host.pub').read_text().split()
        (private / 'known_hosts').write_text(f'[127.0.0.1]:{port} {public[0]} {public[1]}\n')
        with (private / 'sshd.log').open('wb') as log:
            sshd = subprocess.Popen([str(args.sshd_root.resolve() / 'sshd'), '-D', '-e', '-f', str(ssh_config)], stdout=log, stderr=log)
        processes.append(sshd)
        deadline = time.monotonic() + 5
        while True:
            assert sshd.poll() is None
            try:
                with socket.create_connection(('127.0.0.1', port), timeout=.1):break
            except OSError:
                assert time.monotonic() < deadline;time.sleep(.02)
        number = out / 'outer-display'
        with number.open('wb') as fd, (out / 'xvfb.log').open('wb') as log:
            outer = subprocess.Popen(['Xvfb', '-displayfd', str(fd.fileno()), '-screen', '0', '1200x900x24', '-nolisten', 'tcp', '-ac'], pass_fds=[fd.fileno()], stdout=log, stderr=log)
        processes.append(outer)
        display_name = ':' + wait(lambda: number.read_text().strip(), outer, 'outer Xvfb')
        connection = display.Display(display_name)
        # python-xlib 0.33 stores this map on the protocol Display class.
        # Xvfb and Xsixel assign different extension opcodes; retain each
        # connection's own map before opening the next independent server.
        connection.display.extension_major_opcodes=dict(connection.display.extension_major_opcodes)
        env = dict(os.environ, DISPLAY=display_name, SDL_VIDEODRIVER='x11', SDL_VIDEO_X11_SCALING_FACTOR='1.0', XDG_CONFIG_HOME=str(out / 'config'), XDG_CACHE_HOME=str(out / 'cache'))
        command = [str(args.client.resolve()), getpass.getuser() + '@127.0.0.1', '--identity', str(private / 'identity'), '--known-hosts', str(private / 'known_hosts'), '--port', str(port), '--compress', '--size', '840x624', '--record-host', str(out / 'host.bin'), '--replies', str(out / 'terminal.bin'), '--session-report', str(out / 'client-report.json')]
        with (out / 'client.log').open('wb') as log:client = subprocess.Popen(command, env=env, stdout=log, stderr=log)
        processes.append(client)
        window = wait(lambda: next(iter(terminal_windows(connection)), None), client, 'SDL client')
        window.set_input_focus(X.RevertToParent, X.CurrentTime);connection.sync()
        def state(name):
            def observed():
                path = out / 'state.json'
                if path.exists():
                    value = json.loads(path.read_text())
                    if value['state'] == name:return value
            return wait(observed, client, name, timeout=25)
        def key(name, ctrl=False):
            if ctrl:xtest.fake_input(connection, X.KeyPress, connection.keysym_to_keycode(XK.string_to_keysym('Control_L')))
            code = connection.keysym_to_keycode(XK.string_to_keysym(name))
            xtest.fake_input(connection, X.KeyPress, code);xtest.fake_input(connection, X.KeyRelease, code)
            if ctrl:xtest.fake_input(connection, X.KeyRelease, connection.keysym_to_keycode(XK.string_to_keysym('Control_L')))
            connection.sync();time.sleep(.015)
        def text(value):
            for char in value:key({' ':'space','-':'minus'}.get(char,char))
            key('Return')
        def pointer(x, y, button=None):
            point = connection.screen().root.translate_coords(window, x, y)
            xtest.fake_input(connection, X.MotionNotify, x=point.x, y=point.y)
            if button is not None:xtest.fake_input(connection, X.ButtonPress if button else X.ButtonRelease, 1)
            connection.sync();time.sleep(.04)
        def capture(name, stable=True):
            geometry = window.get_geometry();previous=None;matches=0;deadline=time.monotonic()+5
            while True:
                rgb = native_rgb(window, geometry.width, geometry.height, connection)
                if not stable or (rgb == previous and matches >= 2):break
                matches=matches+1 if rgb == previous else 0;previous=rgb
                assert time.monotonic()<deadline, name+' unstable';time.sleep(.08)
            png(out / (name + '.png'), geometry.width, geometry.height, rgb)
            checkpoints.append(dict(id=name, width=geometry.width, height=geometry.height, host_offset=(out / 'host.bin').stat().st_size, seconds=time.monotonic()-started, rgb_sha256=hashlib.sha256(rgb).hexdigest()))
            return rgb
        state('photo-ready');wait(lambda:b'photo$ ' in (out/'host.bin').read_bytes(),client,'photo bytes drained');photo_pixels=capture('photo-caption')
        photo_offset=checkpoints[-1]['host_offset']
        check('photo-caption-returned', b'earth.jpg' in (out / 'host.bin').read_bytes())
        text('photo-ok');state('gallery-starting')
        wait(lambda: b'\x1b[?1002h' in (out / 'host.bin').read_bytes(), client, 'real gallery mouse mode')
        time.sleep(.3);capture('gallery', stable=False)
        pointer(30, 65, True);pointer(30, 65, False);key('Right');key('Return');key('q')
        selected = state('gallery-finished')['selection']
        check('real-gallery-selection', 'gallery/one.jpg' in selected, selection=selected)
        check('real-gallery-keyboard-navigation', 'gallery/two.jpg' in selected, selection=selected)
        desktop_stream_begin=(out/'host.bin').stat().st_size
        text('desktop')
        for phase in (1, 2):
            live = state(f'desktop-{phase}')
            # Explicit auth file only; no user's Xauthority is consulted.
            previous_auth = os.environ.get('XAUTHORITY');os.environ['XAUTHORITY']=str(authority)
            try:
                inner = display.Display(live['display'])
                inner.display.extension_major_opcodes=dict(inner.display.extension_major_opcodes)
            finally:
                if previous_auth is None:os.environ.pop('XAUTHORITY', None)
                else:os.environ['XAUTHORITY']=previous_auth
            root = inner.screen().root
            def managed():
                property = root.get_full_property(inner.intern_atom('_NET_CLIENT_LIST'), X.AnyPropertyType)
                if property:
                    for identifier in property.value:
                        candidate=inner.create_resource_object('window', identifier)
                        if candidate.get_wm_name()=='SSH Window Maker acceptance':return candidate
            app = wait(managed, client, 'real Window Maker reparent', timeout=15)
            frame=app.query_tree().parent
            while frame.query_tree().parent.id!=root.id:frame=frame.query_tree().parent
            check(f'wmaker-managed-{phase}', app.query_tree().parent.id!=root.id)
            check(f'xsixel-size-{phase}', (inner.screen().width_in_pixels,inner.screen().height_in_pixels)==((840,624) if phase==1 else (1008,702)))
            def first_frame_arrived():
                data=(out/'host.bin').read_bytes()[desktop_stream_begin:]
                mode=data.find(b'\x1b[?1003h')
                start=data.find(b'\x1bP',mode) if mode>=0 else -1
                return start>=0 and data.find(b'\x1b\\',start)>=0
            wait(first_frame_arrived,client,'Xsixel startup/frame drained',timeout=20)
            before=frame.get_geometry();point=root.translate_coords(frame, before.width//2, 10)
            time.sleep(.6)
            png(out/f'inner-desktop-{phase}.png',inner.screen().width_in_pixels,inner.screen().height_in_pixels,native_rgb(root,inner.screen().width_in_pixels,inner.screen().height_in_pixels,inner))
            details=dict(frame=[before.x,before.y,before.width,before.height],app=[app.get_geometry().width,app.get_geometry().height],title_point=[point.x,point.y])
            capture(f'desktop-{phase}', stable=False)
            pointer(point.x,point.y,True)
            details['pointer_press']=[root.query_pointer().root_x,root.query_pointer().root_y]
            pointer(point.x+84,point.y+52);pointer(point.x+112,point.y+65,False)
            details['pointer_release']=[root.query_pointer().root_x,root.query_pointer().root_y]
            details['outer_pointer']=[connection.screen().root.query_pointer().root_x,connection.screen().root.query_pointer().root_y]
            (out/f'drag-{phase}.json').write_text(json.dumps(details))
            wait(lambda:frame.get_geometry().x!=before.x or frame.get_geometry().y!=before.y,client,'titlebar moved')
            check(f'native-ssh-drag-{phase}', True, before=[before.x,before.y], after=[frame.get_geometry().x,frame.get_geometry().y])
            pointer(inner.screen().width_in_pixels-1,inner.screen().height_in_pixels-1)
            wait(lambda:root.query_pointer().root_x==inner.screen().width_in_pixels-1 and root.query_pointer().root_y==inner.screen().height_in_pixels-1,client,'far pixel edge')
            check(f'far-edge-{phase}',True,x=root.query_pointer().root_x,y=root.query_pointer().root_y)
            if phase==1:
                # Focus and type through the same physical SDL -> SSH path.
                location=root.translate_coords(app,20,20);pointer(location.x,location.y,True);pointer(location.x,location.y,False)
                text('desktop-input')
                prompt=out/'prompt-1.input.json'
                wait(prompt.exists,client,'inner xterm keyboard')
                check('native-inner-xterm-input',json.loads(prompt.read_text())['input']=='desktop-input')
                blink_a=capture('cursor-blink-a',stable=False)
                def blink_changed():
                    pixels=native_rgb(window,840,624,connection)
                    return pixels if pixels!=blink_a else None
                blink_b=wait(blink_changed,client,'cursor blink transition',timeout=3)
                png(out/'cursor-blink-b.png',840,624,blink_b)
                checkpoints.append(dict(id='cursor-blink-b',width=840,height=624,host_offset=(out/'host.bin').stat().st_size,seconds=time.monotonic()-started,rgb_sha256=hashlib.sha256(blink_b).hexdigest()))
                check('cursor-blink',blink_a!=blink_b)
                (out/'prompt-1.hide').touch();pointer(inner.screen().width_in_pixels-1,inner.screen().height_in_pixels-1);time.sleep(.3)
                steady=capture('patch-steady')
                offset=(out/'host.bin').stat().st_size
                overlay=root.create_window(0,0,inner.screen().width_in_pixels,inner.screen().height_in_pixels,0,inner.screen().root_depth,background_pixel=0,override_redirect=True)
                overlay.map();inner.sync();time.sleep(.25);overlay.unmap();overlay.destroy();inner.sync();time.sleep(.3)
                full=capture('forced-full-steady')
                stream=(out/'host.bin').read_bytes()[offset:]
                check('forced-full-frame-observed',b'\x1b[?80h\x1b[H' in stream)
                check('patch-vs-full-pixels',steady==full, sha256=hashlib.sha256(full).hexdigest())
            key('c',ctrl=True)
            try:inner.close()
            except ConnectionClosedError:pass  # Ctrl+C already stopped Xsixel.
            inner=None
            if phase==1:
                state('resize-ready');window.configure(width=1008,height=702);connection.sync();time.sleep(.3)
                desktop_stream_begin=(out/'host.bin').stat().st_size;text('restart')
            else:state('desktop-2-finished')
        text('terminal-ok');state('complete');capture('terminal-restored',stable=False)
        check('normal-terminal-input-after-xsixel',json.loads((out/'return-input.json').read_text())['received']=='terminal-ok')
        close=protocol.event.ClientMessage(window=window,client_type=connection.intern_atom('WM_PROTOCOLS'),data=(32,[connection.intern_atom('WM_DELETE_WINDOW'),X.CurrentTime,0,0,0]))
        window.send_event(close,event_mask=0);connection.sync();check('client-clean-close',client.wait(timeout=3)==0)
        report=json.loads((out/'client-report.json').read_text())
        check('actual-client-compression',report['compression_outbound']=='zlib@openssh.com' and report['compression_inbound']=='zlib@openssh.com')
        check('host-capture-length',report['host_bytes']==(out/'host.bin').stat().st_size)
        check('resized-pty',json.loads((out/'pty-2.json').read_text())==dict(rows=54,columns=144,width=1008,height=702))
        photo_stream=out/'photo.host.bin';photo_stream.write_bytes((out/'host.bin').read_bytes()[:photo_offset])
        with (out/'offline.log').open('wb') as log:
            offline=subprocess.Popen([str(args.client.resolve()),'--replay',str(photo_stream),'--size','840x624'],env=env,stdout=log,stderr=log)
        processes.append(offline)
        window=wait(lambda:next(iter(terminal_windows(connection)),None),offline,'offline photo window')
        time.sleep(.6)
        replay_pixels=capture('photo-offline')
        check('photo-live-vs-offline-pixels',photo_pixels==replay_pixels,sha256=hashlib.sha256(photo_pixels).hexdigest())
        close=protocol.event.ClientMessage(window=window,client_type=connection.intern_atom('WM_PROTOCOLS'),data=(32,[connection.intern_atom('WM_DELETE_WINDOW'),X.CurrentTime,0,0,0]))
        window.send_event(close,event_mask=0);connection.sync();check('offline-clean-close',offline.wait(timeout=3)==0)
        result=dict(observedAt=datetime.now(timezone.utc).isoformat(), executed=len(checks), failed=0, skipped=0, checks=checks, checkpoints=checkpoints, client=report, seconds=time.monotonic()-started, coverage='Linux loopback SSH, X11/Xvfb, native XTEST keyboard/pointer through actual SDL client; no separate host or physical display')
        (out/'report.json').write_text(json.dumps(result,indent=2)+'\n')
        print(f'Live desktop: {len(checks)} passed, 0 failed, 0 skipped; {out}')
        (args.output/'latest-run.json').write_text(json.dumps(dict(report=str(out/'report.json')))+'\n')
    finally:
        (out/'release').touch()
        if inner:
            try:inner.close()
            except Exception:pass
        if connection:connection.close()
        for process in reversed(processes):
            if process.poll() is None:
                process.terminate()
                try:process.wait(timeout=3)
                except subprocess.TimeoutExpired:process.kill();process.wait(timeout=3)
        shutil.rmtree(private)


if __name__ == '__main__':
    main()
