#!/usr/bin/python3 -I
"""Private L540x KWin session on Debian 12. Only a local PAM login may take the seat."""
from pathlib import Path
import hashlib
import json
import os
import pwd
import re
import stat
import subprocess as sp
import sys
import tempfile
import time

L = Path('/usr/lib/l540x-plasma')
STOCK = not (L / 'kwin').exists()
SERVER = L / ('driver' if STOCK else 'server')
COMPOSITOR = Path('/usr/bin/kwin_wayland') if STOCK else L / 'kwin/kwin_wayland'
HOME = Path.home()
D = HOME / '.local/opt/l540x-vulkan'
UID = os.getuid()
STATE = HOME / '.local/state/l540x-plasma'
RUNTIME = Path(f'/run/user/{UID}')
DEBIAN = '/usr/lib/aarch64-linux-gnu/libexec/plasma-dbus-run-session-if-needed'


def need(ok, reason):
    if not ok:
        raise SystemExit('L540x Plasma: ' + str(reason))


def safe(directory):
    directory.mkdir(parents=True, exist_ok=True, mode=0o700)
    st = directory.lstat()
    need(stat.S_ISDIR(st.st_mode) and st.st_uid == UID and not st.st_mode & 0o077, directory)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def stock_files():
    """Allow Debian 5.27 security updates without embedding a KWin build."""
    files = {'kwin-wayland': COMPOSITOR,
             'kwin-common': Path('/usr/lib/aarch64-linux-gnu/libkwin.so.5').resolve(strict=True)}
    versions = set()
    for package, file in files.items():
        out = sp.check_output(['/usr/bin/dpkg-query', '-W', '-f=${Status} ${Architecture} ${Version}',
                               package], text=True, timeout=5)
        match = re.fullmatch(r'install ok installed arm64 (4:5\.27\.[0-9]+[^\s]*)', out)
        need(match, 'requires installed Debian 12 arm64 KWin 5.27')
        versions.add(match[1])
        # Local integrity check only. APT authenticates the Debian archive.
        md5 = Path('/var/lib/dpkg/info') / (package + '.md5sums')
        entries = [line.split() for line in md5.read_text().splitlines()]
        with file.open('rb') as f:
            pair = [hashlib.file_digest(f, 'md5').hexdigest(), str(file.relative_to('/'))]
        need(pair in entries, 'modified ' + package)
    need(len(versions) == 1, 'finish upgrading kwin-wayland and kwin-common')
    expected = {'clean.so','kms.so','libgbm.so.1','libEGL.so.1','node.so'}
    for line in (SERVER/'driver.sha256').read_text().splitlines():
        sha, name = line.split()
        need(name in expected and not (SERVER/name).is_symlink() and digest(SERVER/name)==sha, name)
        expected.remove(name)
    need(not expected and (SERVER/'abi').read_text().strip() == '1', 'driver ABI or manifest')
    print('Debian KWin', versions.pop(), 'and L540x driver ABI 1 verified', flush=True)


def verify():
    for row in (L / 'files.sha256').read_text().splitlines():
        expected, name = row.split()
        need(digest(L / name) == expected, name)
    for row in (L / 'required.sha256').read_text().splitlines():
        expected, name = row.split()
        path = D / name
        st = path.lstat()
        need(stat.S_ISREG(st.st_mode) and st.st_uid == UID and not st.st_mode & 0o022
             and digest(path) == expected, name)
    for path in (COMPOSITOR, Path('/usr/bin/kwin_wayland_wrapper'),
                 Path('/usr/bin/startplasma-wayland'), Path('/usr/bin/Xwayland'),
                 Path('/usr/bin/plasmashell'), Path('/usr/lib/qt5/bin/qdbus'), Path(DEBIAN)):
        need(path.is_file() and os.access(path, os.X_OK), path)
    for path in ('/dev/hvgr0', '/dev/dri/renderD128'):
        need(Path(path).is_char_device() and os.access(path, os.R_OK | os.W_OK), path)
    if STOCK:
        stock_files()
    else:
        need((L / 'kwin/libkwin.so.5').is_file(), 'KWin library')
    need(Path('/sys/class/dmi/id/product_name').read_text().strip() == 'HUAWEI QingYun L540x-A101', 'model')
    drm = Path('/sys/class/drm')
    need((drm / 'card0/device/driver').resolve(strict=True).name == 'hisi-dpu-drm', 'DPU')
    need((drm / 'card0-DP-1/status').read_text().strip() == 'connected', 'internal panel')
    need('2160x1440' in (drm / 'card0-DP-1/modes').read_text().splitlines(), 'panel modes')
    for node in drm.glob('card0-*/status'):
        if node.parent.name != 'card0-DP-1':
            need(node.read_text().strip() == 'disconnected', 'disconnect external monitor for this test')
    if not STOCK:
        version = sp.check_output(['/usr/bin/dpkg-query', '-W', '-f=${Version}', 'kwin-wayland'], text=True)
        need(version == '4:5.27.5-3', 'KWin needs a matching rebuild for ' + version)


