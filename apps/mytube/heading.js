'use strict';
/**
 * heading.js - the car's heading for the split screen's heading-up map (MyTube 0.1.17).
 *
 * The phone's cluster map comes north-up while it guides (Kakao Navi). The map receiver turns it (driveview-d 0.1.12,
 * map_receiver.cpp) by the heading this file finds, from the car's own position: BMW navigation's map-matched
 * de.bmw.infotainment.navigation.positioning.Positioning currentLocation (about once a second; read the way AK Cluster
 * Info's speed camera list reads it, akakingj/myapp-cluster cams_live.js and position_probe.js). Declared only where
 * this car's catalog has it (app.json "signalsFit", kit/tools/build.py: kit/signals-fit.json says the instance).
 *
 *   - the track: the bearing between fixes at least TRACK_M apart while the car moves (map-matched: along the road)
 *   - the position's own heading field, where it has one (heading / course / direction...), once its unit is known: its
 *     values against the track's agree within AGREE_DEG on CALIBRATE of them, for one of a few units (degrees from
 *     north clockwise, radians, hundredths, a 16-bit turn, from east counter-clockwise...). It turns at once in a bend,
 *     where the track lags a fix or two
 *   - standing: the last heading held (a standing car's fixes wander)
 *
 * THE COORDINATES ARE NEVER WRITTEN: the last fix lives here, in memory, for the next bearing; nothing of it goes to a
 * file, a log or a QR code. Read only: the position's field, no method, nothing written to the car.
 *
 *   const h = startHeading(ctx, log, { wanted: () => bool, kmh: () => n | null })
 *   h.heading() -> degrees 0-360 (clockwise from north) | null      h.status() -> { state, fixes, src, unit }
 */
const fs = require('fs');
const path = require('path');

const POS_IFACE = 'de.bmw.infotainment.navigation.positioning.Positioning';
const POS_FIELD = 'currentLocation';
const RELEASE_MS = 30000, TRACK_M = 8, MOVING_KMH = 3, STALE_MS = 4000, CALIBRATE = 6, AGREE_DEG = 12;
const LAT_RE = /^lat(itude)?$/i, LON_RE = /^(lon|lng|long|longitude)$/i, OWN_RE = /^(heading|course|direction|bearing|azimuth)$/i;
// a coordinate's units, tried in turn: the first that puts both on the earth (Korea first: the owner's)
const UNITS = [['deg', 1], ['1e-6', 1e-6], ['1e-7', 1e-7], ['1e-5', 1e-5], ['2^32/turn', 360 / 4294967296],
    ['2^31/180', 180 / 2147483648], ['rad', 180 / Math.PI]];
// the own heading's candidate units: f(raw) -> degrees clockwise from north
const OWN_UNITS = [
    ['deg', (v) => v], ['rad', (v) => (v * 180) / Math.PI], ['0.01deg', (v) => v / 100], ['0.1deg', (v) => v / 10],
    ['2^16/turn', (v) => (v * 360) / 65536], ['2^8/turn', (v) => (v * 360) / 256],
    ['deg-east-ccw', (v) => 90 - v], ['rad-east-ccw', (v) => 90 - (v * 180) / Math.PI],
];
const norm = (d) => ((d % 360) + 360) % 360;
const diff = (a, b) => { const d = Math.abs(norm(a) - norm(b)) % 360; return d > 180 ? 360 - d : d; };
const inKorea = (lat, lon) => lat >= 32.5 && lat <= 39 && lon >= 124 && lon <= 132;

