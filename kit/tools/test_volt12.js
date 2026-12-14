'use strict';
// apps/mytube/volt12.js: the 12 V battery's voltage over the diagnostic transport - read only (22, OBD 01), the first
// unit that answers kept, a silent or refusing one passed over, three misses in a row: searched again; no link: null,
// never throws. 0.1.22: the link up at once and a read only once it is available, the transport's verdict heeded (busy:
// sent again), array-like frames read, and a search that finds nothing says why for each source.
//   node kit/tools/test_volt12.js
const assert = require('assert');
const path = require('path');
const volt12 = require(path.join(__dirname, '..', '..', 'apps', 'mytube', 'volt12.js'));

const mkLog = () => ({ lines: [], info(s) { this.lines.push(s); }, warn(s) { this.lines.push('warn ' + s); } });
let log = mkLog();
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

/** units: { 'ecu/did' or 'ecu/obd42': mV | 'refuse' | {pending: mV} | {verdict: 'X'} }; anything else: no answer.
 *  opts.avail: the transport's availability (true, false, undefined: it never says); opts.frame(bytes): the frame's form */
function car(units, opts) {
    const op = Object.assign({ avail: true, frame: (b) => Buffer.from(b) }, opts || {});
    const c = { units, reqs: [], fn: null, avail: null };
    c.signals = {
        proxy: async (iface, inst) => ({ iface, inst }),
        on: async (p, name, fn) => { assert.strictEqual(name, 'sendTasuResponse'); c.fn = fn; },
        onAvailable: async (p, fn) => { c.avail = fn; if (op.avail !== undefined) fn(op.avail); },
        call: async (p, m, r) => {
            assert.strictEqual(m, 'sendTasuRequest');
            assert.ok(r.serviceID === 0x22 || r.serviceID === 0x01, 'read only: ' + r.serviceID);
            assert.strictEqual(r.udsDataLength, r.udsData.length);
            const obd = r.serviceID === 0x01;
            const key = r.targetAddress.toString(16) + '/' + (obd ? 'obd' + r.udsData[0].toString(16) : ((r.udsData[0] << 8) | r.udsData[1]).toString(16));
            c.reqs.push(r.serviceID.toString(16) + ' ' + key);
            const a = c.units[key];
            if (a && a.verdict) { const vd = a.verdict; if (a.once) delete a.verdict; return { TasuErrorEnum: vd }; }
            const send = (uds, ecu) => setImmediate(() => c.fn({ udsResponse: op.frame([0, 0, 0, 0, 0, 0, ecu === undefined ? r.targetAddress : ecu, 0, 0].concat(uds)), errorCode: 'NO_ERROR' }));
            const pos = (mv) => (obd ? [0x41, r.udsData[0]] : [0x62, r.udsData[0], r.udsData[1]]).concat([mv >> 8, mv & 0xFF]);
            // another app's traffic: another unit's answer, and this unit's answer to another identifier, never count
            send(pos(0x3000), 0x60);
            send([0x62, 0x40, 0x2B, 0x30, 0x00]);
            if (a === 'refuse') send([0x7F, r.serviceID, 0x31]);
            else if (typeof a === 'number') send(pos(a));
            else if (a && a.pending) { send([0x7F, r.serviceID, 0x78]); setTimeout(() => send(pos(a.pending)), 80); }
            return { TasuErrorEnum: 'NO_ERROR' };
        },
    };
    return c;
}
const fast = { missMs: 60, pendingMs: 400, searchAgainMs: 300, linkWaitMs: 150, busyMs: 10 };
const near = (v, x) => v !== null && Math.abs(v - x) < 1e-9;

