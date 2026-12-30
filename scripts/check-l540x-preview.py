#!/usr/bin/python3
"""Validate prebuilt preview inputs before key import. No network or installation."""
import hashlib
import io
import os
from pathlib import Path
import re
import subprocess as sp
import sys
import tarfile
import tempfile

S = Path(__file__).resolve().parent
P = S.parent / 'packages/l540x-preview'
glibc = {
    'glibc_2.41.orig.tar.xz': 'f24aa441021121a79266f0d75242706cab8843a47901fefe74527491807f1998',
    'glibc_2.41-12+deb13u6.dsc': '9d517f8d3de5e02723cae4a72cecb6716c12124650a1a5b64512cea6b5193bb3',
    'glibc_2.41-12+deb13u6.debian.tar.xz': '04dbed3792de0b90cef921e4c52720f62b1706703943dc3883d8249ecc2bf1e0',
}
names = {'l540x-plasma-session','l540x-plasma-driver','l540x-vdec-driver'}


def check(ok, error):
    if not ok:
        raise SystemExit('preview: ' + str(error))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def approved():
    files = {}
    for row in (S / 'l540x-preview.sha256').read_text().splitlines():
        match = re.fullmatch(r'([a-f0-9]{64})  ([a-zA-Z0-9._+/-]+)', row)
        check(match, 'invalid manifest')
        sha, rel = match.groups()
        path = P / rel
        check(rel not in files and path.resolve() == path and path.is_relative_to(P)
              and '..' not in Path(rel).parts and path.is_file(), rel)
        check(digest(path.read_bytes()) == sha, 'changed input ' + rel)
        files[rel] = path
    check(P.resolve() == P and all(not f.is_symlink() for f in P.rglob('*')), 'symlink')
    check({p for p in P.rglob('*') if p.is_file()} == set(files.values()), 'untracked input')
    return files


def inspect(files):
    checked = set()
    for rel, path in files.items():
        if not rel.startswith('pool/'):
            check(not path.name.endswith('.deb'), 'unexpected package')
            continue
        match = re.fullmatch(r'pool/(l540x-[a-z-]+)_(0\.2\.\d+-[1-9]\d*)_arm64\.deb', rel)
        check(match, rel)
        pkg, version = match.groups()
        check(pkg in names and pkg not in checked, pkg)
        checked.add(pkg)
        for key, value in [('Package', pkg), ('Architecture','arm64'), ('Version',version)]:
            check(sp.check_output(['dpkg-deb','-f',path,key], text=True).strip() == value, key)
        script = 'audit-vdec.py' if pkg == 'l540x-vdec-driver' else 'audit.py'
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / 'extract'
            sp.run(['dpkg-deb','-R',path,dest], check=True)
            sp.run([sys.executable,'-IB',P/'src/plasma/stock'/script,dest], check=True)
    check(checked == names, 'missing package')


def sources(site, files):
    # The existing stable publication already fetched these Debian sources.
    # Verify all three independently, without extracting arbitrary tar paths.
    legacy = list((site/'sources/l540x-wayland').glob('*/*_sources.tar'))
    check(len(legacy) == 1 and not legacy[0].is_symlink(), 'expected one stable source archive')
    dest = site/'sources/l540x-preview'
    dest.mkdir()
    out = dest/'l540x-preview_sources.tar'
    with tarfile.open(out, 'x', format=tarfile.GNU_FORMAT) as tar:
        def add(rel, data):
            info = tarfile.TarInfo('l540x-preview/' + rel)
            info.mode = 0o644
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        for rel, path in sorted(files.items()):
            if not rel.startswith('pool/'):
                add(rel,path.read_bytes())
        add('inputs.sha256',(S/'l540x-preview.sha256').read_bytes())
        with tarfile.open(legacy[0], 'r:') as src:
            for name, sha in sorted(glibc.items()):
                items = [m for m in src if m.name.endswith('/upstream/' + name)]
                check(len(items)==1 and items[0].isfile() and items[0].size < 24000000, name)
                data = src.extractfile(items[0]).read()
                check(digest(data)==sha, 'wrong glibc source ' + name)
                add('upstream/' + name, data)
    sums = [digest(out.read_bytes())+'  '+out.name]
    sums += [digest(p.read_bytes())+'  '+p.name for k,p in sorted(files.items()) if k.startswith('pool/')]
    (dest/'SHA256SUMS').write_text('\n'.join(sums)+'\n')
    print('preview release and source files validated')


if __name__ == '__main__':
    check(len(sys.argv)==2 and os.getuid()!=0, 'expected unprivileged build and site directory')
    os.umask(0o022)
    root = Path(sys.argv[1]).resolve(strict=True)
    check(root.is_dir() and root != Path('/') and (root/'sources').resolve()==root/'sources', root)
    inputs=approved()
    inspect(inputs)
    for stable in (root/'pool').glob('*/*.deb'):
        pkg=sp.check_output(['dpkg-deb','-f',stable,'Package'], text=True).strip()
        check(pkg not in names, 'preview package in stable')
    sources(root, inputs)