/** The first lat/lon pair in a value (depth 8; paths with current|vehicle|matched first): { lat, lon, valid, holder }. */
function pair(v) {
    const out = [];
    const walk = (x, p, d) => {
        if (!x || typeof x !== 'object' || d > 8 || out.length > 8) return;
        if (Array.isArray(x)) { x.slice(0, 4).forEach((e, i) => walk(e, p + '[' + i + ']', d + 1)); return; }
        const keys = Object.keys(x);
        const la = keys.find((k) => LAT_RE.test(k) && typeof x[k] === 'number'), lo = keys.find((k) => LON_RE.test(k) && typeof x[k] === 'number');
        if (la && lo) {
            const vk = keys.find((k) => /^coordinatesValid$|^valid$/i.test(k));
            out.push({ path: p, lat: x[la], lon: x[lo], valid: vk === undefined ? undefined : x[vk], holder: x });
        }
        keys.forEach((k) => walk(x[k], p ? p + '.' + k : k, d + 1));
    };
    walk(v, '', 0);
    return out.filter((q) => /current|vehicle|matched/i.test(q.path)).concat(out.filter((q) => !/current|vehicle|matched/i.test(q.path)))[0] || null;
}
/** The first number under a heading-like key (depth 8), or undefined. */
function ownRaw(v) {
    let found;
    const walk = (x, d) => {
        if (found !== undefined || !x || typeof x !== 'object' || d > 8) return;
        for (const k of Object.keys(x)) {
            if (!OWN_RE.test(k)) continue;
            if (typeof x[k] === 'number' && isFinite(x[k])) { found = x[k]; return; }
            if (x[k] && typeof x[k] === 'object' && typeof x[k].value === 'number' && isFinite(x[k].value)) { found = x[k].value; return; }
        }
        Object.keys(x).forEach((k) => walk(x[k], d + 1));
    };
    walk(v, 0);
    return found;
}
/** A value read: { fix: {lat, lon} | null, unit, own } (own: the raw heading-like number, if any). */
function read(v, unit) {
    if (typeof v === 'string') { try { v = JSON.parse(v); } catch (e) { return { fix: null }; } }
    const q = pair(v), own = ownRaw(v);
    if (!q || q.valid === false || q.valid === 0 || (q.lat === 0 && q.lon === 0)) return { fix: null, own };
    const at = (u) => ({ name: u[0], lat: q.lat * u[1], lon: q.lon * u[1] });
    let got = unit ? UNITS.filter((u) => u[0] === unit).map(at)[0] : null;
    if (!got) got = UNITS.map(at).find((g) => inKorea(g.lat, g.lon)) || UNITS.map(at).find((g) => Math.abs(g.lat) <= 90 && Math.abs(g.lon) <= 180 && (Math.abs(g.lat) > 0.5 || Math.abs(g.lon) > 0.5));
    if (!got || Math.abs(got.lat) > 90 || Math.abs(got.lon) > 180) return { fix: null, own };
    return { fix: { lat: got.lat, lon: got.lon }, unit: got.name, own };
}
/** Metres and the bearing (degrees clockwise from north) from a to b. */
function metres(a, b) {
    const r = Math.PI / 180, x = (b.lon - a.lon) * Math.cos(((a.lat + b.lat) / 2) * r) * 111320, y = (b.lat - a.lat) * 110540;
    return { d: Math.hypot(x, y), bearing: norm(Math.atan2(x, y) / r) };
}

/**
 * The estimator alone (no car): feed(value, t, kmh) for each position; heading() -> degrees | null (held while standing).
 */
