#!/usr/bin/python3
"""Read one opt-in Firefox pipe. Emit only aggregate numeric counters and fixed labels."""
import re
import sys
import time


class PlaybackMeter:
    """Aggregate built-in MediaDecoder and MediaFormatReader notices, no text.

    A demux wait need not cause an on-screen pause. A buffer completion
    reported in this window may have started in a preceding window.
    """
    duration=re.compile(rb'Buffered for ([0-9]{1,5}(?:[.,][0-9]{1,6})?)s')
    demux=re.compile(rb'Failed to demux (audio|video), failure:NS_ERROR_DOM_MEDIA_WAITING_FOR_DATA')
    markers={b'Enter buffering due to out of decoded video':'empty_video',
             b'Enter buffering due to out of decoded audio':'empty_audio',
             b'Enter buffering due to buffering heruistics':'heuristics',
             b'Seek completed, mCurrentPosition=':'seek_done',
             b'change state to: DECODING':'decoding',
             b'change state to: BUFFERING':'buffering',
             b'change state to: SEEKING':'seeking'}

    def __init__(self):
        self.reset()

    def reset(self):
        self.counts=dict.fromkeys(self.markers.values(),0)
        self.counts.update(wait_video=0,wait_audio=0,ended=0,ended_ms=0)

    def feed(self,line):
        if b'MediaDecoder' in line:
            for key,name in self.markers.items():
                if key in line:
                    self.counts[name]+=1
            if b'Buffered for ' in line:
                m=self.duration.search(line)
                if m:
                    self.counts['ended']+=1
                    self.counts['ended_ms']+=round(1000*float(m[1].replace(b',',b'.')))
        if b'MediaFormatReader' in line and b'Failed to demux ' in line:
            m=self.demux.search(line)
            if m:
                self.counts['wait_'+m[1].decode('ascii')]+=1

    def snapshot(self):
        return self.counts.copy()


def lines(source):
    """Bound memory and discard incomplete or oversized messages in their entirety."""
    while True:
        part=source.readline(8193)
        if not part:
            return
        if len(part)>8192 or not part.endswith(b'\n'):
            while part and not part.endswith(b'\n'):
                part=source.readline(8193)
            continue
        yield part


def watch(source,emit,now=time.monotonic):
    m=PlaybackMeter()
    ready=frames=0
    first=now()
    previous=None
    last=None
    last_report=first-1

    def summary(stamp,force=False):
        nonlocal previous,last_report
        values=m.counts
        digest=(ready,bool(frames),*(values[k] for k in ('seeking','seek_done','buffering',
            'ended','empty_video','empty_audio','wait_video','wait_audio')))
        if not force and (digest==previous or stamp-last_report<1):
            return
        previous=digest
        last_report=stamp
        emit(f"+{max(0,int(stamp-first))} 秒  解码进程初始化 {ready} 次  硬解 {frames} 帧  "
             f"进入寻址 {values['seeking']} 次  完成标记 {values['seek_done']} 次  "
             f"进入缓冲 {values['buffering']} 次  恢复 {values['ended']} 次  "
             f"已结束的缓冲共 {values['ended_ms']/1000:.3f} 秒  "
             f"缺视频 {values['empty_video']} 次  缺音频 {values['empty_audio']} 次  "
             f"等待数据（视频 / 音频） {values['wait_video']} / {values['wait_audio']}")

    emit("独立实例计时已开启。以下数字合计本次所有标签，等待数据不一定造成停顿。")
    summary(first)
    for line in lines(source):
        if b'L540 VA RDD Mesa enabled' in line:
            ready+=1
        elif b'FFMPEG: VA-API frame pts=' in line:
            frames+=1
        elif (b'MediaDecoder' in line or b'MediaFormatReader' in line):
            m.feed(line)
        else:
            continue
        stamp=now()
        # Emit short transitions promptly. Sustained video gets a heartbeat
        # at most every 30 seconds. Never echo an input field or media PTS.
        if last!=m.counts or (frames and stamp-last_report>=30):
            summary(stamp,True)
            last=m.snapshot()
        else:
            summary(stamp)
    summary(now(),True)


def main():
    def safe(line):
        # Keep draining Firefox's pipe even if a terminal has gone away.
        nonlocal broken
        if not broken:
            try:
                sys.stdout.buffer.write((line+'\n').encode("utf-8"))
                sys.stdout.buffer.flush()
            except OSError:
                broken=True
    broken=False
    watch(sys.stdin.buffer,safe)


if __name__=='__main__':
    if sys.argv[1:]:
        raise SystemExit('expected the private browser stream on stdin')
    main()
