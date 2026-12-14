'use strict';
/**
 * volt12.js - the 12 V battery's voltage, for the parked battery guard (main.js).
 *
 * The car's signals give the battery's charge (%) but no voltage, so it is asked of the control units over the head
 * unit's own diagnostic transport (UDS over TASU, InternalTasu.sendTasuRequest / sendTasuResponse). Read only: the
 * requests this module can send are ReadDataByIdentifier (0x22) of one identifier, or OBD service 01 of one PID, from
 * SOURCES, to that unit.
 *
 *   request (sendTasuRequest): its answer is the transport's verdict (TasuErrorEnum): NO_ERROR / REQUEST_PENDING taken;
 *     BUSY / TEMPORARILY_NOT_ACCEPTED sent again (BUSY_TRIES, BUSY_MS x 1, 2, 3); anything else: that unit refused
 *   frame (sendTasuResponse.udsResponse): a 9-byte header, [2] = 0x7F a refusal by the transport (code in [4]), [6] =
 *     the unit that answered, the UDS reply from [9]: 62 <DID hi> <DID lo> <mV hi> <mV lo> (41 42 <mV hi> <mV lo> for
 *     OBD 01 42), or 7F <sid> <code> (78: pending, wait longer)
 *
 * MyTube 0.1.22 (QR log 2026-12-14: "no control unit answered" one second after the first read, so no unit was even
 * waited for): the link is set up when the module is made (it was at the first read, while parked and playing), a read
 * waits until the transport says it is available (LINK_WAIT_MS at most when it says nothing), the verdict is heeded,
 * frames that come as array-likes are read too, OBD 01 42 and a second engine unit are asked (as eDrive does: an
 * engine unit like a G20 320i's refuses F442), and a search that finds nothing says why for each source, with the
 * first frames seen (hex), once per different outcome (the QR log).
 *
 * The first source that answers with a plausible value (5-18 V) keeps being asked; three misses of it in a row and the
 * search starts over. None answers: searched again only after searchAgainMs (each miss waits up to missMs).
 * Every app gets every unit's frames, so only a reply to this identifier from this unit counts.
 *
 *   const v12 = require('./volt12')(ctx.signals, log);
 *   const v = await v12.read();     // volts, or null (no link, no source answered); never throws
 *   v12.status()                    // 'engine unit (F442)', 'searching', 'none', 'no link: ...' (the QR log)
 */
const IFACE = 'com.harman.infotainment.systemfunctions.tasu.tasu.InternalTasu';
const INSTANCE = 'SystemFunctionsInternalTasuInst1';
const TESTER = 0xF2;
// eDrive's order (its config.battery.v12, which cars have confirmed), without the hybrid battery unit and the EME
const SOURCES = [
    { ecu: 0x12, did: 0xF442, name: 'engine unit' },         // OBD "control module voltage", mV
    { ecu: 0x12, obd: 0x42, name: 'engine unit' },           // the same PID as OBD 01 42 (engine units refusing F442)
    { ecu: 0x13, did: 0xF442, name: 'second engine unit' },
    { ecu: 0x18, did: 0xF442, name: 'gearbox unit' },         // (a G20 320i's)
    { ecu: 0x12, did: 0x5853, name: 'battery sensor' },       // the engine unit's battery sensor (IBS), mV
    { ecu: 0x40, did: 0xF442, name: 'body controller' },      // BDC: awake whenever the head unit is
];
const MISS_MS = 1500, PENDING_MS = 1500, CALL_MS = 2000, BUSY_MS = 150, BUSY_TRIES = 4;   // eDrive's for its voltage
const MISSES = 3, SEARCH_AGAIN_MS = 5 * 60000, LINK_WAIT_MS = 20000;
const MIN_V = 5, MAX_V = 18;
const FRAMES_SAID = 3;   // the first frames of a run said in the log (hex), whoever they were for

const hex = (b, n) => b.slice(0, n || b.length).map((x) => (x < 16 ? '0' : '') + x.toString(16).toUpperCase()).join(' ') + (n && b.length > n ? ' ..' : '');
const label = (s) => s.name + ' ' + (s.obd !== undefined ? 'OBD ' + s.obd.toString(16).toUpperCase() : s.did.toString(16).toUpperCase());

function bytes(b) {
    if (!b) return [];
    if (Buffer.isBuffer(b) || b instanceof Uint8Array) return Array.prototype.slice.call(b);
    if (Array.isArray(b)) return b.slice();
    if (b.data) return bytes(b.data);
    if (typeof b === 'object' && typeof b.length === 'number') return Array.prototype.slice.call(b);   // (0.1.22: an array-like)
    return [];
}