function createEstimator() {
    let unit = null, anchor = null, track = null, own = null, ownAt = 0, ownUnit = null, fixes = 0;
    let cur = null, curSrc = null;   // the heading given out: the latest of the track's and the calibrated own one's
    const votes = OWN_UNITS.map(() => 0);
    let samples = 0;
    function feed(v, t, kmh) {
        const r = read(v, unit);
        const moving = typeof kmh !== 'number' || kmh >= MOVING_KMH;
        if (typeof r.own === 'number' && moving) {
            own = r.own; ownAt = t;
            if (ownUnit) { cur = norm(ownUnit[1](own)); curSrc = 'own ' + ownUnit[0]; }
        }
        if (!r.fix) return;
        unit = r.unit; fixes++;
        const fix = { lat: r.fix.lat, lon: r.fix.lon };
        if (!anchor || !moving) { anchor = fix; return; }   // standing: the next bearing starts from here, the heading held
        const m = metres(anchor, fix);
        if (m.d < TRACK_M) return;
        anchor = fix;
        if (m.d > 200) return;                               // a jump (a tunnel's end, a new fix): no bearing across it
        track = m.bearing;
        if (!ownUnit || t - ownAt > STALE_MS) { cur = track; curSrc = 'track'; }
        // the own heading's unit: the one candidate that agrees with the bearings, the others not
        if (!ownUnit && typeof r.own === 'number') {
            samples++;
            OWN_UNITS.forEach((u, i) => { if (diff(u[1](r.own), track) <= AGREE_DEG) votes[i]++; });
            const order = votes.map((n, i) => [n, i]).sort((a, b) => b[0] - a[0]);
            if (samples >= CALIBRATE && order[0][0] >= Math.ceil(samples * 0.8) && order[1][0] <= samples / 2) ownUnit = OWN_UNITS[order[0][1]];
            if (samples >= CALIBRATE * 4 && !ownUnit) { samples = 0; votes.fill(0); }   // try again later, from scratch
        }
    }
    return {
        feed,
        heading: () => cur,
        src: () => curSrc,
        fixes: () => fixes, unit: () => unit, ownUnit: () => (ownUnit ? ownUnit[0] : null),
    };
}

/** The instance and field the build found in this car's catalog (kit/signals-fit.json), or null. */
function fitted(kitDir) {
    try {
        const r = JSON.parse(fs.readFileSync(path.join(kitDir, 'signals-fit.json'), 'utf8'));
        const e = r && r[POS_IFACE];
        return e && typeof e.instance === 'string' && e.fields && e.fields[POS_FIELD] ? e : null;
    } catch (e) { return null; }
}

function startHeading(ctx, log, opts) {
    opts = opts || {};
    const now = opts.now || Date.now;
    const kmhOf = () => { try { const v = opts.kmh && opts.kmh(); return typeof v === 'number' ? v : null; } catch (e) { return null; } };
    const fit = fitted(opts.kitDir || path.join(__dirname, 'kit'));
    let state = fit ? 'off' : 'not in this car\'s catalog', sub = null, subscribing = false, lastWanted = 0, said = '';
    let est = createEstimator();
    function subscribe() {
        if (sub || subscribing || !fit) return;
        subscribing = true; state = 'subscribing';
        const handlers = {};
        handlers[POS_FIELD] = (v) => { try { est.feed(v, now(), kmhOf()); } catch (e) { /* a value of another shape */ } };
        Promise.resolve().then(() => ctx.signals.watch(POS_IFACE, fit.instance, handlers, log)).then((s) => {
            subscribing = false;
            if (!s || s.error || !s.proxy) { state = 'refused: ' + ((s && s.error) || 'no proxy'); if (log) log.warn('heading-up map: the car\'s position ' + state); return; }
            sub = s; state = 'subscribed';
            if (log) log.info('heading-up map: the car\'s position subscribed (' + fit.instance + ')');
        }).catch((e) => { subscribing = false; state = 'refused: ' + e; if (log) log.warn('heading-up map: ' + e); });
    }
    function release() {
        if (!sub) return;
        const s = sub; sub = null; state = 'off';
        est = createEstimator();
        Promise.resolve().then(() => s.shutdown()).catch(() => {});
        if (log) log.info('heading-up map: the car\'s position let go');
    }
    const timer = setInterval(() => {
        const t = now();
        if (opts.wanted && opts.wanted()) { lastWanted = t; subscribe(); } else if (sub && t - lastWanted > RELEASE_MS) release();
        // logged when what it heads by changes (never a position)
        const s = state + ' ' + (est.src() || 'no heading') + ' ' + (est.unit() || '-');
        if (s !== said) { said = s; if (log && sub) log.info('heading-up map: ' + s); }
    }, 1000);
    if (timer.unref) timer.unref();
    return {
        heading: () => (sub ? est.heading() : null),
        status: () => ({ state, fixes: est.fixes(), src: est.src(), unit: est.unit() }),
        stop() { clearInterval(timer); release(); },
    };
}

module.exports = { startHeading, createEstimator, read, metres, fitted, POS_IFACE, POS_FIELD, OWN_UNITS, RELEASE_MS };
