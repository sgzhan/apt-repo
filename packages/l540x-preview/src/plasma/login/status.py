#!/usr/bin/python3
"""Use only sampled completions of KWin's own framebuffers. Never read display pixels."""
import hashlib
import json
import os
from pathlib import Path
import re
import statistics
import subprocess as sp
import sys

EVENT = re.compile(
    r'^L540 flip event=(\d+) seq=(\d+) us=(\d+) crtc=(\d+) fb=(\d+) active=(\d+) '
    r'size=(\d+)x(\d+) clock=(\d+) totals=(\d+)x(\d+) pitch=(\d+) fmt=([a-f0-9]+) '
    r'modifier=([a-f0-9]+) planes=(\d+) offset=(\d+) same_gbm=([01])$', re.M)


def summarize(kwin, support='', plasma='', xwayland=''):
    samples = [tuple(int(x, 16 if i in (12, 13) else 10) for i, x in enumerate(m))
               for m in EVENT.findall(kwin)]
    n = len(samples)
    lines = set(support.splitlines())
    composite = {'Compositing is active', 'OpenGL platform interface: EGL',
                 'OpenGL renderer string: Maleoon 910', 'OpenGL vendor string: HUAWEI',
                 'OpenGL version string: OpenGL ES 3.2 B250'} <= lines
    shell = bool(re.search(r'GL_RENDERER:\s+Maleoon 910\s*$', plasma, re.M))
    x11 = 'glamor: Using GBM backend' in xwayland and 'GLX: Initialized glamor GL provider' in xwayland
    matched = sum(r[4] != 0 and r[4] == r[5] for r in samples)
    direct = sum(r[16] for r in samples)
    malformed = kwin.count('L540 flip ') - n
    modes = {r[6:11] for r in samples}
    layouts = {r[11:16] for r in samples}
    valid_mode = modes == {(2160, 1440, 317376, 2320, 1520)}
    valid_layout = layouts == {(8704, 0x34325258, 0, 1, 0)}
    ar = (8704, 0x34325241, 0, 1, 0)
    xr = (8704, 0x34325258, 0, 1, 0)
    imported = sum(r[11:16] == ar and r[4] and r[4] == r[5] and r[16] for r in samples)
    composited = sum(r[11:16] == xr and r[4] and r[4] == r[5] and r[16] for r in samples)
    rates, cadence = [], []
    discontinuities = 0
    for old, new in zip(samples, samples[1:]):
        dt = new[2] - old[2]
        count = new[0] - old[0]
        seq = (new[1] - old[1]) & 0xffffffff
        if dt <= 0 or old[3] != new[3] or not 0 < count <= seq < (1 << 31):
            discontinuities += 1
            continue
        rates.append(1e6 * seq / dt)
        cadence.append(1e6 * count / dt)
    hz = round(statistics.median(rates), 3) if rates else None
    rotating = len({r[4] for r in samples}) > 1 and len({r[3] for r in samples}) == 1
    panel = (n >= 6 and rotating and not malformed and not discontinuities
             and matched == n and valid_mode and hz is not None and 89 <= hz <= 91)
    verified = (panel and composite and 'Refresh Rate: 90000' in lines and
                direct == n and imported + composited == n)
    return dict(kwin_maleoon=composite, plasma_maleoon=shell, xwayland_glamor=x11,
                registered_frames_verified=verified, client_ar24_samples=imported,
                compositor_xr24_samples=composited,
                direct_client_scanout_observed=verified and imported >= 2,
                kwin_reports_90hz='Refresh Rate: 90000' in lines,
                sampled_completions=n, distinct_framebuffers=len({r[4] for r in samples}),
                framebuffer_rotation_observed=rotating, active_fb_matches=matched, unconfirmed=malformed,
                same_gbm_objects=direct, mode_2160x1440_90=valid_mode,
                xr24_linear_8704=valid_layout, sequence_discontinuities=discontinuities,
                median_vblank_hz=hz, median_completions_per_sec=round(statistics.median(cadence),3) if cadence else None,
                panel_events_consistent=panel, kwin_to_kms_same_gbm=(
                    panel and valid_layout and composite and direct == n and 'Refresh Rate: 90000' in lines),
                visual_confirmation_required=True)