def props(action, target, keys):
    out = sp.check_output(['/usr/bin/loginctl', '--no-pager', action, target,
                           *['--property=' + k for k in keys]], text=True, timeout=4)
    return dict(row.split('=', 1) for row in out.splitlines() if '=' in row)


def seat(e):
    session = e.get('XDG_SESSION_ID', '')
    vt = e.get('XDG_VTNR', '')
    need(e.get('XDG_SESSION_TYPE') == 'wayland' and e.get('XDG_SEAT') == 'seat0'
         and e.get('XDG_RUNTIME_DIR') == str(RUNTIME)
         and re.fullmatch('/org/freedesktop/DisplayManager/Seat[0-9]+', e.get('XDG_SEAT_PATH', ''))
         and re.fullmatch('[1-9][0-9]?', vt) and re.fullmatch('[a-z]?[0-9]+', session)
         and not any(e.get(k) for k in ('SSH_CONNECTION','SSH_TTY','DISPLAY','WAYLAND_DISPLAY')),
         'requires a new local LightDM Wayland login')
    need(RUNTIME.is_dir(), 'runtime')
    safe(RUNTIME)
    required = dict(Id=session, Seat='seat0', User=str(UID), Class='user', Remote='no',
                    Service='lightdm', Type='wayland', VTNr=vt)
    for _ in range(40):
        state = props('show-session', 'self', [*required, 'Active'])
        need(all(state.get(k) == v for k, v in required.items()), 'PAM seat identity')
        if state.get('Active') == 'yes' and props('show-seat', 'seat0', ['ActiveSession']).get('ActiveSession') == session:
            break
        time.sleep(.2)
    else:
        need(False, 'no active local seat')
    others = props('show-user', str(UID), ['Sessions']).get('Sessions', '').split()
    for sid in others:
        if sid == session:
            continue
        other = props('show-session', sid, ['Class', 'Type', 'State'])
        need(not (other.get('Class') == 'user' and other.get('Type') in ('wayland', 'x11')
                  and other.get('State') != 'closing'), 'log out of the other graphical session first')


def session_kwin(r):
    """Use Debian's exact bytes as an ordinary user. Never transport file capabilities."""
    target = r / 'kwin_wayland'
    with COMPOSITOR.open('rb') as src, target.open('xb') as dst:
        dst.write(src.read())
    target.chmod(0o500)
    st = target.lstat()
    need(stat.S_ISREG(st.st_mode) and st.st_uid == UID and stat.S_IMODE(st.st_mode) == 0o500
         and 'security.capability' not in os.listxattr(target) and os.access(target, os.X_OK)
         and digest(target) == digest(COMPOSITOR), 'unprivileged Debian KWin copy')
    return target


def drivers(r):
    if STOCK:
        session_kwin(r)
    vendor = D / 'dma-lab/vendor'
    lab = D / 'wayland-lab'
    for sub in ('gpu', 'x', 'qt', 'client'):
        (r / sub).mkdir(mode=0o700)
    for lib in ('libGFX_hisi.so.0', 'libGLESv2.so.2', 'libGLESv1_CM.so.1'):
        (r / 'gpu' / lib).symlink_to(vendor / 'libGFX_hisi.so.0.8.0')
    (r / 'x/libEGL.so.1').symlink_to(vendor / 'libGFX_hisi.so.0.8.0')
    for lib in ('libwayland-client.so.0', 'libffi.so.6', 'libc_secshared.so'):
        (r / 'gpu' / lib).symlink_to(vendor / lib)
    for lib in ('libhvgr.so', 'libbishenggpucompiler_v200.so.15'):
        (r / 'gpu' / lib).symlink_to(D / lib)
    for lib in ('libQt5Gui.so.5', 'libQt5Quick.so.5'):
        (r / 'qt' / lib).symlink_to(lab / 'apps/runtime/usr/qtgles' / lib)
    (r / 'client/libEGL.so.1').symlink_to(lab / 'apps/bin/client/libEGL.so.1')
    icd = dict(file_format_version='1.0.0',
               ICD=dict(library_path=str(r / 'gpu/libhvgr.so'), api_version='1.2.131'))
    (r / 'maleoon.json').write_text(json.dumps(icd))
    (r / 'ready').touch(mode=0o600)


