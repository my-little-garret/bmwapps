'use strict';
// apps/mytube/volt12.js: the 12 V battery's voltage over the diagnostic transport - read only (22), the first unit that
// answers kept, a silent or refusing one passed over, three misses in a row: searched again; no link: null, never throws.
//   node kit/tools/test_volt12.js
const assert = require('assert');
const path = require('path');
const volt12 = require(path.join(__dirname, '..', '..', 'apps', 'mytube', 'volt12.js'));

const log = { lines: [], info(s) { this.lines.push(s); }, warn(s) { this.lines.push('warn ' + s); } };

/** units: { 'ecu/did': mV | 'refuse' | 'pending' (78, then the value) }; anything else: no answer */
function car(units) {
    const c = { units, reqs: [], fn: null };
    c.signals = {
        proxy: async (iface, inst) => ({ iface, inst }),
        on: async (p, name, fn) => { assert.strictEqual(name, 'sendTasuResponse'); c.fn = fn; },
        call: async (p, m, r) => {
            assert.strictEqual(m, 'sendTasuRequest');
            const did = (r.udsData[0] << 8) | r.udsData[1], key = r.targetAddress.toString(16) + '/' + did.toString(16);
            c.reqs.push(r.serviceID.toString(16) + ' ' + key);
            const a = c.units[key];
            const send = (uds, ecu) => setImmediate(() => c.fn({ udsResponse: Buffer.from([0, 0, 0, 0, 0, 0, ecu === undefined ? r.targetAddress : ecu, 0, 0].concat(uds)), errorCode: 'NO_ERROR' }));
            // another app's traffic: another unit's answer, and this unit's answer to another identifier, never count
            send([0x62, r.udsData[0], r.udsData[1], 0x30, 0x00], 0x60);
            send([0x62, 0x40, 0x2B, 0x30, 0x00]);
            if (a === 'refuse') send([0x7F, 0x22, 0x31]);
            else if (typeof a === 'number') send([0x62, r.udsData[0], r.udsData[1], a >> 8, a & 0xFF]);
            else if (a && a.pending) { send([0x7F, 0x22, 0x78]); setTimeout(() => send([0x62, r.udsData[0], r.udsData[1], a.pending >> 8, a.pending & 0xFF]), 80); }
            return { TasuErrorEnum: 'NO_ERROR' };
        },
    };
    return c;
}
const fast = { missMs: 60, pendingMs: 400, searchAgainMs: 300 };
const near = (v, x) => v !== null && Math.abs(v - x) < 1e-9;

(async () => {
    // the reply's parsing
    assert.ok(near(volt12.volts([0x62, 0xF4, 0x42, 0x31, 0x38], 0xF442), 12.6));
    assert.strictEqual(volt12.volts([0x62, 0xF4, 0x42, 0xFF, 0xFF], 0xF442), null, 'all FF (65.5 V): none');
    assert.strictEqual(volt12.volts([0x62, 0x58, 0x53, 0x31, 0x38], 0xF442), null, 'another identifier');
    assert.strictEqual(volt12.volts([0x7F, 0x22, 0x31], 0xF442), null, 'a refusal');

    // the engine unit refuses the battery sensor's 5853, answers F442 after a "pending"; kept after that
    let c = car({ '12/5853': 'refuse', '12/f442': { pending: 12450 } });
    let v = volt12(c.signals, log, fast);
    assert.strictEqual(v.status(), 'not asked');
    assert.ok(near(await v.read(), 12.45), 'F442 after pending');
    assert.strictEqual(v.status(), 'engine unit (F442)');
    c.units['12/f442'] = 11800;
    assert.ok(near(await v.read(), 11.8));
    assert.deepStrictEqual(c.reqs, ['22 12/5853', '22 12/f442', '22 12/f442'], 'read only, the found one kept: ' + c.reqs);

    // the engine unit silent (asleep, parked): the body controller's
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

    // nothing answers: null, and no new search until searchAgainMs
    c = car({});
    v = volt12(c.signals, log, fast);
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(v.status(), 'none');
    const n = c.reqs.length;
    assert.strictEqual(n, volt12.SOURCES.length, 'each source asked once');
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(c.reqs.length, n, 'not asked again so soon');
    await new Promise((r) => setTimeout(r, 320));
    c.units['40/f442'] = 12000;
    assert.ok(near(await v.read(), 12.0), 'asked again later');

    // reads one at a time: two at once still get one answer each
    c = car({ '12/5853': 12600 });
    v = volt12(c.signals, log, fast);
    const both = await Promise.all([v.read(), v.read()]);
    assert.ok(near(both[0], 12.6) && near(both[1], 12.6), String(both));

    // no diagnostic link on this unit (the Store took the interface out): null, said once, never throws
    const none = { proxy: async () => { throw new Error('no config for InternalTasu'); }, on: async () => undefined, call: async () => undefined };
    v = volt12(none, log, fast);
    assert.strictEqual(await v.read(), null);
    assert.strictEqual(await v.read(), null);
    assert.ok(/^no link: no config/.test(v.status()), v.status());
    assert.strictEqual(log.lines.filter((l) => /no diagnostic link/.test(l)).length, 1, 'said once');
    // the request itself failing (the transport refused it): a miss
    c = car({ '12/5853': 12600 });
    c.signals.call = async () => { throw new Error('transport refused'); };
    v = volt12(c.signals, log, fast);
    assert.strictEqual(await v.read(), null);
    console.log('volt12: OK');
})().catch((e) => { console.error(e); process.exit(1); });
