'use strict';
// SPDX-License-Identifier: GPL-3.0-or-later
// uplink.js: the phone's hotspot joined again through mgu-uplink - its status read, the last connection kept, a join
// asked on its control socket by the driver's Connect and by itself (on its schedule, while MyTube is on screen).
// No car: node test/test_uplink.js (Node 8 and later)
const assert = require('assert');
const fs = require('fs');
const os = require('os');
const path = require('path');
const net = require('net');
const { Uplink, readStatus } = require('../uplink.js');

const results = [];
async function t(name, fn) {
    try { await fn(); results.push('ok   ' + name); } catch (e) { results.push('FAIL ' + name + '\n' + (e && e.stack || e)); }
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const HOTSPOT = 'iPhone (12)';

async function main() {
    // TMPDIR: this test's unix socket needs a folder that allows one
    const dir = fs.mkdtempSync(path.join(process.env.TMPDIR || os.tmpdir(), 'uplink-'));
    const statusFile = path.join(dir, 'status.json'), ctlSock = path.join(dir, 'ctl.sock'), lastFile = path.join(dir, 'state', 'net-last.json');
    fs.mkdirSync(path.join(dir, 'state'));
    const status = (o) => fs.writeFileSync(statusFile, JSON.stringify(o));
    const wifi = (link, extra) => Object.assign({ enabled: true, link: link, networks: [], saved: [HOTSPOT, 'Home'], scanning: false, error: null, allow5ghz: false }, extra || {});
    // the uplink's control socket: one JSON line in, one out; what it was asked kept
    const asked = [];
    let answer = { ok: true };
    const server = net.createServer((c) => {
        let buf = '';
        c.on('data', (d) => {
            buf += d;
            const i = buf.indexOf('\n');
            if (i < 0) return;
            asked.push(JSON.parse(buf.slice(0, i)));
            c.end(JSON.stringify(answer) + '\n');
        });
    });
    await new Promise((r) => server.listen(ctlSock, r));
    let now = 1000000;
    const logs = [], changes = [];
    const make = () => new Uplink({ statusFile, ctlSock, lastFile, log: (m) => logs.push(m), onChange: (o) => changes.push(o), now: () => now });
    try {
        await t('status: read field by field; none, or not one, is null', () => {
            assert.strictEqual(readStatus(path.join(dir, 'none.json')), null);
            fs.writeFileSync(path.join(dir, 'bad.json'), '{"state": 3}');
            assert.strictEqual(readStatus(path.join(dir, 'bad.json')), null);
            status({ device: { kind: 'iphone', name: 'Apple Inc. iPhone' }, state: 'online', error: null, wifi: wifi('idle', { paused: 'carplay' }) });
            const s = readStatus(statusFile);
            assert.strictEqual(s.kind, 'phone');
            assert.deepStrictEqual(s.wifi.saved, [HOTSPOT, 'Home']);
            assert.strictEqual(s.wifi.paused, 'carplay');
        });

        await t('online through the hotspot: kept as the last connection (root 0600), its name never logged', () => {
            status({ device: { kind: 'wifi', name: HOTSPOT }, state: 'online', error: null, wifi: wifi('online', { ssid: HOTSPOT, ip: '172.20.10.2' }) });
            const u = make();
            u.tick();
            assert.deepStrictEqual(JSON.parse(fs.readFileSync(lastFile, 'utf8')), { kind: 'wifi', ssid: HOTSPOT });
            assert.strictEqual((fs.statSync(lastFile).mode & 0o777).toString(8), '600');
            const s = u.summary();
            assert.strictEqual(s.online, true);
            assert.strictEqual(s.via, 'wifi');
            assert.strictEqual(s.name, HOTSPOT);
            assert.ok(logs.length && logs.every((l) => l.indexOf('iPhone') < 0), logs.join('\n'));
        });

        await t('offline, MyTube on screen, the setting on: the last network joined at once (no password), then on the schedule', async () => {
            asked.length = 0;
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle', { paused: 'carplay' }) });
            const u = make();
            assert.strictEqual(u.target(), null, 'nothing read yet');
            u.want(true, true);
            await sleep(100);
            assert.deepStrictEqual(asked, [{ op: 'wifi-connect', ssid: HOTSPOT }]);
            const s = u.summary();
            assert.strictEqual(s.online, false);
            assert.strictEqual(s.can, true);
            assert.strictEqual(s.target, HOTSPOT);
            assert.strictEqual(s.joining, true, 'joining while the uplink takes it up');
            assert.strictEqual(s.paused, 'carplay');
            // the uplink did not get it: nothing more until 20 s on
            now += 19000; u.tick(); await sleep(50);
            assert.strictEqual(asked.length, 1, 'not again within 20 s');
            now += 2000; u.tick(); await sleep(100);
            assert.strictEqual(asked.length, 2, 'again after 20 s');
            now += 50000; u.tick(); await sleep(50);
            assert.strictEqual(asked.length, 2, 'then a minute');
            now += 15000; u.tick(); await sleep(100);
            assert.strictEqual(asked.length, 3);
            // MyTube off screen: none by itself
            u.want(true, false);
            now += 3600000; u.tick(); await sleep(50);
            assert.strictEqual(asked.length, 3, 'not while MyTube is not on screen');
            // on screen again: at once
            u.want(true, true); await sleep(100);
            assert.strictEqual(asked.length, 4, 'MyTube back: at once');
            // online: the schedule starts over
            status({ device: { kind: 'wifi', name: HOTSPOT }, state: 'online', error: null, wifi: wifi('online', { ssid: HOTSPOT }) });
            u.tick();
            assert.strictEqual(u.summary().joining, false);
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle') });
            now += 1000; u.tick(); await sleep(100);
            assert.strictEqual(asked.length, 5, 'offline again: at once');
        });

        await t('the setting off: none by itself; Connect still joins', async () => {
            asked.length = 0;
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle') });
            const u = make();
            u.want(false, true);
            await sleep(50);
            assert.strictEqual(asked.length, 0);
            const r = await u.connect();
            assert.deepStrictEqual(r, { ok: true, error: undefined });
            assert.deepStrictEqual(asked, [{ op: 'wifi-connect', ssid: HOTSPOT }]);
        });

        await t('Wi-Fi switched off in the Store, no saved network, a last connection over USB: nothing asked', async () => {
            asked.length = 0;
            status({ device: null, state: 'searching', error: null, wifi: wifi('off', { enabled: false }) });
            const u = make();
            u.want(true, true);
            assert.strictEqual(u.summary().can, false);
            assert.strictEqual(u.summary().wifi, 'off');
            assert.strictEqual((await u.connect()).error, 'Wi-Fi off');
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle', { saved: ['Home', 'Office'] }) });
            u.tick();
            assert.strictEqual(u.target(), null, 'the last network is not saved (and more than one other)');
            fs.writeFileSync(lastFile, JSON.stringify({ kind: 'phone', ssid: null }));
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle', { saved: ['Home'] }) });
            const v = make();
            v.tick();
            assert.strictEqual(v.summary().last, 'phone');
            assert.strictEqual(v.target(), null, 'last over a USB phone: no Wi-Fi joined in its place');
            await sleep(50);
            assert.strictEqual(asked.length, 0);
            fs.writeFileSync(lastFile, JSON.stringify({ kind: 'wifi', ssid: HOTSPOT }));
        });

        await t('no last connection, one saved network: that one', () => {
            fs.unlinkSync(lastFile);
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle', { saved: [HOTSPOT] }) });
            const u = make();
            u.tick();
            assert.strictEqual(u.target(), HOTSPOT);
            fs.writeFileSync(lastFile, JSON.stringify({ kind: 'wifi', ssid: HOTSPOT }));
        });

        await t('the uplink refuses: said to the app, the network not in the log; no uplink at all: said so', async () => {
            asked.length = 0;
            answer = { ok: false, error: 'could not join ' + JSON.stringify(HOTSPOT) + ' (wrong password, or out of range)' };
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle') });
            const u = make();
            logs.length = 0;
            const r = await u.connect();
            assert.strictEqual(r.ok, false);
            assert.ok(/could not join/.test(u.summary().error));
            assert.strictEqual(u.summary().joining, false, 'refused: not joining');
            assert.ok(logs.every((l) => l.indexOf('iPhone') < 0), logs.join('\n'));
            answer = { ok: true };
            const gone = new Uplink({ statusFile, ctlSock: path.join(dir, 'nothing.sock'), lastFile, now: () => now });
            gone.tick();
            assert.strictEqual((await gone.connect()).error, 'no uplink');
        });

        await t('the app told of each change once', async () => {
            changes.length = 0;
            status({ device: null, state: 'searching', error: null, wifi: wifi('idle') });
            const u = make();
            u.tick(); u.tick();
            assert.strictEqual(changes.length, 1);
            status({ device: { kind: 'wifi', name: HOTSPOT }, state: 'online', error: null, wifi: wifi('online', { ssid: HOTSPOT }) });
            u.tick(); u.tick();
            assert.strictEqual(changes.length, 2);
            assert.strictEqual(changes[1].online, true);
        });
    } finally {
        server.close();
        fs.readdirSync(path.join(dir, 'state')).forEach((f) => fs.unlinkSync(path.join(dir, 'state', f)));
        fs.rmdirSync(path.join(dir, 'state'));
        fs.readdirSync(dir).forEach((f) => { try { fs.unlinkSync(path.join(dir, f)); } catch (e) { /* the socket */ } });
        fs.rmdirSync(dir);
    }
    console.log(results.join('\n'));
    process.exit(results.some((r) => r.indexOf('FAIL') === 0) ? 1 : 0);
}
main().catch((e) => { console.error(e); process.exit(1); });