def dependencies(r):
    kwin_libs = ([] if STOCK else [L / 'kwin']) + [SERVER, r / 'qt']
    kwin_preload = ['kms.so', 'libgbm.so.1', 'libEGL.so.1', 'node.so', 'clean.so'] if STOCK else ['node.so']
    for executable, libs, preload in (
            (r / 'kwin_wayland' if STOCK else COMPOSITOR, kwin_libs, [SERVER/name for name in kwin_preload]),
            ('/usr/bin/Xwayland', [r / 'x', SERVER], []),
            ('/usr/bin/plasmashell', [r / 'client', r / 'qt'], ['libwayland-egl.so.1', r / 'client/libEGL.so.1'])):
        env = dict(PATH='/usr/bin:/bin', LC_ALL='C',
                   LD_LIBRARY_PATH=':'.join(map(str, [*libs, r / 'gpu'])),
                   LD_PRELOAD=':'.join(map(str, ['libffi.so.8', *preload])))
        # --list reports missing dependencies without starting a compositor.
        result = sp.run(['/lib/ld-linux-aarch64.so.1', '--list', str(executable)], env=env,
                        text=True, stdout=sp.PIPE, stderr=sp.STDOUT, timeout=6)
        need(result.returncode == 0 and 'not found' not in result.stdout and 'cannot be preloaded' not in result.stdout,
             result.stdout[-1500:])
        need(str(r / 'gpu') in result.stdout, 'no B250 dependencies')
        if str(executable).endswith('kwin_wayland'):
            if STOCK:
                paths = re.findall(r'libkwin\.so\.5 => (\S+) ', result.stdout)
                need(len(paths)==1 and Path(paths[0]).samefile('/usr/lib/aarch64-linux-gnu/libkwin.so.5'),
                     'KWin must use the distribution libkwin')
                need(all(str(SERVER/name) in result.stdout for name in kwin_preload), 'missing panel driver')
                # --list alone cannot detect secure-execution mode on the final exec.
                # No display, session bus, device ownership or user profile needed.
                probe = dict(env, HOME=str(r), XDG_RUNTIME_DIR=str(r), XDG_CONFIG_HOME=str(r),
                             WAYLAND_DISPLAY='none', L540X_PANEL_DRIVER='1',
                             L540_KWIN_NODE='1', LAB_LINEAR='1', KWIN_COMPOSE='O2ES')
                run = sp.run([str(executable), '--version'], env=probe, cwd=r, timeout=8,
                             text=True, stdout=sp.PIPE, stderr=sp.STDOUT)
                need(run.returncode == 0 and 'cannot be preloaded' not in run.stdout
                     and 'L540 driver sample=registered-fb-v1' in run.stdout.splitlines()
                     and re.search(r'(?m)^kwin 5\.27\.', run.stdout),
                     'KWin driver did not load on exec: ' + run.stdout[-650:])
                print('Unprivileged Debian KWin exec and panel driver verified', flush=True)
            else:
                need(str(L / 'kwin/libkwin.so.5') in result.stdout, 'wrong KWin')
        print('Libraries verified for', Path(executable).name, flush=True)


def input_method(profile, env):
    # Copy only the list of input methods once. Rime dictionaries are never read here.
    original = HOME / '.config/fcitx5/profile'
    desktop = Path('/usr/share/applications/org.fcitx.Fcitx5.desktop')
    if not original.is_file() or not desktop.is_file() or original.is_symlink():
        return
    info = original.lstat()
    if info.st_uid != UID or info.st_size > 65536:
        return
    data = original.read_bytes()
    if b'Name=rime' not in data.splitlines() or not Path('/usr/share/fcitx5/inputmethod/rime.conf').is_file():
        return
    safe(profile / 'fcitx5')
    settings = profile / 'fcitx5/profile'
    if not settings.exists():
        with settings.open('xb') as f:
            f.write(data)
    kwin = profile / 'kwinrc'
    if not kwin.exists():
        with kwin.open('x') as f:
            f.write('[Wayland]\nInputMethod=' + str(desktop) + '\n')
    if not kwin.is_symlink() and ('InputMethod=' + str(desktop)) in kwin.read_text().splitlines():
        duplicate = profile / 'autostart/im-launch.desktop'
        if not duplicate.exists():
            with duplicate.open('x') as f:
                f.write('[Desktop Entry]\nType=Application\nName=im-launch\nHidden=true\n')
        env.update(XMODIFIERS='@im=fcitx', GTK_IM_MODULE='fcitx', QT_IM_MODULE='fcitx')


