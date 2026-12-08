#!/usr/bin/env python3
"""ytfetch.py's live-broadcast tests (service 0.1.15), offline: python3 -I test/test_live.py [-v]

The parts (MPEG-TS video, packed ADTS audio, the H.264 SPS size, the audio timeline and its MP4s, the format pick, the
timestamp shift on a jump) on made-up segments, then fetch_live end to end against a local stand-in for googlevideo: a
media playlist per format and segments by number, made one per STEP seconds (a 1 s segment, sped up), a request for one
not made yet held until it is. Playback is fed as ytd.js feeds it ("pos <ms>" lines) at the same speed. Checked: the
chain of audio files (silence, then every frame once, in order), the video index, a 403 that looks the stream up again,
a segment that is never there (left out), the broadcast's end (the last file, the video's eof, done), and a play that
fell behind what the stream keeps.
"""
import gzip
import http.server
import io
import json
import os
import re
import shutil
import struct
import sys
import tempfile
import threading
import time
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path[:0] = [ROOT, HERE]
import ytfetch  # noqa: E402

# a real SPS of each (YouTube live, 2026-12-08): 720p, and 1080p (coded 1088, cropped)
SPS720 = bytes.fromhex('674d401fda014016ec05a808080a000003000200000300781e306540')
SPS1080 = bytes.fromhex('674d4028da01e0089f97016a02020280000003008000001e078c1950')
PPS = bytes.fromhex('68ee3c80')
FPS, RATE, SEG_MS = 30, 44100, 1000   # 44.1 kHz AAC: 1024-sample frames, ~43.07 a second
STEP = 0.03   # s of real time per 1 s segment


# ---------------------------------------------------------------- made-up segments

def pts5(p, marker=0x20):
    return bytes([marker | (p >> 29) & 0x0e | 1, p >> 22 & 0xff, (p >> 14) & 0xfe | 1, p >> 7 & 0xff, (p << 1) & 0xfe | 1])


def ts_packets(pid, payload, cc):
    out, first = [], True
    while payload:
        room = 184
        chunk = payload[:room]
        if len(chunk) < room:   # the last: stuffed in an adaptation field
            pad = room - len(chunk) - 1
            af = bytes([pad]) + (b'\0' + b'\xff' * (pad - 1) if pad else b'')
            head = bytes([0x47, (0x40 if first else 0) | pid >> 8, pid & 0xff, 0x30 | cc[0] & 15]) + af
        else:
            head = bytes([0x47, (0x40 if first else 0) | pid >> 8, pid & 0xff, 0x10 | cc[0] & 15])
        cc[0] += 1
        out.append(head + chunk)
        payload, first = payload[len(chunk):], False
    return out


def psi(table):   # a section in one packet: pointer field 0, then the table, then stuffing
    return b'\0' + table + b'\xff' * (183 - len(table))


def ts_segment(aus, vpid=256, pmt_pid=4095):
    """an MPEG-TS segment (PAT, PMT, then one PES per access unit) of [(pts, Annex-B)]"""
    pat = bytes([0, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, 1, 0xe0 | pmt_pid >> 8, pmt_pid & 0xff]) + b'\0' * 4
    pmt = bytes([2, 0xb0, 18, 0, 1, 0xc1, 0, 0, 0xe0 | vpid >> 8, vpid & 0xff, 0xf0, 0,
                 0x1b, 0xe0 | vpid >> 8, vpid & 0xff, 0xf0, 0]) + b'\0' * 4
    pk = [bytes([0x47, 0x40, 0, 0x10]) + psi(pat), bytes([0x47, 0x40 | pmt_pid >> 8, pmt_pid & 0xff, 0x10]) + psi(pmt)]
    cc = [0]
    for p, au in aus:
        pes = b'\0\0\1\xe0\0\0\x80\x80\x05' + pts5(p) + au
        pk += ts_packets(vpid, pes, cc)
    return b''.join(pk)


def au(key, n, sps=SPS720):
    body = b'%08x' % n + bytes((n * 7 + i) % 250 + 3 for i in range(60))   # (no 00 00 0x inside)
    aud = b'\0\0\0\1\x09\xf0'
    return aud + (b'\0\0\0\1' + sps + b'\0\0\0\1' + PPS + b'\0\0\1\x65' if key else b'\0\0\1\x41') + body


