'use strict';
// SPDX-License-Identifier: GPL-3.0-or-later
// rg.js: the iAP2 route guidance parser, the state the app's card reads, the tap receiver, the read-only probe.
// No car: node test/test_rg.js (Node 8 and later; the probe's ELF fixtures need a C compiler, else that part is skipped)
const assert = require('assert');
const fs = require('fs');
const os = require('os');
const path = require('path');
const cp = require('child_process');
const dgram = require('dgram');
const rg = require('../rg.js');
const F = require('./rg_frames.js');

const results = [];
async function t(name, fn) {
    try { await fn(); results.push('ok   ' + name); } catch (e) { results.push('FAIL ' + name + '\n' + (e && e.stack || e)); }
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const feed = (g, msgs) => msgs.forEach((m) => g.onMessage(m));

async function main() {
    await t('parse: a message, one in an iAP2 link packet, bad lengths dropped whole', () => {
        const m = F.update({ state: 1, dist: 450 });
        const p = rg.parseMessage(m);
        assert.strictEqual(p.msgid, 0x5201);
        assert.deepStrictEqual(p.params.map((x) => x.id), [0, 1, 0x0A]);
        const link = Buffer.concat([Buffer.from([0xff, 0x5a, 0, m.length + 10, 0x40, 1, 2, 0x0a, 0]), m, Buffer.from([0])]);
        assert.strictEqual(rg.parseMessage(link).msgid, 0x5201, 'FF5A taken off');
        assert.strictEqual(rg.parseMessage(m.slice(0, m.length - 1)), null, 'shorter than its length');
        const bad = Buffer.from(m); bad.writeUInt16BE(3, 6);
        assert.strictEqual(rg.parseMessage(bad), null, 'a TLV under 4 bytes');
        const over = Buffer.from(m); over.writeUInt16BE(200, 6);
        assert.strictEqual(rg.parseMessage(over), null, 'a TLV past the end');
        assert.strictEqual(rg.parseMessage(Buffer.from('hello world')), null);
        assert.strictEqual(rg.parseMessage('4040'), null);
    });

    await t('Kakao Navi drive: the turn, the distance counting down, the next turn, what is left', () => {
        const g = new rg.Guidance();
        feed(g, F.KAKAO);
        const s = g.snapshot();
        assert.strictEqual(s.st, 1);
        assert.strictEqual(s.src, '카카오내비');
        assert.strictEqual(s.dist, 430, 'the last update');
        assert.strictEqual(s.du, 2);
        assert.deepStrictEqual(s.cur, { t: 2, s: 0, road: '중앙로 방면' });
        assert.deepStrictEqual(s.next, { t: 3, s: 0, road: '한강대로', dist: 4700 });
        assert.strictEqual(s.left, 12300);
        assert.strictEqual(s.time, 1080);
        assert.strictEqual(s.dest, '시청역');
        // a delta with only the distance keeps the rest
        g.onMessage(F.update({ dist: 120 }));
        assert.strictEqual(g.snapshot().dist, 120);
        assert.strictEqual(g.snapshot().cur.road, '중앙로 방면');
        // the turn taken: the list moves on, the next maneuver is now the current one
        g.onMessage(F.update({ list: [1, 2], dist: 4650 }));
        assert.strictEqual(g.snapshot().cur.t, 3);
        assert.strictEqual(g.snapshot().next.t, 12, 'arrival next');
    });

    await t('the current maneuver with no list: the lowest index; no list and no state: nothing to draw until a maneuver', () => {
        const g = new rg.Guidance();
        assert.strictEqual(g.snapshot(), null);
        g.onMessage(F.update({ dist: 300 }));
        assert.strictEqual(g.snapshot(), null, 'a distance alone');
        g.onMessage(F.maneuver({ index: 5, type: 1, road: '좌회전 도로' }));
        g.onMessage(F.maneuver({ index: 6, type: 2 }));
        const s = g.snapshot();
        assert.strictEqual(s.cur.t, 1);
        assert.strictEqual(s.next.t, 2, 'index + 1');
        assert.strictEqual(s.dist, 300);
    });

    await t('route end, another app, a new session: the old guidance goes', () => {
        const g = new rg.Guidance();
        feed(g, F.KAKAO);
        g.onMessage(F.update({ state: 0 }));
        assert.strictEqual(g.snapshot(), null, 'no route');
        feed(g, F.KAKAO);
        g.onMessage(F.update({ source: 'Maps' }));
        assert.ok(!g.snapshot() || !g.snapshot().cur, 'another source: the Kakao maneuvers are gone');
        feed(g, F.KAKAO);
        g.onMessage(F.message(0x1D00, []));
        assert.strictEqual(g.snapshot(), null, 'identification start: a new session');
        // arrived, then a new route: the old maneuvers go
        feed(g, F.KAKAO);
        g.onMessage(F.update({ state: 2 }));
        assert.strictEqual(g.snapshot().st, 2, 'arrived is drawn');
        g.onMessage(F.update({ state: 1 }));
        assert.ok(!g.snapshot().cur, 'a new route after arriving');
        // rerouting keeps them until the phone sends the new ones
        feed(g, F.KAKAO);
        g.onMessage(F.update({ state: 5 }));
        g.onMessage(F.update({ state: 1 }));
        assert.strictEqual(g.snapshot().cur.t, 2);
    });

    await t('angles: signed, out of range dropped; a roundabout with no angle keeps its type', () => {
        const g = new rg.Guidance();
        g.onMessage(F.update({ state: 1, list: [0] }));
        g.onMessage(F.maneuver({ index: 0, type: 50, exitAngle: -45, roads: [-90, 0, 1000, 90] }));
        assert.deepStrictEqual(g.snapshot().cur, { t: 50, a: -45, roads: [-90, 0, 90] });
        g.onMessage(F.maneuver({ index: 0, exitAngle: 1000 }));
        assert.strictEqual(g.snapshot().cur.a, undefined, '1000: no angle');
        assert.strictEqual(g.snapshot().cur.t, 50, 'a delta of one maneuver keeps its type');
        const r = new rg.Guidance();
        r.onMessage(F.update({ state: 1, list: [0] }));
        r.onMessage(F.maneuver({ index: 0, type: 6, road: '공주IC 방면' }));
        assert.deepStrictEqual(r.snapshot().cur, { t: 6, road: '공주IC 방면' });
    });

    await t('lanes: shown when the update says so, for its lane guidance index', () => {
        const g = new rg.Guidance();
        feed(g, F.KAKAO);
        g.onMessage(F.lanes({ index: 3, lanes: [{ status: 0, angles: [-90] }, { status: 2, angles: [0, 90], hi: 90 }, { status: 1, angles: [90] }] }));
        assert.strictEqual(g.snapshot().lanes, undefined, 'not showing');
        g.onMessage(F.update({ laneIndex: 3, laneShowing: 1 }));
        assert.deepStrictEqual(g.snapshot().lanes, [{ st: 0, a: [-90] }, { st: 2, a: [0, 90], h: 90 }, { st: 1, a: [90] }]);
        g.onMessage(F.update({ laneShowing: 0 }));
        assert.strictEqual(g.snapshot().lanes, undefined);
    });

    await t('strings: NUL-terminated UTF-8, control characters out, capped', () => {
        const g = new rg.Guidance();
        g.onMessage(F.update({ state: 1, list: [0], road: 'a\u0007b\nc ' + 'x'.repeat(400) }));
        g.onMessage(F.maneuver({ index: 0, type: 1, road: '서울\u0000garbage' }));
        const s = g.snapshot();
        assert.strictEqual(s.cur.road, '서울');
        assert.ok(/^ab c x+$/.test(s.road) && s.road.length === 160, s.road.length);
    });

    await t('fuzz: 20000 damaged messages never throw, the state stays drawable', () => {
        const g = new rg.Guidance();
        const base = F.KAKAO.concat([F.lanes({ index: 1, lanes: [{ status: 2, angles: [0] }] }), F.update({ laneIndex: 1, laneShowing: 1 })]);
        let seed = 7;
        const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
        for (let i = 0; i < 20000; i++) {
            const m = Buffer.from(base[rnd(base.length)]);
            const k = 1 + rnd(4);
            for (let j = 0; j < k; j++) m[rnd(m.length)] = rnd(256);
            const cut = rnd(3) === 0 ? m.slice(0, rnd(m.length + 1)) : m;
            g.onMessage(cut);
            const s = g.snapshot();
            if (s) JSON.stringify(s);
        }
        feed(g, F.KAKAO);
        assert.ok(g.snapshot() && g.snapshot().cur, 'good messages still read');
    });

    await t('receiver: the tap\'s datagrams on 127.0.0.1, hello / live, another carplay pid, carplay gone', async () => {
        const logs = [];
        let changes = 0;
        const r = new rg.Receiver({ port: 0, log: (m) => logs.push(m), onChange: () => { changes++; } });
        const lo = { address: '127.0.0.1' };
        r.datagram(Buffer.from('XXXX0000000000'), lo);
        assert.strictEqual(r.counts.bad, 1);
        r.datagram(F.datagram(1, 100, F.KAKAO[0]), { address: '10.0.0.2' });
        assert.strictEqual(r.tap, 'none', 'not from this unit');
        r.datagram(F.datagram(2, 100, Buffer.from('dec=_ZN14NmeIAP2Message6DecodeEPKhi')), lo);
        assert.strictEqual(r.tap, 'hello');
        assert.ok(logs.some((l) => /tap loaded/.test(l)));
        F.KAKAO.forEach((m) => r.datagram(F.datagram(1, 100, m), lo));
        assert.strictEqual(r.tap, 'live');
        assert.strictEqual(r.g.snapshot().dist, 430);
        r.datagram(F.datagram(1, 200, F.update({ dist: 5 })), lo);
        assert.strictEqual(r.g.snapshot(), null, 'another carplay: the old guidance is gone');
        F.KAKAO.forEach((m) => r.datagram(F.datagram(1, 200, m), lo));
        r.carplayGone();
        assert.strictEqual(r.g.snapshot(), null);
        assert.strictEqual(r.tap, 'hello');
        assert.ok(changes > 3);
        const doc = JSON.parse(rg.guideText(r, 'RG carplay 13002 | dec NmeSDK>NmeVfs'));
        assert.deepStrictEqual(doc, { v: 1, tap: 'hello', probe: 'RG carplay 13002 | dec NmeSDK>NmeVfs' });
        F.KAKAO.forEach((m) => r.datagram(F.datagram(1, 300, m), lo));
        assert.strictEqual(JSON.parse(rg.guideText(r)).g.cur.road, '중앙로 방면');
    });

    await t('receiver: a real UDP socket bound to 127.0.0.1', async () => {
        const got = [];
        const r = new rg.Receiver({ port: 0, log: () => {}, onChange: (x) => got.push(x.tap) });
        r.start();
        await new Promise((res) => r.sock.once('listening', res));
        const port = r.sock.address().port;
        assert.strictEqual(r.sock.address().address, '127.0.0.1');
        const c = dgram.createSocket('udp4');
        for (const m of F.KAKAO) await new Promise((res) => c.send(F.datagram(1, 42, m), port, '127.0.0.1', res));
        for (let i = 0; i < 100 && !(r.g.snapshot() && r.g.snapshot().dist === 430); i++) await sleep(10);
        c.close();
        r.stop();
        assert.strictEqual(r.g.snapshot().dist, 430);
        assert.strictEqual(r.tap, 'live');
    });

    // the probe against ELF fixtures: a Cinemo-like library defining NmeIAP2Message::Decode, another importing it, a
    // carplay program importing CinemoCreateIAP, and a /proc that maps them
    const gcc = (() => { try { cp.execFileSync('gcc', ['--version'], { stdio: 'ignore' }); return true; } catch (e) { return false; } })();
    await t('probe: carplay\'s Cinemo objects, who defines and who imports the iAP2 symbols, its unit' + (gcc ? '' : ' (skipped: no gcc)'), async () => {
        if (!gcc) return;
        const dir = fs.mkdtempSync(path.join(process.env.RG_TMP || os.tmpdir(), 'rgprobe-'));
        try {
            const c = (name, src, args) => { fs.writeFileSync(path.join(dir, name + '.c'), src); cp.execFileSync('gcc', ['-shared', '-fPIC', '-o', path.join(dir, name), path.join(dir, name + '.c')].concat(args || [])); };
            c('libNmeSDK.so.3', 'int dec(void*s,const unsigned char*d,int n) __asm__("_ZN14NmeIAP2Message6DecodeEPKhi");\n' +
                'int dec(void*s,const unsigned char*d,int n){return n;}\nvoid*CinemoCreateIAP(void**o){return 0;}\n' +
                'void rg(void) __asm__("_ZN10ICinemoIAP25StartRouteGuidanceUpdatesEv");\nvoid rg(void){}\n');
            c('libNmeVfs.so', 'int dec(void*s,const unsigned char*d,int n) __asm__("_ZN14NmeIAP2Message6DecodeEPKhi");\n' +
                'int vfs(void){return dec(0,0,0);}\n', ['-L' + dir, '-l:libNmeSDK.so.3']);
            fs.writeFileSync(path.join(dir, 'main.c'), 'void*CinemoCreateIAP(void**o);\nint main(void){return CinemoCreateIAP(0)!=0;}\n');
            cp.execFileSync('gcc', ['-o', path.join(dir, 'carplay'), path.join(dir, 'main.c'), '-L' + dir, '-l:libNmeSDK.so.3']);
            fs.writeFileSync(path.join(dir, 'other.so'), 'not an elf');
            const syms = rg.dynsyms(path.join(dir, 'libNmeVfs.so'), /NmeIAP2Message/);
            assert.deepStrictEqual(syms, [{ name: rg.SYMS.dec, def: false }]);
            assert.deepStrictEqual(rg.dynsyms(path.join(dir, 'libNmeSDK.so.3'), /NmeIAP2Message/), [{ name: rg.SYMS.dec, def: true }]);
            assert.strictEqual(rg.dynsyms(path.join(dir, 'other.so'), /./), null);
            const proc = path.join(dir, 'proc');
            const fake = (pid, comm, files, uid, unit) => {
                const p = path.join(proc, String(pid));
                if (!fs.existsSync(proc)) fs.mkdirSync(proc);   // (no recursive mkdir on Node 8)
                fs.mkdirSync(p);
                fs.writeFileSync(path.join(p, 'comm'), comm + '\n');
                fs.writeFileSync(path.join(p, 'maps'), files.map((f, i) => '7f0000' + i + '000-7f0000' + i + 'fff r-xp 00000000 08:01 1' + i + '    ' + f).join('\n') + '\n');
                fs.writeFileSync(path.join(p, 'status'), 'Name:\t' + comm + '\nUid:\t' + uid + '\t' + uid + '\t' + uid + '\t' + uid + '\n');
                fs.writeFileSync(path.join(p, 'cgroup'), '1:name=systemd:/system.slice/' + unit + '\n');
            };
            fake(812, 'carplay', [path.join(dir, 'carplay'), path.join(dir, 'libNmeSDK.so.3'), path.join(dir, 'libNmeVfs.so'), '/lib/libc.so.6'], 13002, 'carplay.service');
            fake(90, 'systemd', ['/lib/systemd/systemd'], 0, 'init.scope');
            const shows = [];
            const res = await rg.probe({ procDir: proc, systemctl: (args, cb) => { shows.push(args); cb(null, 'User=cia_13002\nEnvironment=LD_PRELOAD=/usr/lib/libschedconfig.so.1\nEnvironmentFiles=/run/woc-preload/carplay.env (ignore_errors=yes)\nRestrictAddressFamilies=AF_UNIX AF_NETLINK\n'); } });
            assert.strictEqual(res.code, 'RG carplay 13002 | dec NmeSDK>NmeVfs | snd - | cci NmeSDK>carplay | rgs 1 | env schedconfig+ef | af AF_UNIX AF_NETLINK', res.code);
            assert.strictEqual(res.pid, 812);
            assert.strictEqual(shows[0][1], 'carplay.service');
            assert.ok(res.lines.some((l) => l === 'rg proc carplay pid 812 uid 13002 unit carplay.service libs NmeSDK,NmeVfs'), res.lines.join('\n'));
            assert.ok(res.lines.some((l) => /^rg sym\+ _ZN10ICinemoIAP25StartRouteGuidanceUpdatesEv NmeSDK$/.test(l)), res.lines.join('\n'));
            assert.ok(res.lines.some((l) => /^rg unit carplay.service User=cia_13002$/.test(l)));
            // no carplay: said so
            fs.writeFileSync(path.join(proc, '812', 'comm'), 'idle\n');
            fs.writeFileSync(path.join(proc, '812', 'maps'), '');
            assert.strictEqual((await rg.probe({ procDir: proc })).code, 'RG no carplay');
        } finally {
            cp.execFileSync('rm', ['-rf', dir]);
        }
    });

    console.log(results.join('\n'));
    process.exit(results.some((r) => r.indexOf('FAIL') === 0) ? 1 : 0);
}
main().catch((e) => { console.error(e); process.exit(1); });