def environment(run, log):
    profile = HOME / '.config/l540x-plasma'
    safe(profile)
    safe(profile / 'autostart')
    for filename, default in [('startkderc', '[General]\nsystemdBoot=false\n'),
                              ('ksplashrc', '[KSplash]\nEngine=none\nTheme=None\n')]:
        path = profile / filename
        if not path.exists():
            with path.open('x') as f:
                f.write(default)
        need(not path.is_symlink() and path.is_file(), path)
    source = Path('/etc/xdg/autostart/org.kde.plasmashell.desktop').read_text()
    need(source.count('Exec=/usr/bin/plasmashell\n') == 1, 'Plasma startup changed')
    dest = profile / 'autostart/org.kde.plasmashell.desktop'
    entry = source.replace('Exec=/usr/bin/plasmashell\n', 'Exec=/usr/lib/l540x-plasma/bin/plasmashell\n')
    if not dest.exists():
        with dest.open('x') as f:
            f.write(entry)
    need(not dest.is_symlink() and dest.read_text() == entry, 'check Plasma autostart')
    watch = profile / 'autostart/l540x-panel-observer.desktop'
    if not watch.exists():
        with watch.open('x') as f:
            f.write('[Desktop Entry]\nName=L540x KWin mode check\nType=Application\nOnlyShowIn=KDE;\n'
                    'Exec=/usr/lib/l540x-plasma/observe\nX-KDE-autostart-phase=1\nNoDisplay=true\n')
    env = dict(os.environ)
    for key in tuple(env):
        if key.startswith(('LD_', 'KWIN_', 'LAB_', 'QT_QUICK_', 'QSG_', 'LIBGL_', 'VK_', 'L540')) or key in (
                'XAUTHORITY', 'QT_QPA_PLATFORM', 'QT_PLUGIN_PATH', 'QT_STYLE_OVERRIDE',
                'MESA_LOADER_DRIVER_OVERRIDE', 'GALLIUM_DRIVER', 'XDG_DATA_HOME', 'QT_QPA_PLATFORMTHEME'):
            del env[key]
    env.update(PATH=f'{L}/bin:/usr/local/bin:/usr/bin:/bin', QT_SELECT='qt5',
               XDG_DATA_DIRS=f'{L}/share:' + (env.get('XDG_DATA_DIRS') or '/usr/local/share:/usr/share'),
               XDG_CONFIG_HOME=str(profile), XDG_CURRENT_DESKTOP='KDE', XDG_SESSION_DESKTOP='KDE',
               L540X_RUN=str(run), L540X_LOG=str(log))
    input_method(profile, env)
    return env


def main():
    os.umask(0o077)
    need(UID > 0 and UID == os.geteuid() and os.getgid() == os.getegid()
         and pwd.getpwuid(UID).pw_dir == str(HOME)
         and re.fullmatch('/home/[a-zA-Z0-9_.-]+', str(HOME)), 'unprivileged local account')
    os.environ['PATH'] = '/usr/bin:/bin'
    if sys.argv[1:] == ['--status']:
        os.execv('/usr/bin/python3', ['python3', '-I', str(L / 'status.py')])
    if sys.argv[1:] == ['--check']:
        verify()
        with tempfile.TemporaryDirectory(prefix='l540x.', dir=RUNTIME if RUNTIME.is_dir() else None) as tmp:
            r = Path(tmp)
            drivers(r)
            dependencies(r)
        print('Ready for a local login test. No DRM master or input devices opened.')
        return
    need(len(sys.argv) == 1, 'expected --check, --status or no arguments')
    seat(os.environ)
    verify()
    safe(STATE)
    log = Path(tempfile.mkdtemp(prefix='run.', dir=STATE))
    with (log / 'session.log').open('x') as session_log:
        os.dup2(session_log.fileno(), 1)
        os.dup2(session_log.fileno(), 2)
    with tempfile.TemporaryDirectory(prefix='l540x.', dir=RUNTIME) as tmp:
        run = Path(tmp)
        drivers(run)
        dependencies(run)
        env = environment(run, log)
        print('Local DP-1 KWin session', flush=True)
        exitcode = sp.call([DEBIAN, '/usr/bin/startplasma-wayland'], env=env, cwd=HOME)
        print('Plasma exit', exitcode, flush=True)
        raise SystemExit(exitcode)


if __name__ == '__main__':
    main()
