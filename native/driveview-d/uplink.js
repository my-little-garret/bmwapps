// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
/*
 * 0.1.13: the internet MyTube plays over, through the MGU Store's uplink (mgu-uplink, its README "status.json",
 * "Requests"). While wireless CarPlay holds the car's Wi-Fi, the uplink makes no scans of its own (wifi.paused)
 * until Wi-Fi is joined, so a phone's hotspot dropped is joined again only when someone picks it in the Store.
 * MyTube does that pick itself: it keeps the network it last went online through (the uplink's status, read
 * every few seconds) and, offline with that network saved in the uplink, asks the uplink to join it
 * ({"op": "wifi-connect", "ssid": ...}, no password: a saved network) - when the driver presses Connect, and,
 * with the app's setting on, by itself while MyTube is on screen: at once, then after 20 s, 1, 2 and 5 min and
 * every 10 min (a join scans every channel, which a CarPlay session on the same radio can feel; the uplink's
 * own pause is for that). Wi-Fi switched off in the Store is left off. Nothing else of the uplink is changed.
 *
 * The network's name goes to the app (to say what is joined) and into the state file (root, 0600); never into
 * a log line (the logs can be sent to the developer).
 *
 *   const u = new Uplink({ statusFile, ctlSock, lastFile, log, onChange })
 *   u.tick()            read the status (the daemon's timer)
 *   u.want(auto, active) the app's setting and whether MyTube is on screen
 *   u.connect()         a join now (the driver's Connect): Promise of {ok, error?}
 *   u.summary()         what the app shows: {ev: 'uplink', ...}
 */
const fs = require('fs');
const net = require('net');
const path = require('path');

const STATUS = '/run/mgu-uplink/status.json';
const CTL = '/run/mgu-uplink/ctl.sock';
const BACKOFF_MS = [0, 20000, 60000, 120000, 300000, 600000];   // then every 10 min
const JOIN_HOLD_MS = 12000;   // after a join is asked: joining, until the uplink's own status says so
const PHONE_KINDS = ['iphone', 'rndis', 'ncm', 'usbecm'];

function kindOf(device) {
    const k = device && typeof device.kind === 'string' ? device.kind : '';
    if (k === 'wifi') return 'wifi';
    if (PHONE_KINDS.indexOf(k) >= 0) return 'phone';
    if (k === 'usb') return 'usb';
    return k ? 'other' : null;
}
const NAME = (v) => (typeof v === 'string' && v.length >= 1 && v.length <= 32 ? v : null);

// status.json, checked field by field (another program's file): null when it is not there or not one
function readStatus(file) {
    let raw;
    try {
        const st = fs.statSync(file);
        if (!st.isFile() || st.size > 65536) return null;
        raw = fs.readFileSync(file, 'utf8');
    } catch (e) { return null; }
    let j;
    try { j = JSON.parse(raw); } catch (e) { return null; }
    if (!j || typeof j !== 'object' || typeof j.state !== 'string') return null;
    const o = { state: j.state, kind: kindOf(j.device), name: j.device && NAME(j.device.name), wifi: null };
    const w = j.wifi;
    if (w && typeof w === 'object') {
        o.wifi = {
            enabled: w.enabled === true, link: typeof w.link === 'string' ? w.link : '', ssid: NAME(w.ssid),
            saved: Array.isArray(w.saved) ? w.saved.map(NAME).filter(Boolean).slice(0, 64) : [],
            paused: typeof w.paused === 'string' ? w.paused.slice(0, 20) : '',
            error: typeof w.error === 'string' ? w.error.slice(0, 160) : null,
            seen: Array.isArray(w.networks) ? w.networks.map((n) => n && NAME(n.ssid)).filter(Boolean).slice(0, 20) : [],
        };
    }
    return o;
}