(async () => {
    // the reply's parsing: 22 F442 / 5853, OBD 01 42
    assert.ok(near(volt12.volts([0x62, 0xF4, 0x42, 0x31, 0x38], 0xF442), 12.6));
    assert.ok(near(volt12.volts([0x62, 0xF4, 0x42, 0x31, 0x38], { did: 0xF442 }), 12.6));
    assert.ok(near(volt12.volts([0x41, 0x42, 0x31, 0x38], { obd: 0x42 }), 12.6));
    assert.strictEqual(volt12.volts([0x62, 0xF4, 0x42, 0xFF, 0xFF], 0xF442), null, 'all FF (65.5 V): none');
    assert.strictEqual(volt12.volts([0x62, 0x58, 0x53, 0x31, 0x38], 0xF442), null, 'another identifier');
    assert.strictEqual(volt12.volts([0x41, 0x0C, 0x31, 0x38], { obd: 0x42 }), null, 'another PID');
    assert.strictEqual(volt12.volts([0x7F, 0x22, 0x31], 0xF442), null, 'a refusal');
    assert.deepStrictEqual(['NO_ERROR', 'BUSY', 'NO_ERROR', 'X'], [volt12.verdict(undefined), volt12.verdict({ TasuErrorEnum: 'BUSY' }), volt12.verdict({}), volt12.verdict('X')]);
    assert.deepStrictEqual(volt12.SOURCES.map((s) => s.ecu.toString(16) + '/' + (s.obd ? 'obd' + s.obd.toString(16) : s.did.toString(16))),
        ['12/f442', '12/obd42', '13/f442', '18/f442', '12/5853', '40/f442'], 'eDrive\'s order');

    // the engine unit refuses F442 (a G20 320i's), answers OBD 01 42 after a "pending"; kept after that
    let c = car({ '12/f442': 'refuse', '12/obd42': { pending: 12450 } });
    let v = volt12(c.signals, log, fast);
    assert.strictEqual(v.status(), 'not asked');
    assert.ok(near(await v.read(), 12.45), 'OBD 42 after pending');
    assert.strictEqual(v.status(), 'engine unit (OBD 42)');
    c.units['12/obd42'] = 11800;
    assert.ok(near(await v.read(), 11.8));
    assert.deepStrictEqual(c.reqs, ['22 12/f442', '1 12/obd42', '1 12/obd42'], 'read only, the found one kept: ' + c.reqs);
    assert.ok(log.lines.some((l) => l === 'battery voltage: from the engine unit OBD 42 (unit 12), 12.45 V'), log.lines.join('\n'));

    // array-like frames (0.1.22: they were dropped) and a busy transport (sent again)
    c = car({ '12/f442': { verdict: 'TEMPORARILY_NOT_ACCEPTED', once: true } }, { frame: (b) => Object.assign({ length: b.length }, b) });
    v = volt12(c.signals, log, fast);
    const first = v.read();
    c.units['12/f442'].pending = 12600;
    assert.ok(near(await first, 12.6), 'busy, then the frame as an array-like');
    assert.deepStrictEqual(c.reqs, ['22 12/f442', '22 12/f442'], 'sent again once busy');

    // the engine units silent (asleep, parked): the body controller's
    c = car({ '40/f442': 12300 });
    v = volt12(c.signals, log, fast);
    assert.ok(near(await v.read(), 12.3));
    assert.strictEqual(v.status(), 'body controller (F442)');
    // it stops answering: null for three reads, then the search starts over and finds the battery sensor
    delete c.units['40/f442'];
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(await v.read(), null);
    c.units['12/5853'] = 12700;
    assert.ok(near(await v.read(), 12.7), 'third miss: searched again');
    assert.strictEqual(v.status(), 'battery sensor (5853)');

    // nothing answers: null, why for each source said once, and no new search until searchAgainMs
    log = mkLog();
    c = car({ '12/f442': 'refuse', '18/f442': { verdict: 'INVALID_PARAMETER' }, '12/5853': 0xFFFF });
    v = volt12(c.signals, log, fast);
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(v.status(), 'none');
    const n = c.reqs.length;
    assert.strictEqual(n, volt12.SOURCES.length, 'each source asked once');
    const why = log.lines.find((l) => /no control unit answered/.test(l));
    assert.ok(why, log.lines.join('\n'));
    ['engine unit F442: NRC 31', 'engine unit OBD 42: no reply', 'gearbox unit F442: transport: INVALID_PARAMETER',
        'battery sensor 5853: out of range (62 58 53 FF FF)', 'body controller F442: no reply'].forEach((x) => assert.ok(why.indexOf(x) >= 0, x + ' in ' + why));
    assert.ok(/\d+ frames meanwhile/.test(why), why);
    assert.strictEqual(log.lines.filter((l) => /^battery voltage: frame /.test(l)).length, 3, 'the first 3 frames in hex: ' + log.lines.join('\n'));
    assert.ok(log.lines.some((l) => /^battery voltage: frame 00 00 00 00 00 00 60 00 00 62 F4 42 30 00/.test(l)), log.lines.join('\n'));
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(c.reqs.length, n, 'not asked again so soon');
    await wait(320);
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(log.lines.filter((l) => /no control unit answered/.test(l)).length, 1, 'the same outcome said once');
    c.units['40/f442'] = 12000;
    await wait(320);
    assert.ok(near(await v.read(), 12.0), 'asked again later');

    // the link: not available yet - nothing sent, and no search used up; available: asked at once
    log = mkLog();
    c = car({ '12/f442': 12500 }, { avail: false });
    v = volt12(c.signals, log, fast);
    await wait(200);
    assert.strictEqual(await v.read(), null);
    assert.deepStrictEqual(c.reqs, [], 'nothing sent while not available');
    assert.ok(log.lines.indexOf('battery voltage: waiting for the diagnostic link') >= 0, log.lines.join('\n'));
    c.avail(true);
    assert.ok(near(await v.read(), 12.5), 'once available');
    // a unit that never says: tried after linkWaitMs
    c = car({ '12/f442': 12500 }, { avail: undefined });
    v = volt12(c.signals, log, fast);
    await wait(20);
    assert.strictEqual(await v.read(), null, 'not yet');
    assert.deepStrictEqual(c.reqs, []);
    await wait(200);
    assert.ok(near(await v.read(), 12.5), 'after linkWaitMs');

    // reads one at a time: two at once still get one answer each
    c = car({ '12/f442': 12600 });
    v = volt12(c.signals, log, fast);
    await wait(10);
    const both = await Promise.all([v.read(), v.read()]);
    assert.ok(near(both[0], 12.6) && near(both[1], 12.6), String(both));

    // no diagnostic link on this unit (the Store took the interface out): null, said once, never throws
    log = mkLog();
    const none = { proxy: async () => { throw new Error('no config for InternalTasu'); }, on: async () => undefined, call: async () => undefined };
    v = volt12(none, log, fast);
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(await v.read(), null);
    assert.ok(/^no link: no config/.test(v.status()), v.status());
    assert.strictEqual(log.lines.filter((l) => /no diagnostic link/.test(l)).length, 1, 'said once');
    // the request itself failing (the transport refused it): a miss, said why
    log = mkLog();
    c = car({ '12/f442': 12600 });
    c.signals.call = async () => { throw new Error('proxy not available'); };
    v = volt12(c.signals, log, fast);
    await wait(10);
    assert.strictEqual(await v.read(), null);
    assert.ok(log.lines.some((l) => /engine unit F442: request failed: proxy not available/.test(l)), log.lines.join('\n'));
    console.log('volt12: OK');
})().catch((e) => { console.error(e); process.exit(1); });