/** The volts in a reply for source s (22 <did> or 01 <pid>), else null (a refusal, another identifier, out of range). Exported for the tests. */
function volts(uds, s) {
    if (typeof s === 'number') s = { did: s };
    const obd = s.obd !== undefined;
    const at = obd ? 2 : 3;
    if (!uds || uds.length < at + 2) return null;
    if (obd ? uds[0] !== 0x41 || uds[1] !== s.obd : uds[0] !== 0x62 || uds[1] !== (s.did >> 8) || uds[2] !== (s.did & 0xFF)) return null;
    const v = ((uds[at] << 8) | uds[at + 1]) / 1000;
    return v >= MIN_V && v <= MAX_V ? v : null;
}

/** The transport's verdict on a request: its TasuErrorEnum (or the first text in the answer), 'NO_ERROR' when none */
function verdict(r) {
    const v = r && typeof r === 'object' ? (r.TasuErrorEnum || Object.keys(r).map((k) => r[k]).find((x) => typeof x === 'string')) : r;
    return v === undefined || v === null ? 'NO_ERROR' : String(v);
}

module.exports = function volt12(signals, log, opts) {
    const o = Object.assign({ missMs: MISS_MS, pendingMs: PENDING_MS, searchAgainMs: SEARCH_AGAIN_MS, linkWaitMs: LINK_WAIT_MS, busyMs: BUSY_MS }, opts || {});
    let p = null, linkErr = null, starting = null, waiter = null, available, linkedAt = 0;
    let pick = -1, misses = 0, lastSearch = 0, searching = false, said = '', framesSaid = 0, frames = 0;
    const say = (s) => { if (s !== said) { said = s; log.info('battery voltage: ' + s); } };

    function onFrame(v) {
        frames++;
        const err = v && v.errorCode;
        const b = bytes(v && (v.udsResponse !== undefined ? v.udsResponse : v));
        if (framesSaid < FRAMES_SAID) {
            framesSaid++;
            log.info('battery voltage: frame ' + (b.length ? hex(b, 24) : 'unread (' + (v === null ? 'null' : typeof v) + (v && typeof v === 'object' ? ': ' + Object.keys(v).join(',') : '') + ')') +
                (err !== undefined && err !== 'NO_ERROR' && err !== 0 ? ', error ' + err : '') + (waiter ? ' (waiting for ' + label(waiter.s) + ')' : ''));
        }
        if (!waiter) return;
        if (err !== undefined && err !== 'NO_ERROR' && err !== 0) { waiter.note('frame error ' + err); return; }
        if (b.length >= 5 && b[2] === 0x7F && b.length < 10) { waiter.note('transport refusal ' + hex([b[4]])); return; }
        if (b.length < 10 || b[2] === 0x7F || b[6] !== waiter.s.ecu) return;
        const uds = b.slice(9), s = waiter.s, sid = s.obd !== undefined ? 0x01 : 0x22;
        if (uds[0] === 0x7F && uds[1] === sid) {
            if (uds[2] === 0x78) { waiter.longer(); return; }
            waiter.done(null, 'NRC ' + hex([uds[2]]));
            return;
        }
        const ours = s.obd !== undefined ? uds[0] === 0x41 && uds[1] === s.obd : uds[0] === 0x62 && uds[1] === (s.did >> 8) && uds[2] === (s.did & 0xFF);
        if (!ours) return;
        const val = volts(uds, s);
        waiter.done(val, val === null ? 'out of range (' + hex(uds) + ')' : '');
    }

    function link() {
        if (p) return Promise.resolve(p);
        if (linkErr) return Promise.resolve(null);
        if (!starting) {
            starting = Promise.resolve()
                .then(() => signals.proxy(IFACE, INSTANCE))
                .then((px) => Promise.resolve(signals.on(px, 'sendTasuResponse', onFrame, log)).then(() => px))
                .then((px) => {
                    p = px; linkedAt = Date.now();
                    // (a unit that never says: undefined, tried after linkWaitMs)
                    if (signals.onAvailable) {
                        return Promise.resolve(signals.onAvailable(px, (a) => {
                            if (a !== available) log.info('battery voltage: the diagnostic link is ' + (a ? 'available' : 'not available'));
                            available = a;
                        })).catch(() => undefined).then(() => p);
                    }
                    return p;
                })
                .catch((e) => { linkErr = String((e && e.message) || e); say('no diagnostic link (' + linkErr + ')'); return null; });
        }
        return starting;
    }

    /** one source asked once: { v: volts or null, why: what happened when null } */
    function ask(s) {
        return new Promise((resolve) => {
            let t = null, fin = false;
            const notes = [];
            const w = { s };
            const done = (v, why) => { if (fin) return; fin = true; clearTimeout(t); if (waiter === w) waiter = null; resolve({ v, why: v === null ? (why || 'no reply') + (notes.length ? ' [' + notes.join(', ') + ']' : '') : '' }); };
            w.done = done;
            w.note = (x) => { if (notes.indexOf(x) < 0 && notes.length < 3) notes.push(x); };
            w.longer = () => { clearTimeout(t); t = setTimeout(() => done(null, 'pending, then no reply'), o.pendingMs); };
            waiter = w;
            const sid = s.obd !== undefined ? 0x01 : 0x22, data = s.obd !== undefined ? [s.obd] : [s.did >> 8, s.did & 0xFF];
            const send = (k) => Promise.resolve()
                .then(() => signals.call(p, 'sendTasuRequest', {
                    sourceAddress: TESTER, targetAddress: s.ecu, serviceID: sid, subroutineID: 0,
                    udsDataLength: data.length, udsData: Buffer.from(data), deadlockTime: 0,
                }, CALL_MS))
                .then((r) => {
                    if (fin) return undefined;
                    const vd = verdict(r);
                    if (/TEMPORARILY_NOT_ACCEPTED|BUSY/i.test(vd) && k + 1 < BUSY_TRIES) return new Promise((res) => setTimeout(res, o.busyMs * (k + 1))).then(() => (fin ? undefined : send(k + 1)));
                    if (vd !== 'NO_ERROR' && vd !== 'REQUEST_PENDING' && vd !== '0' && vd !== '1') { done(null, 'transport: ' + vd); return undefined; }
                    if (!t) t = setTimeout(() => done(null), o.missMs);   // (from when the transport took it)
                    return undefined;
                }, (e) => done(null, 'request failed: ' + String((e && e.message) || e).slice(0, 80)));
            send(0);
        });
    }

    async function readNow() {
        if (!(await link())) return null;
        if (available === false || (available === undefined && Date.now() - linkedAt < o.linkWaitMs)) {
            say('waiting for the diagnostic link');
            return null;
        }
        if (pick >= 0) {
            const r = await ask(SOURCES[pick]);
            if (r.v !== null) { misses = 0; return r.v; }
            if (++misses < MISSES) return null;
            say('the ' + label(SOURCES[pick]) + ' stopped answering (' + r.why + '): searching again');
            pick = -1; misses = 0; lastSearch = 0;
        }
        if (lastSearch && Date.now() - lastSearch < o.searchAgainMs) return null;
        lastSearch = Date.now(); searching = true;
        const f0 = frames, whys = [];
        try {
            for (let i = 0; i < SOURCES.length; i++) {
                const r = await ask(SOURCES[i]);
                if (r.v !== null) {
                    pick = i; misses = 0;
                    say('from the ' + label(SOURCES[i]) + ' (unit ' + SOURCES[i].ecu.toString(16) + '), ' + r.v.toFixed(2) + ' V');
                    return r.v;
                }
                whys.push(label(SOURCES[i]) + ': ' + r.why);
            }
            say('no control unit answered (asked again in ' + Math.round(o.searchAgainMs / 60000) + ' min; ' + (frames - f0) + ' frames meanwhile' +
                (available === undefined ? ', the link never said it was available' : '') + '): ' + whys.join('; '));
            return null;
        } finally { searching = false; }
    }

    link();   // 0.1.22: at once, so it is up (and said available) before the first read
    let chain = Promise.resolve(null);
    return {
        /** the voltage now (volts) or null; one read at a time, never throws */
        read() {
            chain = chain.then(readNow, readNow).catch((e) => { log.warn('battery voltage: ' + e); return null; });
            return chain;
        },
        status() {
            if (linkErr) return 'no link: ' + linkErr;
            if (pick >= 0) return SOURCES[pick].name + ' (' + label(SOURCES[pick]).slice(SOURCES[pick].name.length + 1) + ')';
            return searching ? 'searching' : lastSearch ? 'none' : 'not asked';
        },
    };
};
module.exports.volts = volts;
module.exports.verdict = verdict;
module.exports.SOURCES = SOURCES;
