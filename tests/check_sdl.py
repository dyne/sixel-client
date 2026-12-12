#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Native Linux SDL/X11 matrix. Runs only when explicitly invoked.

Needs Xvfb and Python Xlib in addition to the built SDL scenario executable.
All processes are owned and reaped; the native capture releases each scenario.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import time
import tempfile
import zlib


def ppm(path):
    h,rgb=path.read_bytes().split(b'\n255\n',1);w,height=map(int,h.splitlines()[1].split())
    assert len(rgb)==w*height*3
    return w,height,rgb


def png(path,w,h,rgb):
    def chunk(t,data):return struct.pack('!I',len(data))+t+data+struct.pack('!I',zlib.crc32(t+data)&0xffffffff)
    path.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('!IIBBBBB',w,h,8,2,0,0,0))+
                    chunk(b'IDAT',zlib.compress(b''.join(b'\0'+rgb[y*w*3:(y+1)*w*3] for y in range(h)),9))+chunk(b'IEND',b''))


def wait(predicate,process,label,timeout=15):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        value=predicate()
        if value:return value
        if process.poll() is not None:raise RuntimeError(label+' process exited '+str(process.returncode))
        time.sleep(.01)
    raise RuntimeError(label+' timed out')


def native_rgb(window,width,height,connection):
    from Xlib import X
    image=window.get_image(0,0,width,height,X.ZPixmap,0xffffffff)
    assert image.depth==24 and len(image.data)==width*height*4
    raw=image.data;little=connection.display.info.image_byte_order==X.LSBFirst
    return b''.join(bytes((raw[i+2],raw[i+1],raw[i])) if little else raw[i+1:i+4] for i in range(0,len(raw),4))


def terminal_windows(connection):
    from Xlib.error import BadWindow
    result=[]
    for window in connection.screen().root.query_tree().children:
        try:
            if window.get_wm_name()=='sixel-desktop':result.append(window)
        except BadWindow:
            # A prior owned process can destroy its window between tree and
            # property requests. Continue discovery of the new live client.
            continue
    return result


def settled_native(window,width,height,connection,process,label,expected=None):
    previous=None;stable=0
    def ready():
        nonlocal previous,stable
        rgb=native_rgb(window,width,height,connection)
        if expected is not None:return rgb if rgb==expected else None
        if not any(rgb):return None  # This fixture contains visible prompt text.
        stable=stable+1 if rgb==previous else 0;previous=rgb
        return rgb if stable>=1 else None
    return wait(ready,process,label)