def video_seg(sq, base_pts=900000, sps=SPS720, jump=0):
    p0 = base_pts + sq * 90000 + jump
    return ts_segment([(p0 + k * 3000, au(k == 0, sq * FPS + k, sps)) for k in range(FPS)])


def adts(raw, ri=4, ch=2, crc=False):
    n = len(raw) + (9 if crc else 7)
    h = bytes([0xff, 0xf0 | (0 if crc else 1), 1 << 6 | ri << 2 | ch >> 2, (ch & 3) << 6 | n >> 11, n >> 3 & 0xff,
               (n & 7) << 5 | 0x1f, 0xfc])
    return h + (b'\0\0' if crc else b'') + raw


def id3_pts(p):
    owner = b'com.apple.streaming.transportStreamTimestamp\0'
    fr = b'PRIV' + struct.pack('>I', len(owner) + 8) + b'\0\0' + owner + struct.pack('>Q', p)
    return b'ID3\3\0\0' + bytes([0, 0, len(fr) >> 7, len(fr) & 127]) + fr


def frame_ids(sq):
    """the audio frames of segment sq: (first frame number, count) on a timeline from sq 0 (43 or 44 a segment)"""
    first = sq * RATE // 1024
    return first, (sq + 1) * RATE // 1024 - first


def audio_seg(sq, base_pts=900000, jump=0):
    n0, n = frame_ids(sq)
    p = base_pts - 990 + round(n0 * 1024 * 90000 / RATE) + jump   # (audio ~11 ms before the video, as YouTube's)
    return id3_pts(p) + b''.join(adts(struct.pack('>I', n0 + k) + b'\x11' * 120) for k in range(n))


def frame_no(raw):
    return struct.unpack_from('>I', raw)[0]


# ---------------------------------------------------------------- the parts

