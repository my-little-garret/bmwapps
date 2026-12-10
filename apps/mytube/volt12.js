'use strict';
/**
 * volt12.js - the 12 V battery's voltage, for the parked battery guard (main.js).
 *
 * The car's signals give the battery's charge (%) but no voltage, so it is asked of the control units over the head
 * unit's own diagnostic transport (UDS over TASU, InternalTasu.sendTasuRequest / sendTasuResponse). Read only: the
 * one request this module can send is ReadDataByIdentifier (0x22) of one identifier from SOURCES, to that unit.
 *
 *   frame (sendTasuResponse.udsResponse): a 9-byte header, [2] = 0x7F a refusal by the transport, [6] = the unit that
 *   answered, the UDS reply from [9]: 62 <DID hi> <DID lo> <mV hi> <mV lo>, or 7F 22 <code> (78: pending, wait longer)
 *
 * The first source that answers with a plausible value (5-18 V) keeps being asked; three misses of it in a row and the
 * search starts over. None answers: searched again only after searchAgainMs (each miss waits up to missMs).
 * Every app gets every unit's frames, so only a reply to this identifier from this unit counts.
 *
 *   const v12 = require('./volt12')(ctx.signals, log);
 *   const v = await v12.read();     // volts, or null (no link, no source answered); never throws
 *   v12.status()                    // 'battery sensor (5853)', 'searching', 'none', 'no link: ...' (the QR log)
 */
const IFACE = 'com.harman.infotainment.systemfunctions.tasu.tasu.InternalTasu';
const INSTANCE = 'SystemFunctionsInternalTasuInst1';
const TESTER = 0xF2;
const SOURCES = [
    { ecu: 0x12, did: 0x5853, name: 'battery sensor' },     // the engine unit's battery sensor (IBS), mV
    { ecu: 0x12, did: 0xF442, name: 'engine unit' },        // OBD "control module voltage", mV
    { ecu: 0x18, did: 0xF442, name: 'gearbox unit' },       // where the engine unit refuses F442 (a G20 320i's)
    { ecu: 0x40, did: 0xF442, name: 'body controller' },    // BDC: awake whenever the head unit is
];
const MISS_MS = 1500, PENDING_MS = 4000, CALL_MS = 3000;
const MISSES = 3, SEARCH_AGAIN_MS = 5 * 60000;
const MIN_V = 5, MAX_V = 18;

function bytes(b) {
    if (!b) return [];
    if (Buffer.isBuffer(b) || b instanceof Uint8Array) return Array.prototype.slice.call(b);
    if (Array.isArray(b)) return b.slice();
    if (b.data) return bytes(b.data);
    return [];
}

/** The volts in a 22 reply for did, else null (a refusal, another identifier, an out-of-range value). Exported for the tests. */
function volts(uds, did) {
    if (!uds || uds.length < 5 || uds[0] !== 0x62 || uds[1] !== (did >> 8) || uds[2] !== (did & 0xFF)) return null;
    const v = ((uds[3] << 8) | uds[4]) / 1000;
    return v >= MIN_V && v <= MAX_V ? v : null;
}

module.exports = function volt12(signals, log, opts) {
    const o = Object.assign({ missMs: MISS_MS, pendingMs: PENDING_MS, searchAgainMs: SEARCH_AGAIN_MS }, opts || {});
    let p = null, linkErr = null, starting = null, waiter = null;
    let pick = -1, misses = 0, lastSearch = 0, searching = false, said = '';
    const say = (s) => { if (s !== said) { said = s; log.info('battery voltage: ' + s); } };

    function onFrame(v) {
        if (!waiter) return;
        const err = v && v.errorCode;
        if (err !== undefined && err !== 'NO_ERROR' && err !== 0) return;
        const b = bytes(v && (v.udsResponse !== undefined ? v.udsResponse : v));
        if (b.length < 10 || b[2] === 0x7F || b[6] !== waiter.ecu) return;
        const uds = b.slice(9);
        if (uds[0] === 0x7F && uds[1] === 0x22) {
            if (uds[2] === 0x78) { waiter.longer(); return; }
            waiter.done(null);
            return;
        }
        if (uds[0] === 0x62 && uds[1] === (waiter.did >> 8) && uds[2] === (waiter.did & 0xFF)) waiter.done(volts(uds, waiter.did));
    }

    function link() {
        if (p) return Promise.resolve(p);
        if (linkErr) return Promise.resolve(null);
        if (!starting) {
            starting = Promise.resolve()
                .then(() => signals.proxy(IFACE, INSTANCE))
                .then((px) => Promise.resolve(signals.on(px, 'sendTasuResponse', onFrame, log)).then(() => { p = px; return p; }))
                .catch((e) => { linkErr = String((e && e.message) || e); say('no diagnostic link (' + linkErr + ')'); return null; });
        }
        return starting;
    }

    /** one source asked once: volts or null */
    function ask(s) {
        return new Promise((resolve) => {
            let t = null, fin = false;
            const w = { ecu: s.ecu, did: s.did };
            const done = (v) => { if (fin) return; fin = true; clearTimeout(t); if (waiter === w) waiter = null; resolve(v); };
            w.done = done;
            w.longer = () => { clearTimeout(t); t = setTimeout(() => done(null), o.pendingMs); };
            waiter = w;
            Promise.resolve()
                .then(() => signals.call(p, 'sendTasuRequest', {
                    sourceAddress: TESTER, targetAddress: s.ecu, serviceID: 0x22, subroutineID: 0,
                    udsDataLength: 2, udsData: Buffer.from([s.did >> 8, s.did & 0xFF]), deadlockTime: 0,
                }, CALL_MS))
                .then(() => { if (!fin && !t) t = setTimeout(() => done(null), o.missMs); }, () => done(null));
        });
    }

    async function readNow() {
        if (!(await link())) return null;
        if (pick >= 0) {
            const v = await ask(SOURCES[pick]);
            if (v !== null) { misses = 0; return v; }
            if (++misses < MISSES) return null;
            say('the ' + SOURCES[pick].name + ' stopped answering: searching again');
            pick = -1; misses = 0; lastSearch = 0;
        }
        if (lastSearch && Date.now() - lastSearch < o.searchAgainMs) return null;
        lastSearch = Date.now(); searching = true;
        try {
            for (let i = 0; i < SOURCES.length; i++) {
                const v = await ask(SOURCES[i]);
                if (v !== null) {
                    pick = i; misses = 0;
                    say('from the ' + SOURCES[i].name + ' (' + SOURCES[i].ecu.toString(16) + '/' + SOURCES[i].did.toString(16) + '), ' + v.toFixed(2) + ' V');
                    return v;
                }
            }
            say('no control unit answered (asked again in ' + Math.round(o.searchAgainMs / 60000) + ' min)');
            return null;
        } finally { searching = false; }
    }

    let chain = Promise.resolve(null);
    return {
        /** the voltage now (volts) or null; one read at a time, never throws */
        read() {
            chain = chain.then(readNow, readNow).catch((e) => { log.warn('battery voltage: ' + e); return null; });
            return chain;
        },
        status() {
            if (linkErr) return 'no link: ' + linkErr;
            if (pick >= 0) return SOURCES[pick].name + ' (' + SOURCES[pick].did.toString(16).toUpperCase() + ')';
            return searching ? 'searching' : lastSearch ? 'none' : 'not asked';
        },
    };
};
module.exports.volts = volts;
module.exports.SOURCES = SOURCES;
