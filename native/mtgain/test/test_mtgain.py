"""mtgain tests (on a computer): MTGAIN=build/host/mtgain python3 -I test/test_mtgain.py [-v]   (make test)

Fixtures made by ffmpeg's AAC encoder (it uses M/S, intensity stereo, PNS, TNS and short windows, all of which the
parser walks), as plain MP4s. Checked against ffmpeg: every frame read, the gain exact (decoded samples x 2^(N/4),
a strict decode clean), the loudness within 0.6 LU of its ebur128, refusals (SBR, no audio) leaving the file as it was.
Real YouTube audio (itag 140, 2026-12-16, five videos from -7.3 to -24.5 LKFS): every frame read, within 0.05 LU of
ebur128 and 0.1 of YouTube's own figure - not kept here (their audio), see README.md.
"""
import array
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.environ.get('MTGAIN') or os.path.join(os.path.dirname(HERE), 'build', 'host', 'mtgain')
FF = shutil.which('ffmpeg')


def ff(*args):
    subprocess.run([FF, '-v', 'error', '-y', *args], check=True)


def run(*args):
    r = subprocess.run([TOOL, *args], capture_output=True, text=True)
    return r.returncode, (json.loads(r.stdout) if r.stdout.strip() else None)


def pcm(path):
    r = subprocess.run([FF, '-v', 'error', '-xerror', '-err_detect', 'explode', '-i', path, '-f', 'f32le', '-acodec',
                        'pcm_f32le', '-'], capture_output=True)
    assert r.returncode == 0, r.stderr[-400:]
    a = array.array('f')
    a.frombytes(r.stdout)
    return a


def ebur128(path):
    r = subprocess.run([FF, '-hide_banner', '-nostats', '-i', path, '-af', 'ebur128', '-f', 'null', '-'],
                       capture_output=True, text=True)
    return float(re.findall(r'I:\s+(-?[\d.]+) LUFS', r.stderr)[-1])


