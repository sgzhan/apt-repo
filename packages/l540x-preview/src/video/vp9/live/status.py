#!/usr/bin/python3
"""Private, read-only VDEC progress; no connection to the browser, site, or compositor."""
import os
from pathlib import Path
import re
import stat
import sys
import time

STREAM = re.compile(rb'^STREAM epoch=([0-9]+) w=([0-9]+) h=([0-9]+) frames=([0-9]+) '
                    rb'hidden=[0-9]+ keys=[0-9]+ cpu_us=[0-9]+ mono_ms=([0-9]+) '
                    rb'state=(progress|retired|closed|canceled)$')
GAP = re.compile(rb'^GAP epoch=([0-9]+) frames=([0-9]+) mono_ms=([0-9]+) '
                 rb'wait_ms=([0-9]+) frame_us=([0-9]+) phase=(idle|input|output)$')


def recent(path):
    fd=os.open(path,os.O_RDONLY|os.O_CLOEXEC|os.O_NOFOLLOW|os.O_NONBLOCK)
    with os.fdopen(fd,'rb') as f:
        st=os.fstat(fd)
        if not stat.S_ISREG(st.st_mode) or st.st_uid!=os.getuid() or st.st_mode&0o077:
            return []
        f.seek(max(0,st.st_size-16384))
        lines=f.read(16384).split(b'\n')[:-1]
        return lines[1:] if st.st_size>16384 else lines


def view(rows, stamp):
    """Read a complete decoder epoch only, ignoring any unfinished log line.

    Progress prints once per 48 pictures. An output event may arrive before
    the next multiple of 48. Retain its time so that --watch cannot miss a
    fast idle -> input -> output transition between two polls.
    """
    gap=None
    data=None
    for row in reversed(rows):
        g=GAP.fullmatch(row)
        if g and not gap:
            gap=[*map(int,g.groups()[:5]),g[6].decode('ascii')]
        m=STREAM.fullmatch(row)
        if not m:
            continue
        epoch,w,h,frames,when=map(int,m.groups()[:5])
        if not frames or m[6]!=b'progress' or when>stamp or not (0<w<=3840 and 0<h<=2160):
            break
        if not data:
            data=epoch,w,h,frames,when
        if gap or stamp-when>5000 or epoch!=data[0]:
            break
    if not data:
        return None
    epoch,w,h,frames,when=data
    answer=dict(epoch=epoch,width=w,height=h,frames=frames,
                phase='active' if stamp-when<=4000 else 'quiet')
    if gap and gap[0]==epoch and stamp>=gap[2]>=when-5000 and gap[3]>=3000:
        _,count,at,wait,frame,phase=gap
        if phase=='output' and stamp-at<=5000 and stamp-max(at,when)<=4000:
            answer.update(phase='resumed',frames=max(frames,count),idle_ms=wait,frame_us=frame)
        elif at>=when and phase in ('idle','input') and count>=frames:
            if phase=='idle':
                answer.update(phase='idle',frames=count,idle_ms=wait+stamp-at)
            elif stamp-at<12000:
                answer.update(phase='input',frames=count,idle_ms=wait)
    return answer


def current(path, stamp):
    item=view(recent(path),stamp)
    if item and item['phase'] in ('active','resumed'):
        return item['width'],item['height'],item['frames']
    return None


def is_private(folder):
    s=folder.lstat()
    return (stat.S_ISDIR(s.st_mode) and s.st_uid==os.getuid() and
            not s.st_mode&0o077 and folder.resolve()==folder)


def reconnect(logs,stamp):
    """Last short reconnection of all workers. Context retirement is local.

    This is a connection lifetime observation, not a diagnosis of a crash.
    An unused channel still prints a closed record with zero frames. Require
    a fresh, nonzero progress event to avoid reporting normal shutdown.
    """
    closed=[]
    starts=[]
    for rows in logs:
        for row in reversed(rows):
            m=STREAM.fullmatch(row)
            if not m:
                continue
            at=int(m[5])
            if at>stamp:
                continue
            if stamp-at>20000:
                break
            if m[6]==b'closed':
                closed.append(at)
                break
            if m[6]==b'progress' and int(m[4])==1:
                starts.append(at)
    if len(logs)!=3 or len(closed)!=3 or max(closed)-min(closed)>500:
        return None
    at=max(closed)
    return at if any(0<t-at<=10000 for t in starts) else None


