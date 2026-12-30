#!/usr/bin/python3
"""Static, unprivileged checks for both halves of a Debian KWin deployment."""
from pathlib import Path
import hashlib
import subprocess as sp
import sys

def check(ok, msg):
    if not ok:
        raise ValueError(msg)

def children(p, names):
    check({f.name for f in p.iterdir()} == set(names.split()), p)

root = Path(sys.argv[1]).resolve(strict=True)
check(root.is_dir(), 'use dpkg-deb -R into a disposable root first')
control = (root/'DEBIAN/control').read_text().splitlines()
name, = [line.split()[1] for line in control if line.startswith('Package: ')]
check(name in ('l540x-plasma-driver','l540x-plasma-session') and 'Architecture: arm64' in control, name)
children(root, 'usr DEBIAN')
children(root/'DEBIAN','md5sums control')
children(root/'usr/lib','l540x-plasma')
children(root/'usr/share/doc',name)
lib=root/'usr/lib/l540x-plasma'
allow=set()
def manifest(directory, basename):
    result=set()
    for row in (directory/basename).read_text().splitlines():
        sha, rel = row.split()
        f=directory/rel
        check(f.resolve(strict=True).is_relative_to(directory) and not f.is_symlink()
              and rel not in result and hashlib.sha256(f.read_bytes()).hexdigest()==sha, rel)
        result.add(rel)
    return result

driver=name.endswith('-driver')
if driver:
    children(root/'usr','lib share')
    children(root/'usr/share','doc')
    children(lib,'driver')
    children(lib/'driver','abi driver.sha256 libgbm.so.1 libEGL.so.1 clean.so kms.so node.so')
    check((lib/'driver/abi').read_text()=='1\n','ABI')
    allow={'driver/'+n for n in manifest(lib/'driver','driver.sha256')}
    check(len(allow)==5, 'incomplete module list')
else:
    children(root/'usr','lib share bin')
    children(root/'usr/bin','l540x-plasma l540x-gpu')
    children(root/'usr/share','doc wayland-sessions')
    children(root/'usr/share/wayland-sessions','l540x-plasma.desktop')
    children(lib, 'bin browser-env files.sha256 firefox firefox.sha256 gpu inner observe required.sha256 rt runtime.sha256 session.py share status.py wrap')
    children(lib/'bin','kwin_wayland Xwayland ksmserver plasmashell dolphin konsole kcalc kwrite systemsettings krunner spectacle')
    children(lib/'share/applications','l540x-firefox.desktop')
    text=(lib/'wrap').read_text()
    if 'Version: 0.2.0-1' in control:
        check('exec /usr/bin/kwin_wayland "$@"' in text, 'historical wrapper')
    else:
        check('cmp -s /usr/bin/kwin_wayland "$R/kwin_wayland"' in text
              and 'exec "$R/kwin_wayland" "$@"' in text
              and 'exec /usr/bin/kwin_wayland' not in text, 'verified session KWin')
    if 'Version: 0.2.0-4' in control:
        children(lib/'share','applications kwin')
        children(lib/'share/kwin','kwinrc')
        check((lib/'share/kwin/kwinrc').read_text() ==
              '[Plugins]\nblurEnabled=false\ncontrastEnabled=false\n', 'KWin fallback settings')
        check('  share/kwin/kwinrc\n' in (lib/'files.sha256').read_text() and
              'export XDG_CONFIG_DIRS=$L/share/kwin:${XDG_CONFIG_DIRS:-/etc/xdg}' in text and
              '/run/l540x-stock-effects' in text, 'KWin private config')
        check('-f /run/l540x-retain-panel' in text and '/run/l540x-full-repaint' in text and 'KWIN_USE_BUFFER_AGE=1 L540X_PANEL_RETAIN=1' in text
              and 'KWIN_USE_PARTIAL_UPDATE=0 KWIN_USE_BUFFER_AGE=0' in text and
              '/run/l540x-compose-only' in text, 'bounded preservation policy')
    check('--virtual' not in text and '--no-lockscreen' not in text, 'wrapper')
    check(hashlib.sha256((lib/'runtime.sha256').read_bytes()).hexdigest()==
          'a5fa25b5c8e86ab24a64ee45ffdcb64fbb00922dfed5b90d421380bfb15418ed', 'private browser runtime')
    allow=manifest(lib,'runtime.sha256')
    check(all(n.startswith('rt/') for n in allow), 'runtime scope')
    check({str(p.relative_to(lib)) for p in (lib/'rt').rglob('*') if p.is_file()}==allow,
          'runtime extras')
    for datafile in ('rt/gconv/gconv-modules','rt/gconv/gconv-modules.cache',
                     'rt/gconv/gconv-modules.d/gconv-modules-extra.conf'):
        allow.remove(datafile)
    manifest(lib,'files.sha256')
for f in root.rglob('*'):
    if f.is_symlink():
        check(not driver and not f.readlink().is_absolute() and f.resolve(strict=True).is_relative_to(lib), f)
        continue
    check((f.stat().st_mode & 0o6022)==0, f)
    if f.is_dir():
        check((f.stat().st_mode & 0o555)==0o555, f)
        continue
    check(f.is_file() and f.suffix not in ('.deb','.log','.key','.pem','.bin','.dtb','.efi'), f)
    data=f.read_bytes()
    check(b'PRIVATE KEY-----' not in data and b'/home/'+Path.home().name.encode()+b'/' not in data, f)
    if data.startswith(b'\x7fELF'):
        n=str(f.relative_to(lib))
        check(n in allow and data[4:6]==bytes((2,1)) and int.from_bytes(data[18:20],'little')==183, n)
        if driver:
            dynamic=sp.check_output(['readelf','-d',f])
            check(not any(x in dynamic for x in (b'RPATH',b'RUNPATH',b'libkwin',b'libQt')), n)
        allow.remove(n)
    if f.suffix=='.py':
        compile(data,str(f),'exec')
    if data.startswith(b'#!/bin/bash'):
        sp.run(['bash','-n',f],check=True)
check(not allow, 'missing ELF files')
sp.run(['sha256sum','-c','--quiet','driver.sha256' if driver else 'files.sha256'],
       cwd=lib/'driver' if driver else lib,check=True)
sp.run(['md5sum','-c','--quiet','DEBIAN/md5sums'],cwd=root,check=True)
print(name, 'passed file, ABI, links and payload checks')