def digest(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


# name -> ffmpeg arguments after the lavfi inputs (each a plain MP4 with one AAC-LC track)
MUSIC = 'sine=f=220:d=12,volume=0.4[a];anoisesrc=d=12:a=0.15:c=pink[b];[a][b]amix=2,aformat=channel_layouts=stereo'
FIXTURES = {
    'stereo': ['-f', 'lavfi', '-i', MUSIC, '-c:a', 'aac', '-b:a', '128k', '-aac_pns', '1', '-aac_is', '1', '-aac_ms', '1',
               '-aac_tns', '1'],
    'quiet': ['-f', 'lavfi', '-i', MUSIC + ',volume=0.05', '-c:a', 'aac', '-b:a', '64k', '-aac_pns', '1', '-aac_is', '1'],
    'mono48': ['-f', 'lavfi', '-i', 'anoisesrc=d=10:a=0.3:c=brown:r=48000', '-c:a', 'aac', '-b:a', '64k', '-ac', '1'],
    'clicks': ['-f', 'lavfi', '-i', "aevalsrc='0.8*sin(2*PI*300*t)*lt(mod(t\\,0.5)\\,0.03)':d=8,aformat=channel_layouts=stereo",
               '-c:a', 'aac', '-b:a', '128k'],   # transients: short windows, grouped
    'surround': ['-f', 'lavfi', '-i', MUSIC + ',pan=5.1|FL=FL|FR=FR|FC=0.5*FL+0.5*FR|LFE=0.3*FL|BL=0.6*FL|BR=0.6*FR',
                 '-c:a', 'aac', '-b:a', '256k'],
}


@unittest.skipUnless(FF and os.access(TOOL, os.X_OK), 'needs ffmpeg and a built mtgain (make test)')
class Mtgain(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp()
        cls.fx = {}
        for name, args in FIXTURES.items():
            p = os.path.join(cls.tmp, name + '.m4a')
            ff(*args, '-movflags', '+faststart', p)
            cls.fx[name] = p

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def copy(self, name):
        p = os.path.join(self.tmp, 'work-' + name + '.m4a')
        shutil.copyfile(self.fx[name], p)
        return p

    def test_measure_reads_every_frame_and_matches_ebur128(self):
        for name, p in self.fx.items():
            with self.subTest(name):
                before = digest(p)
                rc, j = run('--measure', p)
                self.assertEqual(rc, 0, j)
                self.assertEqual(j['bad'], 0, j)
                self.assertGreater(j['frames'], 100)
                self.assertAlmostEqual(j['lkfs'], ebur128(p), delta=0.6)
                self.assertEqual(digest(p), before, 'a measure writes nothing')

    def test_gain_scales_every_sample_exactly(self):
        for name in self.fx:
            orig = pcm(self.fx[name])
            for steps in (-4, 4, -3):
                with self.subTest(name=name, steps=steps):
                    p = self.copy(name)
                    size = os.path.getsize(p)
                    rc, j = run('--gain', str(steps), p)
                    self.assertEqual(rc, 0, j)
                    self.assertEqual((j['changed'] + j['silent'], j['clamped'], j['bad']), (j['frames'], 0, 0), j)
                    self.assertGreater(j['changed'], 30 if name == 'clicks' else j['frames'] // 2, j)   # (clicks: mostly silence)
                    self.assertEqual(os.path.getsize(p), size, 'same size')
                    got, k = pcm(p), 2 ** (steps / 4)
                    self.assertEqual(len(got), len(orig))
                    err = sum((y - x * k) ** 2 for x, y in zip(orig, got))
                    ref = sum((x * k) ** 2 for x in orig)
                    if steps % 4 == 0:
                        self.assertEqual(err, 0.0, 'a power of two: bit exact')
                    else:
                        self.assertLess(err, ref * 1e-10)

    def test_gain_then_measure_moves_by_the_steps(self):
        p = self.copy('stereo')
        _, a = run('--measure', p)
        run('--gain', '-5', p)
        _, b = run('--measure', p)
        self.assertAlmostEqual(b['lkfs'] - a['lkfs'], -5 * 1.50515, delta=0.05)

    def test_out_of_range_scalefactors_stop_at_the_limit(self):
        p = self.copy('quiet')
        rc, j = run('--gain', '60', p)
        self.assertEqual(rc, 0)
        self.assertGreater(j['clamped'], 0, j)   # global_gain or a noise energy at its limit: as far as allowed
        pcm(p)                                   # and still a stream a strict decoder takes

    def test_refusals_leave_the_file_alone(self):
        # SBR signalled in the AudioSpecificConfig (object type 5): global_gain would not move its envelope
        p = self.copy('stereo')
        with open(p, 'rb') as f:
            b = bytearray(f.read())
        i = b.find(b'\x05\x80\x80\x80')                # DecoderSpecificInfo, ffmpeg's 4-byte length
        self.assertGreater(i, 0)
        asc = i + 5
        self.assertEqual(b[asc] >> 3, 2, 'AAC-LC')
        b[asc] = (5 << 3) | (b[asc] & 7)
        with open(p, 'wb') as f:
            f.write(b)
        before = digest(p)
        rc, j = run('--gain', '-4', p)
        self.assertEqual((rc, j['error'], j['changed']), (3, 'SBR', 0))
        self.assertEqual(digest(p), before)
        # no moov at all
        q = os.path.join(self.tmp, 'junk.m4a')
        with open(q, 'wb') as f:
            f.write(struct.pack('>I4s', 16, b'free') + b'\0' * 8 + struct.pack('>I4s', 1000, b'mdat') + b'\0' * 992)
        rc, j = run('--gain', '-4', q)
        self.assertEqual((rc, j['error']), (3, 'no moov'))
        # a file whose frames are garbage: unreadable, untouched
        r = self.copy('stereo')
        with open(r, 'r+b') as f:
            data = f.read()
            f.seek(data.find(b'mdat') + 4 + 100000)   # (~270 frames in: past the 64 checked first)
            f.write(bytes(range(256)) * 8)
        rc, j = run('--gain', '-4', r)
        self.assertEqual(rc, 0, j)   # past the first 64 frames: the readable ones move, the hit ones stay as they were
        self.assertGreater(j['bad'], 0, j)
        self.assertEqual(j['changed'] + j['silent'] + j['bad'], j['frames'], j)
        # garbage from the first frame on: refused before anything is written
        r = self.copy('stereo')
        with open(r, 'r+b') as f:
            data = f.read()
            f.seek(data.find(b'mdat') + 4)
            f.write(bytes((i * 37 + 11) & 255 for i in range(20000)))
        before = digest(r)
        rc, j = run('--gain', '-4', r)
        self.assertEqual((rc, j['error'], j['changed']), (3, 'unreadable frames', 0), j)
        self.assertEqual(digest(r), before)

    def test_usage(self):
        self.assertEqual(subprocess.run([TOOL], capture_output=True).returncode, 2)
        self.assertEqual(subprocess.run([TOOL, '--gain', '99', self.fx['stereo']], capture_output=True).returncode, 2)
        self.assertEqual(subprocess.run([TOOL, '--measure', os.path.join(self.tmp, 'none.m4a')], capture_output=True).returncode, 1)


if __name__ == '__main__':
    unittest.main()