def read_all(root,reconnections=None):
    instances=0
    rows=[]
    for folder in sorted(root.glob('vdec.????????')):
        try:
            if (not is_private(folder) or not is_private(folder/'lane0') or
                    not stat.S_ISSOCK((folder/'lane0/decode').lstat().st_mode)):
                continue
            instances+=1
            logs=[recent(folder/f'lane{lane}.log') for lane in range(3)]
            stamp=int(time.monotonic()*1000)
            if reconnections is not None:
                event=reconnect(logs,stamp)
                if event is not None:
                    reconnections.add((instances,event))
            for lane,log in enumerate(logs):
                info=view(log,stamp)
                if info:
                    rows.append((instances,lane+1,info))
        except (FileNotFoundError,NotADirectoryError,PermissionError):
            continue
    return instances,rows


def describe(info):
    phase=info['phase']
    detail={
        'active':'硬解进行中',
        'quiet':'近 4 秒未见新计数',
        'idle':'正在等新输入，可能是暂停、缓冲或切到后台',
        'input':'已收到新的 VP9 帧，正在等硬解输出',
        'resumed':'已恢复硬解',
    }[phase]
    if phase in ('idle','input','resumed'):
        detail+=f"  等待输入 {info['idle_ms']/1000:.1f} 秒"
    if phase=='resumed':
        detail+=f"  恢复首帧处理 {info['frame_us']/1000:.1f} 毫秒"
    return f"{info['width']}×{info['height']}   本段计数 {info['frames']} 帧   {detail}"


def hint_once(rows,previous):
    """Advisory only. Never assume that absence of input means a stalled tab."""
    waits={(instance,lane,info['epoch'],info['frames']) for instance,lane,info in rows
           if info['phase']=='idle' and info['idle_ms']>=8000 and info['height']>=2040}
    return waits,bool(waits-previous)


def show(watch=False):
    root=Path(os.environ['L540X_RUN'])
    expected=Path('/run/user')/str(os.getuid())
    if (not os.getuid() or root.parent!=expected or
            not re.fullmatch(r'l540x\.[A-Za-z0-9]{8}',root.name) or
            not is_private(root) or not (root/'ready').is_file()):
        raise SystemExit('需要从 L540x Plasma 桌面运行。')
    if watch:
        print('每秒查看一次独立实例。计数包含预读，无法判断播放位置。Ctrl+C 停止观察。',flush=True)
    advised=set()
    known=set()
    while True:
        reconnections=set()
        instances,rows=read_all(root,reconnections)
        if not instances:
            print('没有找到正在运行的独立 VDEC 浏览器。')
            return
        prefix=time.strftime('%H:%M:%S  ') if watch else ''
        for instance,event in sorted(reconnections-known):
            print(f'{prefix}实例 {instance}   三条解码连接曾一起关闭，已有新输出。'
                  '切换标签后请单独核对原视频是否恢复。',flush=True)
        known=reconnections
        for instance,lane,info in rows:
            print(f'{prefix}实例 {instance} 通道 {lane}   海思 VDEC   '+describe(info),flush=True)
        advised,tip=hint_once(rows,advised)
        if tip:
            print('如果前台视频正在转圈且缓冲为零，可等缓冲回升，或临时选择自动画质。'
                  '暂停或后台标签无需操作。',flush=True)
        if not rows:
            print(prefix+'等待本次硬解进度。可能尚未开始、刚关闭或正在软解。',flush=True)
        if not watch:
            return
        time.sleep(1)


if __name__=='__main__':
    if sys.argv[1:] not in ([],['--watch'],['--status']):
        raise SystemExit('usage: status.py [--watch | --status]')
    try:
        show(sys.argv[1:]==['--watch'])
    except (KeyboardInterrupt,BrokenPipeError):
        pass