class Parts(unittest.TestCase):
    def test_ts_video_pes_over_packets_and_af_stuffing(self):
        aus = [(1000 + k * 3000, au(k == 0, k) + b'\x5a' * (k * 300)) for k in range(5)]
        got = ytfetch.ts_video(ts_segment(aus))
        self.assertEqual(got, aus)
        self.assertEqual(ytfetch.ts_video(ts_segment(aus, vpid=0x1e1, pmt_pid=0x100)), aus)
        with self.assertRaises(ValueError):
            ytfetch.ts_video(b'\0' * 376)
        with self.assertRaises(ValueError):   # no H.264 stream
            ytfetch.ts_video(ts_segment(aus).replace(b'\x1b\xe1\x00', b'\x0f\xe1\x00'))

    def test_sps_size_and_nals(self):
        self.assertEqual(ytfetch.sps_size(SPS720), (1280, 720))
        self.assertEqual(ytfetch.sps_size(SPS1080), (1920, 1080))   # 1088 coded, 8 cropped
        self.assertEqual([t for t, _ in ytfetch.nal_units(au(True, 1))], [9, 7, 8, 5])
        self.assertEqual([t for t, _ in ytfetch.nal_units(au(False, 1))], [9, 1])
        self.assertEqual(ytfetch.nal_units(au(True, 1))[1][1], SPS720)

    def test_packed_audio_id3_timestamp_and_adts(self):
        b = audio_seg(5)
        pts, cfg, frames = ytfetch.packed_audio(b)
        n0, n = frame_ids(5)
        self.assertEqual(cfg, (2, 4, 2))
        self.assertEqual([frame_no(f) for f in frames], list(range(n0, n0 + n)))
        self.assertEqual(pts, 900000 - 990 + round(n0 * 1024 * 90000 / RATE))
        cfg, frames = ytfetch.adts_frames(adts(b'abc', crc=True) + adts(b'de'))
        self.assertEqual(frames, [b'abc', b'de'])
        self.assertEqual(ytfetch.packed_audio(adts(b'xyz'))[0], None)   # no ID3: no timestamp
        with self.assertRaises(ValueError):
            ytfetch.adts_frames(b'\0' * 10)

    def test_timeline_gap_overlap_and_the_mp4(self):
        la = ytfetch.LiveAudio()
        mk = lambda a, n: [struct.pack('>I', a + k) + b'\x22' * 50 for k in range(n)]   # noqa: E731
        la.add((2, 4, 2), -11.0, mk(0, 43))                 # before 0 by a fraction of a frame: kept
        self.assertEqual((la.lo, la.nxt), (0, 43))
        la.add((2, 4, 2), la.ms_at(43) + 1, mk(43, 43))     # contiguous
        la.add((2, 4, 2), la.ms_at(120), mk(120, 10))       # a gap: silent frames up to 120
        self.assertEqual(la.nxt, 130)
        self.assertEqual(la.gaps, 1)
        la.add((2, 4, 2), la.ms_at(125), mk(125, 10))       # an overlap: only 130..134 added
        self.assertEqual(la.nxt, 135)
        self.assertEqual([frame_no(f) for f in la.frames[128:135]], [128, 129, 130, 131, 132, 133, 134])
        with self.assertRaises(ValueError):
            la.add((2, 3, 2), la.ms_at(135), mk(135, 1))
        d = tempfile.mkdtemp()
        try:
            dst = os.path.join(d, 'a.m4a')
            size, ms = la.write(dst, 50, ytfetch.tags_udta('T', 'C'))
            self.assertEqual(ms, 135 * 1024 * 1000 // RATE)
            self.assertFalse(os.path.exists(dst + '.part'))
            b = open(dst, 'rb').read()
            self.assertEqual(len(b), size)
            moov = next(x for t, x in top_boxes(b) if t == b'moov')
            tk = ytfetch.trak_info(moov)
            self.assertEqual(tk['ts'], RATE)
            sizes = stsz(moov)
            self.assertEqual(len(sizes), 135)
            self.assertEqual(sizes[:50], [7] * 50)            # silent CPEs
            self.assertEqual(sizes[50:], [54] * 36 + [7] * 34 + [54] * 15)   # (86..119: the gap's silence)
            mdat = b.index(b'mdat') + 4
            self.assertEqual(b[mdat:mdat + 7], ytfetch.SILENT_AAC[2])
            self.assertEqual(frame_no(b[mdat + 350:]), 50)    # the real frames from 50 on, in order
            self.assertIn(b'\xa9nam', moov)
            self.assertEqual(ytfetch.live_m4a(dst, RATE, 1, b'\x12\x08', 3, [], b'')[1], 3 * 1024 * 1000 // RATE)
            self.assertEqual(stsz(next(x for t, x in top_boxes(open(dst, 'rb').read()) if t == b'moov')), [4] * 3)
            la.drop_before(125)
            self.assertEqual((la.lo, frame_no(la.frames[0])), (125, 125))
        finally:
            shutil.rmtree(d)

    def test_pick_and_clock(self):
        fs = [{'format_id': i, 'url': 'u', 'protocol': 'm3u8_native', 'vcodec': 'avc1.4d401f', 'height': h, 'fps': f, 'tbr': t}
              for i, h, f, t in (('229', 240, 30, 500), ('232', 720, 30, 2400), ('300', 720, 60, 3800), ('270', 1080, 30, 4500))]
        aus = [{'format_id': '233', 'url': 'u', 'protocol': 'm3u8_native', 'vcodec': 'none', 'acodec': None, 'format_note': 'Default, low', 'tbr': 48},
               {'format_id': '234', 'url': 'u', 'protocol': 'm3u8_native', 'vcodec': 'none', 'acodec': None, 'format_note': 'Default, high', 'tbr': 128}]
        info = {'live_status': 'is_live', 'formats': fs + aus}
        self.assertEqual([f['format_id'] for f in ytfetch.live_formats(info, 720)], ['232', '234'])
        self.assertEqual(ytfetch.live_formats(info, 480)[0]['format_id'], '229')
        self.assertEqual(ytfetch.live_formats(dict(info, formats=fs[2:] + aus), 480)[0]['format_id'], '300')  # all above: the smallest
        self.assertEqual(ytfetch.live_formats(dict(info, formats=fs), 720), (None, None))
        c = ytfetch.LiveClock(ytfetch.PTS_WRAP - 9000, 1000)
        self.assertEqual(c.ms(900), 110.0)                   # over the 33-bit wrap
        self.assertEqual(c.ms(ytfetch.PTS_WRAP - 9900), -10.0)
        self.assertEqual(c.seg('video', 10, ytfetch.PTS_WRAP - 9000), 0)
        self.assertEqual(c.seg('video', 11, 81000), 0)        # 1 s on
        self.assertEqual(c.seg('video', 12, 81000 + 90000 * 3600), 1000 - 3600 * 1000)   # a jump: back to where 12 goes
        self.assertEqual(c.seg('video', 13, 81000 + 90000 * 3601), 1000 - 3600 * 1000)   # kept
        self.assertEqual(c.seg('audio', 12, 81000 + 90000), 0)   # (each track its own)


def top_boxes(b):
    i, out = 0, []
    while i + 8 <= len(b):
        n, t = struct.unpack_from('>I4s', b, i)
        out.append((t, b[i:i + n]))
        i += n
    return out


def stsz(moov):
    i = moov.index(b'stsz') - 4
    n = struct.unpack_from('>I', moov, i + 16)[0]
    return list(struct.unpack_from(f'>{n}I', moov, i + 20))


# ---------------------------------------------------------------- a stand-in for googlevideo

class Live:
    """segments 0..; `edge` advances one per STEP s from `made` on; ended: none past `last`"""

    def __init__(self, made=80, keep=200, end_at=None):
        self.t0, self.made, self.keep, self.end_at = time.monotonic(), made, keep, end_at
        self.cv = threading.Condition()
        self.refuse = {}       # (track, sq) -> remaining 403s
        self.missing = set()   # (track, sq): 404 always
        self.playlists = []
        self.requests = 0
        self.prefix = 'a'      # the URLs' version: a refresh's lookup changes it

    def edge(self):
        e = self.made + int((time.monotonic() - self.t0) / STEP)
        return min(e, self.end_at) if self.end_at is not None else e

    def ended(self):
        return self.end_at is not None and self.edge() >= self.end_at


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *a):
        pass

    def send(self, code, body=b'', headers=None):
        self.send_response(code)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        L = self.server.live
        m = re.match(r'^/(\w)/pl/(\w+)\.m3u8$', self.path)
        if m:
            if m.group(1) != L.prefix:
                return self.send(403)
            L.playlists.append(m.group(2))
            e, track = L.edge(), m.group(2)
            first = max(0, e - L.keep)
            lines = ['#EXTM3U', '#EXT-X-VERSION:3', '#EXT-X-TARGETDURATION:1', f'#EXT-X-MEDIA-SEQUENCE:{first}']
            for sq in range(first, e + 1):
                lines += ['#EXTINF:1.0,', f'http://127.0.0.1:{self.server.server_port}/{L.prefix}/seg/{track}/sq/{sq}/dur/1.000/file/seg.ts']
            if L.ended():
                lines.append('#EXT-X-ENDLIST')
            body = '\n'.join(lines).encode()
            gz = 'gzip' in (self.headers.get('Accept-Encoding') or '')
            return self.send(200, gzip.compress(body) if gz else body, {'Content-Encoding': 'gzip'} if gz else {})
        m = re.match(r'^/(\w)/seg/(\w+)/sq/(\d+)/', self.path)
        if not m:
            return self.send(400)
        pre, track, sq = m.group(1), m.group(2), int(m.group(3))
        L.requests += 1
        if pre != L.prefix:
            return self.send(403)
        if L.refuse.get((track, sq)):
            L.refuse[(track, sq)] -= 1
            return self.send(403)
        deadline = time.monotonic() + 1.0
        while sq > L.edge() and not L.ended() and time.monotonic() < deadline:   # held until it is made
            time.sleep(STEP / 4)
        e = L.edge()
        if sq > e or sq < e - L.keep or (track, sq) in L.missing:
            return self.send(404, headers={'X-Head-Seqnum': str(e)})
        body = video_seg(sq) if track == 'v' else audio_seg(sq)
        return self.send(200, body, {'X-Head-Seqnum': str(e)})


class Failed(Exception):
    pass


@unittest.skipUnless(ytfetch.can_punch(tempfile.gettempdir(), ytfetch.punch_fn()), 'no hole punching here')
class FetchLive(unittest.TestCase):
    def setUp(self):
        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.srv.daemon_threads = True
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.dir = tempfile.mkdtemp()
        self.lookups = 0

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        shutil.rmtree(self.dir, ignore_errors=True)

    def info(self):
        base = f'http://127.0.0.1:{self.srv.server_port}/{self.srv.live.prefix}/pl/'
        return {'id': 'LIVETEST001', 'live_status': 'is_live', 'title': 'T', 'formats': [
            {'format_id': '232', 'url': base + 'v.m3u8', 'protocol': 'm3u8_native', 'vcodec': 'avc1.4d401f', 'height': 720,
             'fps': 30, 'tbr': 500},
            {'format_id': '234', 'url': base + 'a.m3u8', 'protocol': 'm3u8_native', 'vcodec': 'none', 'acodec': None,
             'format_note': 'Default, high', 'tbr': 128}]}

    def run_live(self, live, feed_from=None):
        """fetch_live against `live`, playback fed at STEP per second once it can start, as ytd.js plays: it waits at
        the newest audio file's end (1.5 s before it) until the next comes. feed_from(ms): the clock's ms -> pos (a
        pause). (events, error message or None, stderr)"""
        self.srv.live = live
        a = types.SimpleNamespace(height=720, stream=(120000, 45000), video_dir=None, budget=0, dir=self.dir, id='LIVETEST001')
        rfd, wfd = os.pipe()
        stdin, feed = os.fdopen(rfd, 'r'), os.fdopen(wfd, 'w')
        out, err, evs, lock = io.StringIO(), io.StringIO(), [], threading.Lock()
        state = {'start': None, 'head': False, 'video': 0, 'end': 0}

        class Out:
            def write(self, s):
                with lock:
                    for line in s.splitlines():
                        e = json.loads(line)
                        evs.append(e)
                        if e['ev'] in ('audio_head', 'audio_live'):
                            state['head'] = True
                            state['end'] = e['ms']
                        if e['ev'] == 'video':
                            state['video'] = e['ms']
                        if state['start'] is None and state['head'] and state['video'] >= 6000:
                            state['start'] = time.monotonic()

            def flush(self):
                pass

        stop = threading.Event()

        def feeder():
            clock, at = 0, None
            while not stop.wait(STEP / 3):
                if state['start'] is None:
                    continue
                now = time.monotonic()
                if at is not None:   # the clock runs while there is audio to play (ytd.js waits at its end)
                    clock = min(clock + int((now - at) / STEP * 1000), max(clock, state['end'] - 1500))
                at = now
                pos = feed_from(clock) if feed_from is not None else clock
                try:
                    feed.write(f'pos {pos}\n')
                    feed.flush()
                except (OSError, ValueError):
                    return

        def refresh(yt_dlp, a_, url):   # the lookup a 403 makes: new URLs
            self.lookups += 1
            live.prefix = 'b'
            return self.info()

        def fail(msg):
            raise Failed(msg)

        th = threading.Thread(target=feeder, daemon=True)
        th.start()
        msg = None
        consts = dict(LIVE_LAG_MS=10000, LIVE_SWITCH_MS=4000, LIVE_GAIN_MS=3000, LIVE_LATE_MS=1500, LIVE_BACK_MS=2000,
                      LIVE_KEEP_MS=3000, LIVE_AHEAD_MS=30000, LIVE_POLL_S=2, LIVE_SKIP_MS=60000,
                      NET_BACKOFF=(0.02, 0.05), MIN_FREE=0)
        with mock.patch.multiple(ytfetch, _out=Out(), fail=fail, extract=refresh, **consts), \
                mock.patch('sys.stdin', stdin), mock.patch('sys.stderr', err):
            try:
                ytfetch.fetch_live(a, None, 'u', self.info(), {'title': 'T', 'channel': 'C'}, lambda: b'')
            except Failed as e:
                msg = str(e)
        stop.set()
        feed.close()
        return evs, msg, err.getvalue()

    def audio_files(self, evs):
        return [e for e in evs if e['ev'] in ('audio_head', 'audio_live')]

    def check_m4a(self, name, gap_frames=()):
        """the file's frames: silence, then frame numbers in order with no repeat (gap_frames: frames silent instead)"""
        b = open(os.path.join(self.dir, name), 'rb').read()
        moov = next(x for t, x in top_boxes(b) if t == b'moov')
        sizes = stsz(moov)
        at = b.index(b'mdat') + 4
        nums = []
        for k, n in enumerate(sizes):
            nums.append(None if n == 7 else frame_no(b[at:at + 4]))
            at += n
        real = [k for k, x in enumerate(nums) if x is not None]
        self.assertTrue(real, name)
        r0 = real[0]
        off = nums[r0] - r0   # (the frame numbers count from segment 0; the file from playback's start)
        self.assertTrue(all(x is None for x in nums[:r0]))
        # each slot holds the frame its segment's timestamp put there: none twice, none moved
        wrong = [(k, x) for k, x in enumerate(nums) if x is not None and x != k + off]
        self.assertEqual(wrong, [], name)
        silent_after = [k + off for k in range(r0, len(nums)) if nums[k] is None]
        self.assertEqual(silent_after, [x for x in gap_frames if x - off >= r0], name)
        return len(sizes), r0, off

    def test_follows_the_edge_chain_of_files_then_the_end(self):
        evs, msg, err = self.run_live(Live(made=80, end_at=150))
        self.assertIsNone(msg, err)
        self.assertEqual(evs[-1], {'ev': 'done'})
        st = next(e for e in evs if e['ev'] == 'stream')
        self.assertTrue(st['live'])
        s0 = st['fragment']
        self.assertEqual((st['fragments'] - s0, st['from_ms']), (10, 0))   # 10 s behind the edge
        self.assertIn(s0, (70, 71))
        files = self.audio_files(evs)
        self.assertEqual(files[0]['ev'], 'audio_head')
        self.assertEqual(files[0]['file'], 'audio.live.0.m4a')
        self.assertGreaterEqual(files[0]['ms'], 10000)
        self.assertGreater(len(files), 4, err)
        self.assertTrue(all(e['ev'] == 'audio_live' for e in files[1:]))
        self.assertEqual([e['file'] for e in files], [f'audio.live.{k}.m4a' for k in range(len(files))])
        ms = [e['ms'] for e in files]
        self.assertEqual(ms, sorted(ms))
        self.assertTrue(files[-1].get('final'))
        self.assertFalse(any(e.get('final') for e in files[:-1]))
        # the last one: from 0 to the end (segments s0..150), silence before playback's part, then every frame once
        n, r0, off = self.check_m4a(files[-1]['file'])
        self.assertEqual(n, frame_ids(151)[0] - off)
        self.assertLessEqual(abs(off - frame_ids(s0)[0]), 1)
        self.assertGreater(r0, 0)
        kept = sorted(x for x in os.listdir(self.dir) if x.startswith('audio.live.'))
        self.assertLessEqual(len(kept), 4)   # the old ones go
        # the video: its eof (renamed), every frame from segment 70 on, 33/34 ms apart, a keyframe each second
        win = os.path.join(self.dir, 'win')
        self.assertTrue(os.path.exists(os.path.join(win, 'video.h264')))
        idx = open(os.path.join(win, 'index.bin'), 'rb').read()
        magic, ver, w, h, fn, fd, cnt = struct.unpack_from('<4sHHHHHxxI', idx)
        self.assertEqual((magic, w, h, fn, fd), (b'MGYI', 1280, 720, 30, 1))
        recs = [ytfetch.REC.unpack_from(idx, 32 + 17 * i) for i in range(cnt)]
        self.assertEqual(cnt, (151 - s0) * FPS)
        self.assertEqual(recs[0][0], 0)
        self.assertTrue(all(0 < b[0] - a[0] <= 34 for a, b in zip(recs, recs[1:])))
        self.assertEqual(sum(r[3] for r in recs), 151 - s0)
        self.assertTrue(recs[0][3])
        self.assertIn('the broadcast ended', err)

    def test_403_looks_it_up_again_and_a_missing_segment_is_left_out(self):
        live = Live(made=80, end_at=125)
        live.refuse[('a', 95)] = 1
        live.missing.add(('a', 100))
        live.missing.add(('v', 103))
        evs, msg, err = self.run_live(live)
        self.assertIsNone(msg, err)
        self.assertGreaterEqual(self.lookups, 1)
        self.assertIn("segment 100 left out", err)
        self.assertIn("segment 103 left out", err)
        last = self.audio_files(evs)[-1]
        self.assertTrue(last.get('final'))
        f100, n100 = frame_ids(100)
        self.check_m4a(last['file'], gap_frames=list(range(f100, f100 + n100)))   # segment 100: silence; all else in place
        s0 = next(e for e in evs if e['ev'] == 'stream')['fragment']
        idx = open(os.path.join(self.dir, 'win', 'index.bin'), 'rb').read()
        cnt = struct.unpack_from('<I', idx, 16)[0]
        self.assertEqual(cnt, (126 - s0 - 1) * FPS)   # one video segment left out

    def test_paused_far_behind_falls_out_of_what_it_keeps(self):
        # playback stays at 2 s while the stream keeps only 30 s: the audio goes on to LIVE_AHEAD_MS, the segments after
        # that are gone by the time playback needs them
        live = Live(made=80, keep=30)
        evs, msg, err = self.run_live(live, feed_from=lambda pos: 2000 if pos < 60000 else pos - 58000)
        self.assertIsNotNone(msg)
        self.assertEqual(msg, 'Playback fell behind what YouTube keeps of this live stream: play it again')


if __name__ == '__main__':
    unittest.main()