def main():
    from Xlib import display,X
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('scenario',type=Path);p.add_argument('fixtures',type=Path);p.add_argument('output',type=Path);p.add_argument('font',type=Path)
    p.add_argument('--client',type=Path);p.add_argument('--quick',action='store_true')
    args=p.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    output_root=args.output.resolve();args.output=Path(tempfile.mkdtemp(prefix='run-',dir=output_root))
    checks=[];captures=[];runs={};source=args.fixtures/'vt/xsixel-patch-positioned-patch.host.bin'
    text=args.output/'text.host.bin';text.write_bytes('\x1b[?25lprompt$ café 界\r\n\x1b[31mred\x1b[0m normal\r\nnext$ '.encode())
    number=args.output/'display'
    with number.open('wb') as fd,(args.output/'xvfb.log').open('wb') as log:
        server=subprocess.Popen(['Xvfb','-displayfd',str(fd.fileno()),'-screen','0','1600x1000x24','-nolisten','tcp','-ac'],pass_fds=[fd.fileno()],stdout=log,stderr=log)
    connection=None
    def check(name,fn):
        try:fn();checks.append({'id':name,'passed':True})
        except Exception as e:checks.append({'id':name,'passed':False,'cause':str(e)})
    def eq(a,b):
        def bounded(value):
            if isinstance(value,bytes):return {'bytes':len(value),'sha256':hashlib.sha256(value).hexdigest(),'prefix_hex':value[:48].hex()}
            if isinstance(value,(tuple,list)):return [bounded(x) for x in value]
            return value
        if a!=b:raise AssertionError((bounded(a),bounded(b)))
    try:
        display_number=wait(lambda:number.read_text().strip(),server,'Xvfb')
        connection=display.Display(':'+display_number)
        for width,height in ([(800,600)] if args.quick else [(800,600),(1280,720)]):
            for scale in ([1.0] if args.quick else [1.0,1.5]):
                for scenario in ['replay','patches','text']:
                    for delayed in ([0] if scenario=='text' else [0,1]):
                        name=f'{width}x{height}-s{scale}-{scenario}-delay{delayed}';prefix=args.output/name
                        env=dict(os.environ,DISPLAY=':'+display_number,SDL_VIDEODRIVER='x11',SDL_VIDEO_X11_SCALING_FACTOR=str(scale))
                        host=text if scenario=='text' else source
                        command=[str(args.scenario.resolve()),str(host.resolve()),str(prefix.resolve()),str(width),str(height),str(delayed),scenario,str(args.font.resolve())]
                        process=None
                        try:
                            with Path(str(prefix)+'.log').open('wb') as log:process=subprocess.Popen(command,env=env,stdout=log,stderr=log)
                            wait(lambda:Path(str(prefix)+'.tiny-ready').exists(),process,name+' before tiny resize')
                            window=wait(lambda:next(iter(terminal_windows(connection)),None),process,name+' window')
                            window.configure(width=8,height=8);connection.sync()
                            wait(lambda:Path(str(prefix)+'.tiny-observed').exists(),process,name+' tiny resize')
                            check(name+'/native-forced-tiny',lambda:eq((window.get_geometry().width,window.get_geometry().height,process.poll()),(8,8,None)))
                            window.configure(width=width,height=height);connection.sync()
                            wait(lambda:Path(str(prefix)+'.ready').exists(),process,name)
                            meta=json.loads(Path(str(prefix)+'.json').read_text());cpu=ppm(Path(str(prefix)+'.ppm'));render=ppm(Path(str(prefix)+'-render.ppm'))
                            windows=terminal_windows(connection)
                            assert len(windows)==1,len(windows)
                            rgb=native_rgb(windows[0],width,height,connection)
                            Path(str(prefix)+'-native.ppm').write_bytes(f'P6\n{width} {height}\n255\n'.encode()+rgb)
                            png(Path(str(prefix)+'-native.png'),width,height,rgb)
                            initial=meta['initial'];cw,ch=initial['cell'];ox,oy=initial['origin'];rows,cols=initial['grid']
                            check(name+'/native-scale',lambda:eq((initial['scale'],initial['drawable'],meta['video_driver']),(scale,[width,height],'x11')))
                            check(name+'/texture-native-pixels',lambda:eq(cpu[2],rgb))
                            check(name+'/texture-renderer-pixels',lambda:eq(cpu,render))
                            check(name+'/expose',lambda:eq((meta['expose']['uploads'],meta['expose']['presents']),
                                (meta['patches' if scenario=='patches' else 'replayed']['uploads'],meta['patches' if scenario=='patches' else 'replayed']['presents']+1)))
                            check(name+'/recreate',lambda:eq(meta['recreate']['uploads']-meta['expose']['uploads'],width*height))
                            check(name+'/resize',lambda:eq((meta['resize']['drawable'],meta['restored']['drawable'],meta['remeasured']['scale']),([width+40,height+30],[width,height],scale)))
                            for paused in ['native','zero','minimized']:
                                check(name+'/suspend-restore-'+paused,lambda paused=paused:eq((meta['paused_'+paused]['suspended'],meta['resumed_'+paused]['suspended'],meta['resumed_'+paused]['drawable']),(1,0,[width,height])))
                            row,col=meta['pause_cursor'];expected_paused=f'\x1b[{row+1};{col+1}Rtiny\r'.encode()*3
                            check(name+'/suspended-vt-input',lambda:eq(Path(str(prefix)+'.suspended-input.bin').read_bytes(),expected_paused))
                            check(name+'/tiny-preserves-cursor',lambda:eq(meta['pause_cursor'],meta['cursor']))
                            check(name+'/cursor-upload',lambda:eq((meta['blink_end']['uploads']-meta['blink_start']['uploads'],meta['blink_end']['sixel_bytes']-meta['blink_start']['sixel_bytes']),(2*cw*ch,0)))
                            check(name+'/pitch',lambda:None if meta['recreate']['pitch']>=width*3 else (_ for _ in ()).throw(AssertionError(meta['recreate']['pitch'])))
                            expected_input=b'\xc3\xa9'+(b'\x1bOA' if scenario=='replay' else b'\x1b[A')
                            expected_input+=b'\x1b[<35;11;11M\x1b[<35;12;12M\x1b[<35;13;13M\x1b[<0;21;21M\x1b[<32;22;22M\x1b[<0;23;23m\x1b[<64;24;24M'
                            expected_input+=f'\x1b[<0;{30//cw+1};{65//ch+1}M\x1b[<0;{30//cw+1};{65//ch+1}m'.encode()
                            check(name+'/input',lambda:eq(Path(str(prefix)+'.input.bin').read_bytes(),expected_input))
                            if scenario=='patches':
                                expected=bytearray(width*height*3);gw,gh=cols*cw,rows*ch
                                for y in range(gh):
                                    row=b'\xff\x00\x00'*(gw//2)+b'\x00\x00\xff'*(gw-gw//2)
                                    start=((y+oy)*width+ox)*3;expected[start:start+gw*3]=row
                                for i in range(100):
                                    x=ox+(1+(i*7)%(cols-5))*cw;y=oy+(1+i%10)*ch;color=b'\xff\xff\0' if i%2 else b'\0\xff\0'
                                    for dy in range(6):
                                        start=((y+dy)*width+x)*3;expected[start:start+24]=color*8
                                check(name+'/persistent-100-patches',lambda:eq(hashlib.sha256(cpu[2]).hexdigest(),hashlib.sha256(expected).hexdigest()))
                                if not delayed:check(name+'/small-patch-upload',lambda:eq(meta['patches']['last_upload'][2:],[8,6]))
                                expected_reply=f'\x1b[?63;4c\x1b[4;{rows*ch};{cols*cw}t\x1b[6;{ch};{cw}t'.encode()
                                check(name+'/metrics-reply',lambda:eq(Path(str(prefix)+'.reply.bin').read_bytes(),expected_reply))
                            elif scenario=='replay':
                                ew,eh,base=ppm(args.fixtures/'producers/xsixel-patch/full-frame.ppm')
                                expected=bytearray(base)
                                x=5*cw+5;y=2*ch+11
                                for dy in range(16):
                                    start=((y+dy)*ew+x)*3;expected[start:start+24]=b'\0\0\xff'*8
                                actual=b''.join(cpu[2][((y+oy)*width+ox)*3:((y+oy)*width+ox+ew)*3] for y in range(eh))
                                check(name+'/L1-graphic-crops',lambda:eq(hashlib.sha256(actual).hexdigest(),hashlib.sha256(expected).hexdigest()))
                            else:
                                expected_row=[ord(c) for c in 'prompt$ café 界']+[0]
                                check(name+'/utf8-grid',lambda:eq(meta['first_row'][:len(expected_row)],expected_row))
                                check(name+'/visible-text',lambda:None if sum(b!=0 for b in rgb)>100 else (_ for _ in ()).throw(AssertionError('no text pixels')))
                                check(name+'/suspended-text-grid',lambda:eq(meta['suspended_text_update'],ord('V')))
                                bottom=b''.join(rgb[((oy+(rows-1)*ch+y)*width+ox+(cols-1)*cw)*3:((oy+(rows-1)*ch+y)*width+ox+cols*cw)*3] for y in range(ch))
                                check(name+'/suspended-text-visible-after-restore',lambda:None if any(bottom) else (_ for _ in ()).throw(AssertionError('pending VT text not rendered')))
                            runs[(width,height,scale,scenario,delayed)]={'meta':meta,'cpu_sha256':hashlib.sha256(cpu[2]).hexdigest(),
                                'reply':Path(str(prefix)+'.reply.bin').read_bytes().hex()}
                            captures.append({'id':name,'command':command,'environment':{k:env[k] for k in ['DISPLAY','SDL_VIDEODRIVER','SDL_VIDEO_X11_SCALING_FACTOR']},
                                'observed_at':datetime.now(timezone.utc).isoformat(),'native_png':str(prefix)+'-native.png','metrics':str(prefix)+'.json'})
                        except Exception as e:checks.append({'id':name+'/scenario','passed':False,'cause':str(e)})
                        finally:
                            Path(str(prefix)+'.release').touch()
                            if process:
                                try:code=process.wait(timeout=5)
                                except subprocess.TimeoutExpired:process.terminate();code=process.wait(timeout=5)
                                check(name+'/cleanup',lambda:eq(code,0))
        for (width,height,scale,scenario,delayed),run in runs.items():
            if delayed:continue
            other=runs.get((width,height,scale,scenario,1))
            if other:check(f'{width}x{height}-s{scale}-{scenario}/delayed-equivalence',lambda:eq(
                (run['cpu_sha256'],run['reply'],run['meta']['cursor']),
                (other['cpu_sha256'],other['reply'],other['meta']['cursor'])))
        if args.client:
            # Launch the actual CLI and close it through the native desktop.
            prefix=args.output/'production-cli';env=dict(os.environ,DISPLAY=':'+display_number,SDL_VIDEODRIVER='x11',SDL_VIDEO_X11_SCALING_FACTOR='1.5')
            reply_file=Path(str(prefix)+'.input.bin')
            command=[str(args.client.resolve()),'--replay',str(text.resolve()),'--replies',str(reply_file)]
            with prefix.with_suffix('.log').open('wb') as log:client=subprocess.Popen(command,env=env,stdout=log,stderr=log)
            try:
                window=wait(lambda:next(iter(terminal_windows(connection)),None),client,'production CLI')
                from Xlib import XK,protocol
                from Xlib.ext import xtest
                geometry=window.get_geometry();before=settled_native(window,geometry.width,geometry.height,connection,client,'CLI first complete text frame')
                png(Path(str(prefix)+'-before-tiny.png'),geometry.width,geometry.height,before)
                window.configure(width=8,height=8);connection.sync();time.sleep(.1)
                check('production-cli/native-tiny-alive',lambda:eq(client.poll(),None))
                window.set_input_focus(X.RevertToParent,X.CurrentTime)
                code=connection.keysym_to_keycode(XK.string_to_keysym('a'))
                xtest.fake_input(connection,X.KeyPress,code);xtest.fake_input(connection,X.KeyRelease,code);connection.sync();time.sleep(.2)
                window.configure(width=geometry.width,height=geometry.height);connection.sync()
                rgb=settled_native(window,geometry.width,geometry.height,connection,client,'CLI restored original pixels',before)
                check('production-cli/native-tiny-restores-pixels',lambda:eq(before,rgb))
                png(Path(str(prefix)+'-native.png'),geometry.width,geometry.height,rgb)
                close=protocol.event.ClientMessage(window=window,client_type=connection.intern_atom('WM_PROTOCOLS'),
                    data=(32,[connection.intern_atom('WM_DELETE_WINDOW'),X.CurrentTime,0,0,0]))
                window.send_event(close,event_mask=0);connection.sync()
                code=client.wait(timeout=5)
                check('production-cli/native-close',lambda:eq(code,0))
                check('production-cli/native-key-no-duplicate',lambda:eq(reply_file.read_bytes(),b'a'))
            except Exception as error:
                checks.append({'id':'production-cli/scenario','passed':False,'cause':str(error)})
            finally:
                if client.poll() is None:client.terminate()
                client.wait(timeout=5)
            captures.append({'id':'production-cli','command':command,'observed_at':datetime.now(timezone.utc).isoformat(),
                'native_png':str(prefix)+'-native.png','result':'native window captured; process reaped'})
    finally:
        if connection:connection.close()
        server.terminate();server.wait(timeout=5)
    failed=[c for c in checks if not c['passed']]
    result={'observed_at':datetime.now(timezone.utc).isoformat(),'executed':len(checks),'failed':len(failed),'skipped':0,
        'checks':checks,'captures':captures,'coverage':'native SDL X11/Xvfb 100%/150%; no physical multi-monitor or Wayland claim',
        'all_owned_processes_reaped':True}
    (args.output/'report.json').write_text(json.dumps(result,indent=2)+'\n')
    (output_root/'latest-run.json').write_text(json.dumps({'report':str(args.output/'report.json'),
        'sha256':hashlib.sha256((args.output/'report.json').read_bytes()).hexdigest()})+'\n')
    print(f"SDL matrix: {len(checks)-len(failed)}/{len(checks)} passed; {len(failed)} failed; 0 skipped; {len(captures)} captures")
    for f in failed[:8]:print(f['id'],f['cause'])
    print('Full report:',args.output/'report.json')
    return bool(failed)


if __name__=='__main__':raise SystemExit(main())
