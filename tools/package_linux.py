#!/usr/bin/env python3
"""Assemble the Linux x86-64 bundle from an already verified CMake build.

Only SDL3, SDL3_ttf and libssh2 are bundled. Every other resolved runtime
library is an explicit Debian system baseline in the generated manifest.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tarfile


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,required=True)
    parser.add_argument('--sdk',type=Path,required=True)
    parser.add_argument('--work',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    assert platform.system()=='Linux' and platform.machine()=='x86_64'
    source=Path(__file__).resolve().parents[1]
    args.work.mkdir(parents=True,exist_ok=True);args.output.mkdir(parents=True,exist_ok=True)
    stage=args.work.resolve()/'sixel-term-linux-x86_64'
    if stage.exists():raise RuntimeError('Choose a fresh package work directory')
    subprocess.run(['cmake','--install',str(args.build.resolve()),'--prefix',str(stage)],check=True)
    (stage/'libexec').mkdir();(stage/'lib').mkdir();(stage/'notices').mkdir()
    (stage/'bin/sixel-term').replace(stage/'libexec/sixel-term')
    shutil.copy2(source/'tools/sixel-term-launcher.sh',stage/'bin/sixel-term');(stage/'bin/sixel-term').chmod(0o755)
    env=dict(os.environ,LD_LIBRARY_PATH=str(args.sdk.resolve()/'usr/lib/x86_64-linux-gnu'))
    listing=subprocess.check_output(['ldd',str(stage/'libexec/sixel-term')],env=env,text=True)
    assert 'not found' not in listing
    resolved={match[1]:Path(match[2]) for match in re.finditer(r'^\s*(\S+) => (\S+) \(',listing,re.M)}
    bundled={'libSDL3.so.0':'libsdl3-0','libSDL3_ttf.so.0':'libsdl3-ttf0','libssh2.so.1':'libssh2-1t64'}
    libraries=[];baseline=[]
    for soname,path in sorted(resolved.items()):
        if soname in bundled:
            shutil.copy2(path.resolve(),stage/'lib'/soname)
            package=bundled[soname]
            notice=args.sdk/'usr/share/doc'/package/'copyright'
            if not notice.exists():notice=Path('/usr/share/doc')/package/'copyright'
            assert notice.exists(),str(notice)
            shutil.copy2(notice,stage/'notices'/(package+'.copyright'))
            libraries.append(dict(soname=soname,sha256=digest(stage/'lib'/soname),package=package))
        else:
            normalized=Path('/usr')/str(path).lstrip('/') if str(path).startswith('/lib/') else path
            lookup=subprocess.run(['dpkg-query','-S',str(normalized)],capture_output=True,text=True)
            package=lookup.stdout.split(': ',1)[0] if lookup.returncode==0 else None
            version=subprocess.check_output(['dpkg-query','-W','-f=${Version}',package],text=True) if package else None
            baseline.append(dict(soname=soname,package=package,version=version))
    assert len(libraries)==3
    shutil.copy2(source/'LICENSE',stage/'notices/LICENSE.sixel-term')
    shutil.copy2(source/'assets/fonts/LICENSE.dejavu',stage/'notices/LICENSE.dejavu')
    shutil.copy2(source/'docs/decoder-provenance.md',stage/'notices/decoder-provenance.md')
    (stage/'notices/xterm-adaptations').mkdir()
    for name in ('sixel.c','sixel.h','palette.c','palette.h'):
        shutil.copy2(source/'src/sixel'/name,stage/'notices/xterm-adaptations'/name)
    (stage/'README.md').write_text((source/'docs/linux-delivery.md').read_text().replace('(ssh.md)','(docs/ssh.md)'))
    (stage/'docs').mkdir()
    for name in ('ssh.md','linux-delivery.md','linux-workflow.md'):
        shutil.copy2(source/'docs'/name,stage/'docs'/name)
    metadata=dict(observedAt=datetime.now(timezone.utc).isoformat(),platform='Debian 13 Linux x86-64; glibc 2.41 baseline',bundled=libraries,systemBaseline=baseline,systemLoader='/lib64/ld-linux-x86-64.so.2',scope='Client, font and three direct runtime libraries; si, Xsixel, Window Maker and test sshd are remote prerequisites, not client bundle contents')
    (stage/'runtime-dependencies.json').write_text(json.dumps(metadata,indent=2)+'\n')
    files=[dict(path=str(p.relative_to(stage)),bytes=p.stat().st_size,sha256=digest(p)) for p in sorted(stage.rglob('*')) if p.is_file()]
    (stage/'SHA256SUMS').write_text(''.join(x['sha256']+'  '+x['path']+'\n' for x in files))
    archive=args.output.resolve()/'sixel-term-linux-x86_64.tar.gz'
    with tarfile.open(archive,'w:gz') as tar:tar.add(stage,arcname=stage.name)
    (args.output/'sixel-term-linux-x86_64.sha256').write_text(digest(archive)+'  '+archive.name+'\n')
    (args.work/'assembly.json').write_text(json.dumps(dict(archive=str(archive),sha256=digest(archive),files=files,dependencies=metadata),indent=2)+'\n')
    print(json.dumps(dict(archive=str(archive),bytes=archive.stat().st_size,sha256=digest(archive),bundled=len(libraries),baseline=len(baseline))))


if __name__=='__main__':main()