function Uplink(opts) {
    this.opts = Object.assign({ statusFile: STATUS, ctlSock: CTL, lastFile: null, log: () => {}, onChange: () => {}, now: Date.now, backoff: BACKOFF_MS }, opts || {});
    this.st = null;          // the status read last
    this.last = this.load(); // {kind, ssid}: what the unit last went online through
    this.auto = false;       // the app's setting
    this.active = false;     // MyTube on screen
    this.tries = 0;          // joins asked by itself since it went offline (or MyTube came on screen)
    this.nextTry = 0;
    this.asked = 0;          // when a join was last asked (either way)
    this.err = null;         // the last request's refusal
    this.said = '';
}
Uplink.prototype.load = function () {
    if (!this.opts.lastFile) return null;
    try {
        const j = JSON.parse(fs.readFileSync(this.opts.lastFile, 'utf8'));
        if (j && (j.kind === 'wifi' ? NAME(j.ssid) : typeof j.kind === 'string')) return { kind: j.kind, ssid: j.kind === 'wifi' ? j.ssid : null };
    } catch (e) { /* none yet */ }
    return null;
};
Uplink.prototype.save = function () {
    const f = this.opts.lastFile;
    if (!f || !this.last) return;
    try {
        if (!fs.existsSync(path.dirname(f))) return;
        fs.writeFileSync(f + '.tmp', JSON.stringify(this.last) + '\n', { mode: 0o600 });
        fs.chmodSync(f + '.tmp', 0o600);
        fs.renameSync(f + '.tmp', f);
    } catch (e) { this.opts.log('internet: the last connection not kept: ' + e.message); }
};
// the network to join: the last one gone online through, if saved; else the only saved one
Uplink.prototype.target = function () {
    const w = this.st && this.st.wifi;
    if (!w) return null;
    if (this.last && this.last.kind === 'wifi' && w.saved.indexOf(this.last.ssid) >= 0) return this.last.ssid;
    if ((!this.last || this.last.kind === 'wifi') && w.saved.length === 1) return w.saved[0];
    return null;
};
Uplink.prototype.online = function () { return !!this.st && this.st.state === 'online'; };
Uplink.prototype.joining = function () {
    const w = this.st && this.st.wifi;
    return !this.online() && (!!(w && (w.link === 'connecting' || w.link === 'connected')) || this.opts.now() - this.asked < JOIN_HOLD_MS);
};
Uplink.prototype.summary = function () {
    const st = this.st, w = st && st.wifi, t = this.target();
    return {
        ev: 'uplink', uplink: !!st, online: this.online(), via: st && st.state === 'online' ? st.kind : null,
        name: st && st.state === 'online' ? (st.kind === 'wifi' ? (w && w.ssid) || st.name : null) : null,
        wifi: w ? (w.enabled ? w.link || 'idle' : 'off') : null, paused: w ? w.paused || null : null,
        last: this.last ? this.last.kind : null, target: t, can: !!t && !!w && w.enabled,
        joining: this.joining(), auto: this.auto, error: this.err || (w && !this.online() ? w.error : null),
    };
};
Uplink.prototype.changed = function () {
    const s = JSON.stringify(this.summary());
    if (s === this.said) return;
    this.said = s;
    this.opts.onChange(this.summary());
};
Uplink.prototype.tick = function () {
    const was = this.online();
    this.st = readStatus(this.opts.statusFile);
    const now = this.opts.now();
    if (this.online()) {
        const k = this.st.kind, ssid = k === 'wifi' ? (this.st.wifi && this.st.wifi.ssid) || this.st.name : null;
        if (k && (!this.last || this.last.kind !== k || this.last.ssid !== ssid) && (k !== 'wifi' || NAME(ssid))) {
            this.last = { kind: k, ssid: ssid };
            this.save();
            this.opts.log('internet: online through ' + (k === 'wifi' ? 'Wi-Fi' : k) + ' (kept as the last connection)');
        }
        if (!was) { this.tries = 0; this.nextTry = 0; this.asked = 0; this.err = null; this.opts.log('internet: online'); }
    } else if (was) {
        this.opts.log('internet: offline (' + (this.st ? this.st.state : 'no uplink') + ')');
        this.tries = 0;
        this.nextTry = now;
    }
    if (this.auto && this.active && !this.online() && now >= this.nextTry && !this.joining()) this.join('by itself');
    this.changed();
};
Uplink.prototype.want = function (auto, active) {
    const on = !!auto && !!active, was = this.auto && this.active;
    this.auto = !!auto;
    this.active = !!active;
    // MyTube back on screen, offline: tried again now (the schedule starts over)
    if (on && !was) { this.tries = 0; this.nextTry = 0; }
    this.tick();
};
// by itself: on the schedule; the driver's Connect: now
Uplink.prototype.join = function (why) {
    const t = this.target(), w = this.st && this.st.wifi;
    const b = this.opts.backoff;
    this.nextTry = this.opts.now() + b[Math.min(b.length - 1, this.tries + 1)];
    if (!t || !w || !w.enabled || ['off', 'unavailable'].indexOf(w.link) >= 0) return Promise.resolve({ ok: false, error: !w ? 'no uplink Wi-Fi' : !w.enabled || w.link === 'off' ? 'Wi-Fi off' : !t ? 'no saved network' : 'Wi-Fi unavailable' });
    this.tries++;
    this.asked = this.opts.now();
    this.opts.log('internet: joining the last Wi-Fi network (' + why + ', try ' + this.tries + ')');
    return this.request({ op: 'wifi-connect', ssid: t }).then((r) => {
        this.err = r.ok ? null : String(r.error || 'refused').slice(0, 160);
        if (!r.ok) { this.asked = 0; this.opts.log('internet: the uplink refused the join: ' + this.err.replace(t, '<network>')); }
        this.changed();
        return r;
    });
};
Uplink.prototype.connect = function () {
    if (this.online()) return Promise.resolve({ ok: true });
    this.tick();
    return this.join('Connect pressed');
};
// one request on the uplink's control socket: a JSON line in, one back
Uplink.prototype.request = function (o) {
    return new Promise((resolve) => {
        let buf = '', done = false;
        const finish = (r) => { if (done) return; done = true; try { s.destroy(); } catch (e) { /* closed */ } resolve(r); };
        const s = net.createConnection(this.opts.ctlSock);
        s.setTimeout(10000, () => finish({ ok: false, error: 'no answer from the uplink' }));
        s.on('error', (e) => finish({ ok: false, error: e.code === 'ENOENT' ? 'no uplink' : 'uplink: ' + e.code }));
        s.on('connect', () => s.write(JSON.stringify(o) + '\n'));
        s.on('data', (d) => {
            buf += d;
            if (buf.length > 4096) return finish({ ok: false, error: 'bad answer from the uplink' });
            const i = buf.indexOf('\n');
            if (i < 0) return;
            let j = null;
            try { j = JSON.parse(buf.slice(0, i)); } catch (e) { j = null; }
            finish(j && typeof j === 'object' ? { ok: j.ok === true, error: typeof j.error === 'string' ? j.error : undefined } : { ok: false, error: 'bad answer from the uplink' });
        });
        s.on('end', () => finish({ ok: false, error: 'no answer from the uplink' }));
    });
};

module.exports = { Uplink, readStatus, BACKOFF_MS };