def latest(kwin, startup='', plasma='', xwayland='', live=''):
    """Only a timing change starts a new window. Never discard errors within a mode."""
    report = summarize(kwin, startup, plasma, xwayland)
    report['frame_source'] = ('registered-fb-v1' if 'L540 driver sample=registered-fb-v1' in kwin
                              else 'kwin-object' if 'L540 flip ' in kwin else 'unavailable')
    report['support_source'] = 'login_snapshot'
    report['session_completions'] = report['sampled_completions']
    report['session_unconfirmed'] = report['unconfirmed']
    report['startup_reported_90hz'] = report['kwin_reports_90hz']
    if not live:
        return report

    old = None
    transitions = begin = end = 0
    for m in EVENT.finditer(kwin):
        mode = m.groups()[6:11]
        if old is not None and old != mode:
            # Include any invalid or unconfirmed samples between the two modes.
            begin = end
            transitions += 1
        old, end = mode, m.end()
    report.update(summarize(kwin[begin:], live, plasma, xwayland))
    report.update(support_source='live_kwin', observed_mode_changes=transitions)
    return report


def live_support(base):
    """Query the unique bus peer writing this record, never auto-start an application."""
    runtime = Path('/run/user') / str(os.getuid())
    bus = runtime / 'bus'
    if not bus.is_socket() or bus.is_symlink() or bus.stat().st_uid != os.getuid():
        return ''
    env = dict(HOME=str(Path.home()), PATH='/usr/bin:/bin', LANG='C.UTF-8',
               XDG_RUNTIME_DIR=str(runtime), DBUS_SESSION_BUS_ADDRESS='unix:path='+str(bus))

    def call(*args):
        return sp.check_output(args, env=env, timeout=3, stderr=sp.DEVNULL,
                               text=True, errors='replace').strip()

    def dbus(method, name):
        return call('/usr/bin/gdbus', 'call', '--session', '--dest', 'org.freedesktop.DBus',
                    '--object-path', '/org/freedesktop/DBus',
                    '--method', 'org.freedesktop.DBus.'+method, name)

    token = dbus('GetNameOwner', 'org.kde.KWin')
    match = re.fullmatch(r"\('(:\d+\.\d+)',\)", token)
    if not match:
        return ''
    owner = match[1]
    pid = re.fullmatch(r'\(uint32 ([1-9]\d*),\)', dbus('GetConnectionUnixProcessID', owner))
    if not pid:
        return ''
    proc = Path('/proc') / pid[1]
    exe = ('/usr/lib/l540x-plasma/kwin/kwin_wayland'
           if Path('/usr/lib/l540x-plasma/kwin').is_dir() else '/usr/bin/kwin_wayland')
    running = os.readlink(proc/'exe')
    if exe == '/usr/bin/kwin_wayland':
        if not re.fullmatch(re.escape(str(runtime)) + r'/l540x\.[a-z0-9_]{8}/kwin_wayland', running):
            return ''
        with (proc/'exe').open('rb') as a, Path(exe).open('rb') as b:
            if hashlib.file_digest(a, 'sha256').digest() != hashlib.file_digest(b, 'sha256').digest():
                return ''
        caps = re.findall(r'^(?:CapPrm|CapEff):\s*([0-9a-f]+)$', (proc/'status').read_text(), re.M)
        if len(caps) != 2 or any(int(x, 16) for x in caps):
            return ''
    elif running not in (exe, exe+' (deleted)'):
        return ''
    if (proc.stat().st_uid != os.getuid()
            or (base/'kwin.log').is_symlink() or not (proc/'fd/2').samefile(base/'kwin.log')):
        return ''
    support = call('/usr/lib/qt5/bin/qdbus', owner, '/KWin', 'supportInformation')
    if dbus('GetNameOwner', 'org.kde.KWin') != token:
        return ''
    lines = [x for x in support.splitlines() if x.startswith((
        'Geometry: ', 'Refresh Rate: ', 'Compositing is', 'OpenGL platform interface: ',
        'OpenGL renderer string: ', 'OpenGL vendor string: ', 'OpenGL version string: '))]
    if sum(x.startswith('Refresh Rate: ') for x in lines) != 1:
        return 'ambiguous live outputs'
    return '\n'.join(lines)


def read(path):
    if not path.is_file() or path.is_symlink() or path.stat().st_uid != os.getuid():
        return ''
    with path.open('rb') as f:
        # Keep memory use bounded for long-lived sessions.
        if path.stat().st_size > 8388608:
            f.seek(-8388608, 2)
            f.readline()
        return f.read().decode(errors='replace')


def main():
    state = Path.home() / '.local/state/l540x-plasma'
    base = max((p for p in state.glob('run.????????') if p.is_dir() and not p.is_symlink()
                and p.stat().st_uid == os.getuid()), key=lambda p: p.stat().st_mtime_ns, default=None)
    if base is None:
        sys.exit('No Plasma login record yet')
    try:
        live = live_support(base)
    except (OSError, sp.SubprocessError):
        live = ''
    report = latest(*(read(base/name) for name in ('kwin.log', 'support', 'plasma.log', 'xwayland.log')), live=live)
    print(json.dumps(dict(session=base.name, **report), indent=2))


if __name__ == '__main__':
    main()
