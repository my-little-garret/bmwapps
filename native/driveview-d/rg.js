'use strict';
// SPDX-License-Identifier: GPL-3.0-or-later
// CarPlay route guidance for MyTube's split screen (driveview-d 0.1.11): the phone's own turn-by-turn data, the iAP2
// RouteGuidance messages (0x5201 update, 0x5202 maneuver, 0x5204 lanes) the navigation app (Kakao Navi, Apple Maps,
// TMAP...) sends the car over CarPlay. MyTube draws its own card from them over the map half; BMW's turn box is not used.
//
//   phone --iAP2--> carplay (Cinemo) --[rgtap, a later stage]--> UDP 127.0.0.1:42160 --> Receiver --> Guidance
//        --> /run/driveview-d/guide (one JSON line) --> the app's card
//
// Stage 1 (this file, read-only on the car): the parser and the state the card reads, the receiver that waits for the
// tap, and probe(): where on this head unit carplay's iAP2 messages can be read (its process, Cinemo libraries and their
// exported iAP2 symbols, its unit). The tap itself (native/rgtap) is armed in a later release, once the probe of a real
// car says which symbol it can take.
//
// The message and TLV layout follow the public write-ups of two projects that read the same messages from Cinemo on
// other cars: luka-dev/mib2q-carplay-rgi (GPL-3.0, docs/cluster-and-rgi/IAP2_ROUTE_GUIDANCE_TLVS.md, Audi MIB2) and
// nivanikov/EntryNav2-CarPlay-Cluster (rgd/iap2_rgd.h, BMW EntryNav2). Field ids: Apple's accessoryd ACCNav* enums as
// those projects list them. Kakao Navi's habits (source name 카카오내비, the current maneuver at index 0 and the next at
// index 1, "… 방면" road names, roundabout types 6/7 with no angle) come from ch0iiih/HMG_Phone_Projection_TBT's tests.
// Node 8: no ?. / ?? / BigInt.
const fs = require('fs');
const path = require('path');

const MSG = { RG_START: 0x5200, UPDATE: 0x5201, MANEUVER: 0x5202, RG_STOP: 0x5203, LANES: 0x5204, IDENT_START: 0x1D00 };
const PORT = 42160;
const MAGIC = 'MTRG';            // the tap's datagram: MTRG | ver 1 | kind | pid u32 BE | payload
const KIND = { MESSAGE: 1, HELLO: 2 };
const STR_MAX = 160;
const CACHE_MAX = 64;            // maneuvers kept by index (Kakao sends a short window; Apple Maps the whole route)
const ROUTE = { NONE: 0, SET: 1, ARRIVED: 2, LOADING: 3, LOCATING: 4, REROUTING: 5, PROCEED: 6 };

const u16 = (b, o) => (b[o] << 8) | b[o + 1];
const s16 = (b, o) => { const v = u16(b, o); return v & 0x8000 ? v - 0x10000 : v; };
// an unsigned big-endian number of 1, 2, 4 or 8 bytes (8: as a Number, exact below 2^53); null for another length
function num(v) {
    if (v.length === 1) return v[0];
    if (v.length === 2) return u16(v, 0);
    if (v.length === 4) return v.readUInt32BE(0);
    if (v.length === 8) return v.readUInt32BE(0) * 4294967296 + v.readUInt32BE(4);
    return null;
}
// UTF-8 up to the first NUL, control characters dropped, trimmed, capped (a name, not a document)
function str(v) {
    let end = v.indexOf(0);
    if (end < 0) end = v.length;
    const s = v.slice(0, end).toString('utf8').replace(/[\t\n\r]/g, ' ').replace(/[\u0000-\u001f\u007f�]/g, '').replace(/\s+/g, ' ').trim();
    return s.length > STR_MAX ? s.slice(0, STR_MAX) : s;
}
const list16 = (v) => { const a = []; for (let i = 0; i + 1 < v.length; i += 2) a.push(u16(v, i)); return a; };
const slist16 = (v) => { const a = []; for (let i = 0; i + 1 < v.length; i += 2) a.push(s16(v, i)); return a; };

// the TLVs of a parameter block: [{id, v}], or null when any length is wrong (the whole message is dropped then, as a
// half-read delta would leave stale fields behind). TLV: len u16 (with its 4-byte header) | id u16 | value
function tlvs(b, start, end) {
    const out = [];
    let off = start;
    while (off < end) {
        if (end - off < 4) return null;
        const n = u16(b, off);
        if (n < 4 || off + n > end) return null;
        out.push({ id: u16(b, off + 2), v: b.slice(off + 4, off + n) });
        off += n;
    }
    return out;
}

// one iAP2 control-session message: 40 40 | len u16 (the whole message) | msgid u16 | parameters. An iAP2 link packet
// around it (FF 5A, 9-byte header, a checksum byte after) is taken off. -> {msgid, params:[{id, v}]} or null
function parseMessage(buf) {
    if (!Buffer.isBuffer(buf)) return null;
    let b = buf;
    if (b.length >= 15 && b[0] === 0xff && b[1] === 0x5a && b[9] === 0x40 && b[10] === 0x40) b = b.slice(9);
    if (b.length < 6 || b[0] !== 0x40 || b[1] !== 0x40) return null;
    const len = u16(b, 2);
    if (len < 6 || len > b.length) return null;
    const params = tlvs(b, 6, len);
    return params ? { msgid: u16(b, 4), params: params } : null;
}

// 0x5201 RouteGuidanceUpdate: only the fields present (a delta)
function decodeUpdate(params) {
    const u = {};
    params.forEach((p) => {
        const v = p.v, n = num(v);
        switch (p.id) {
        case 0x01: if (v.length >= 1) u.state = v[0]; break;
        case 0x02: if (v.length >= 1) u.maneuverState = v[0]; break;
        case 0x03: u.road = str(v); break;
        case 0x04: u.dest = str(v); break;
        case 0x05: if (n !== null) u.eta = n; break;
        case 0x06: if (n !== null) u.timeLeft = n; break;
        case 0x07: if (n !== null) u.distLeft = n; break;
        case 0x08: u.distLeftText = str(v); break;
        case 0x09: if (v.length >= 1) u.distLeftUnits = v[0]; break;
        case 0x0A: if (n !== null) u.dist = n; break;
        case 0x0B: u.distText = str(v); break;
        case 0x0C: if (v.length >= 1) u.distUnits = v[0]; break;
        case 0x0D: u.list = list16(v); break;
        case 0x0E: if (n !== null) u.count = n; break;
        case 0x0F: if (v.length >= 1) u.inApp = v[0]; break;
        case 0x10: if (n !== null) u.laneIndex = n; break;
        case 0x11: if (n !== null) u.laneTotal = n; break;
        case 0x12: u.laneShowing = v.length >= 1 ? v[0] : 1; break;
        case 0x13: u.source = str(v); break;
        default: break;   // 0x00 component ids, 0x14 and up (EV, stop type, time zone): not drawn
        }
    });
    return u;
}

// 0x5202 RouteGuidanceManeuverUpdate. Angles: signed degrees, negative left (the U-turn's sign follows the side of
// the road: right-hand traffic turns left). JunctionElementAngle (0x0A) may come as repeated TLVs.
function decodeManeuver(params) {
    const m = {};
    params.forEach((p) => {
        const v = p.v, n = num(v);
        switch (p.id) {
        case 0x01: if (n !== null) m.index = n; break;
        case 0x02: m.desc = str(v); break;
        case 0x03: if (v.length >= 1) m.type = v[0]; break;
        case 0x04: m.road = str(v); break;
        case 0x05: if (n !== null) m.dist = n; break;
        case 0x06: m.distText = str(v); break;
        case 0x07: if (v.length >= 1) m.distUnits = v[0]; break;
        case 0x08: if (v.length >= 1) m.side = v[0]; break;
        case 0x09: if (v.length >= 1) m.junction = v[0]; break;
        case 0x0A: m.roads = (m.roads || []).concat(slist16(v)).slice(0, 16); break;
        case 0x0B: if (v.length >= 2) m.exitAngle = s16(v, 0); break;
        case 0x0D: m.exitInfo = str(v); break;
        default: break;   // 0x00 component ids, 0x0C linked lane guidance (the update's lane index is used)
        }
    });
    return m;
}

// 0x5204 RouteGuidanceLaneGuidanceInformation: {index, lanes:[{status 0 not good / 1 good / 2 preferred, angles, hi}]}
function decodeLanes(params) {
    const g = { lanes: [] };
    params.forEach((p) => {
        if (p.id === 0x01) { const n = num(p.v); if (n !== null) g.index = n; return; }
        if (p.id === 0x03) { g.desc = str(p.v); return; }
        if (p.id !== 0x02) return;
        const subs = tlvs(p.v, 0, p.v.length);
        if (!subs) return;
        let lane = null;
        const open = () => { if (g.lanes.length >= 12) { lane = null; return null; } lane = { pos: g.lanes.length, status: 0, angles: [] }; g.lanes.push(lane); return lane; };
        subs.forEach((s) => {
            if (s.id === 0x00) { if (open() && s.v.length >= 1) lane.pos = s.v.length >= 2 ? u16(s.v, 0) : s.v[0]; return; }
            if (!lane && !open()) return;
            if (s.id === 0x01 && s.v.length >= 1) lane.status = s.v[0];
            else if (s.id === 0x02) lane.angles = lane.angles.concat(slist16(s.v)).slice(0, 6);
            else if (s.id === 0x03 && s.v.length >= 2) lane.hi = s16(s.v, 0);
        });
    });
    g.lanes.sort((a, b) => a.pos - b.pos);
    return g;
}

// The guidance the app draws, from the phone's deltas. reset() on a new session, another source, the route's end.
function Guidance(o) {
    this.now = (o && o.now) || Date.now;
    this.seq = 0;
    this.reset('start');
}
Guidance.prototype.reset = function (why) {
    this.upd = {};
    this.man = {};          // index -> maneuver
    this.lanes = {};        // lane guidance index -> {lanes, desc}
    this.at = 0;            // the last route guidance message
    this.seq++;
    this.why = why;
};
// one message (a Buffer as parseMessage takes); true when it changed what is drawn
Guidance.prototype.onMessage = function (buf) {
    const m = parseMessage(buf);
    if (!m) return false;
    if (m.msgid === MSG.IDENT_START) { this.reset('session'); return true; }
    if (m.msgid === MSG.UPDATE) {
        const u = decodeUpdate(m.params);
        const was = this.upd.state;
        if (u.source !== undefined && this.upd.source !== undefined && u.source !== this.upd.source) this.reset('source');
        if (u.state === ROUTE.NONE) this.reset('route end');
        // a new route (set again after it ended or arrived): the last route's maneuvers go
        else if (u.state === ROUTE.SET && was !== undefined && (was === ROUTE.ARRIVED || was === ROUTE.LOADING || was === ROUTE.LOCATING)) { this.man = {}; this.lanes = {}; }
        Object.keys(u).forEach((k) => { this.upd[k] = u[k]; });
    } else if (m.msgid === MSG.MANEUVER) {
        const x = decodeManeuver(m.params);
        if (x.index === undefined) return false;
        const old = this.man[x.index] || {};
        Object.keys(x).forEach((k) => { old[k] = x[k]; });
        this.man[x.index] = old;
        const keys = Object.keys(this.man).map(Number);
        if (keys.length > CACHE_MAX) {
            const keep = this.upd.list || [];
            keys.sort((a, b) => a - b).filter((k) => keep.indexOf(k) < 0).slice(0, keys.length - CACHE_MAX).forEach((k) => { delete this.man[k]; });
        }
    } else if (m.msgid === MSG.LANES) {
        const g = decodeLanes(m.params);
        if (g.index === undefined) return false;
        this.lanes[g.index] = { lanes: g.lanes, desc: g.desc };
        const keys = Object.keys(this.lanes).map(Number).sort((a, b) => a - b);
        if (keys.length > 16) keys.slice(0, keys.length - 16).forEach((k) => { delete this.lanes[k]; });
    } else return false;
    this.at = this.now();
    this.seq++;
    return true;
};
const pick = (m) => {
    if (!m) return null;
    const o = { t: m.type === undefined ? 255 : m.type };
    if (m.exitAngle !== undefined && m.exitAngle >= -180 && m.exitAngle <= 180) o.a = m.exitAngle;
    if (m.junction !== undefined) o.j = m.junction;
    if (m.side !== undefined) o.s = m.side;
    if (m.road) o.road = m.road;
    if (m.desc) o.desc = m.desc;
    if (m.exitInfo) o.exit = m.exitInfo;
    if (m.roads && m.roads.length) o.roads = m.roads.filter((a) => a >= -180 && a <= 180).slice(0, 8);
    return o;
};
// what the app draws: null with nothing to show (no route, or nothing received yet)
Guidance.prototype.snapshot = function () {
    const u = this.upd;
    const list = u.list || [];
    let cur = list.length ? this.man[list[0]] : null;
    // a phone that names no current list (or one not received yet): the lowest index received
    if (!cur && !list.length) { const ks = Object.keys(this.man).map(Number).sort((a, b) => a - b); cur = ks.length ? this.man[ks[0]] : null; }
    const state = u.state;
    if (state === ROUTE.NONE || (state === undefined && !cur)) return null;
    const s = { st: state === undefined ? ROUTE.SET : state, seq: this.seq };
    if (u.source) s.src = u.source;
    if (u.dist !== undefined) s.dist = u.dist;
    else if (cur && cur.dist !== undefined && list.length <= 1) s.dist = cur.dist;
    if (u.distUnits !== undefined) s.du = u.distUnits;
    if (u.distText) s.dt = u.distText;
    if (u.road) s.road = u.road;
    if (u.dest) s.dest = u.dest;
    if (u.distLeft !== undefined) s.left = u.distLeft;
    if (u.timeLeft !== undefined) s.time = u.timeLeft;
    if (cur) s.cur = pick(cur);
    // the next one: the update's list, else the index after the current one (Kakao Navi, TMAP: a window from index 0)
    let next = list.length > 1 ? this.man[list[1]] : null;
    if (!next && cur && cur.index !== undefined) next = this.man[cur.index + 1] || null;
    if (next) { s.next = pick(next); if (next.dist !== undefined) s.next.dist = next.dist; }
    if (u.laneShowing && u.laneIndex !== undefined && this.lanes[u.laneIndex] && this.lanes[u.laneIndex].lanes.length) {
        s.lanes = this.lanes[u.laneIndex].lanes.map((l) => {
            const o = { st: l.status, a: l.angles.filter((a) => a >= -180 && a <= 180) };
            if (l.hi !== undefined && l.hi >= -180 && l.hi <= 180) o.h = l.hi;
            return o;
        });
    }
    return s;
};

// ---- the receiver: the tap's datagrams on 127.0.0.1 only
// opts: {port, log, onChange(receiver), dgram (tests)}. tap: none (nothing from the tap since start), hello (loaded in
// carplay, no guidance yet), live (a route guidance message received)
function Receiver(opts) {
    this.opts = opts;
    this.g = new Guidance(opts);
    this.tap = 'none';
    this.tapPid = 0;
    this.counts = { msg: 0, rg: 0, bad: 0 };
    this.sock = null;
}
Receiver.prototype.start = function () {
    if (this.sock) return;
    const dgram = this.opts.dgram || require('dgram');
    const s = this.sock = dgram.createSocket('udp4');
    s.on('error', (e) => { this.opts.log('route guidance receiver: ' + e.message); try { s.close(); } catch (x) { /* closed */ } if (this.sock === s) this.sock = null; });
    s.on('message', (b, r) => { try { this.datagram(b, r); } catch (e) { this.counts.bad++; } });
    s.bind(this.opts.port === undefined ? PORT : this.opts.port, '127.0.0.1');
};
Receiver.prototype.stop = function () {
    if (!this.sock) return;
    try { this.sock.close(); } catch (e) { /* closed */ }
    this.sock = null;
};
Receiver.prototype.datagram = function (b, r) {
    if (r && r.address !== '127.0.0.1') return;
    if (b.length < 10 || b.toString('latin1', 0, 4) !== MAGIC || b[4] !== 1) { this.counts.bad++; return; }
    const kind = b[5], pid = b.readUInt32BE(6), body = b.slice(10);
    if (kind !== KIND.HELLO && kind !== KIND.MESSAGE) { this.counts.bad++; return; }
    if (pid !== this.tapPid) {
        // another carplay: what the last one said is gone with it
        if (this.tapPid) this.opts.log('route guidance: tap in carplay pid ' + pid + ' (was ' + this.tapPid + ')');
        this.tapPid = pid;
        this.g.reset('carplay ' + pid);
        if (this.tap === 'live') this.tap = 'hello';
        this.changed();
    }
    if (kind === KIND.HELLO) {
        if (this.tap === 'none') { this.tap = 'hello'; this.opts.log('route guidance: tap loaded (' + str(body).slice(0, 80) + ')'); this.changed(); }
        return;
    }
    this.counts.msg++;
    const first = this.tap !== 'live';
    if (first) { this.tap = 'live'; this.opts.log('route guidance: first message from the phone'); }
    if (this.g.onMessage(body)) { this.counts.rg++; this.changed(); } else if (first) this.changed();
};
// carplay ended (no such pid now): its guidance goes
Receiver.prototype.carplayGone = function () {
    if (!this.tapPid) return;
    this.opts.log('route guidance: carplay pid ' + this.tapPid + ' ended');
    this.tapPid = 0;
    if (this.tap === 'live') this.tap = 'hello';
    this.g.reset('carplay ended');
    this.changed();
};
Receiver.prototype.changed = function () { if (this.opts.onChange) this.opts.onChange(this); };

// ---- probe: where carplay's iAP2 messages can be read on this head unit (read-only)
// The symbols a tap could take, by their exact (mangled) names: the name fixes the parameter types, so a pass-through
// hook of a defined, imported one is ABI-exact (EntryNav2 and MIB2 hook these on their Cinemo builds).
const SYMS = {
    dec: '_ZN14NmeIAP2Message6DecodeEPKhi',          // NmeIAP2Message::Decode(const unsigned char*, int)
    enc: '_ZNK14NmeIAP2Message6EncodeER8NmeArrayIhE', // NmeIAP2Message::Encode(NmeArray<unsigned char>&) const
    snd: '_ZN12NmeTransport4SendEPKhjPj',             // NmeTransport::Send(const unsigned char*, unsigned, unsigned*)
    rcv: '_ZN12NmeTransport4RecvER8NmeArrayIhE',      // NmeTransport::Recv(NmeArray<unsigned char>&)
    cci: 'CinemoCreateIAP',
    sia: 'ICinemoIAP_SendIAP2',
};
const INTEREST = /IAP2Message|NmeTransport|CinemoCreateIAP|ICinemoIAP|RouteGuidance|Maneuver|LaneGuidance/;

// the dynamic symbols of an ELF file (32 or 64-bit, either byte order) whose names match re: [{name, def}], def: defined
// here (not undefined). Reads the section headers and .dynsym/.dynstr only. null: not an ELF or unreadable.
function dynsyms(file, re, maxBytes) {
    let fd;
    try {
        fd = fs.openSync(file, 'r');
        const read = (pos, len) => { const b = Buffer.alloc(len); const n = fs.readSync(fd, b, 0, len, pos); return n === len ? b : null; };
        const h = read(0, 64);
        if (!h || h.readUInt32BE(0) !== 0x7f454c46) return null;
        const is64 = h[4] === 2, le = h[5] === 1;
        const U16 = (b, o) => (le ? b.readUInt16LE(o) : b.readUInt16BE(o));
        const U32 = (b, o) => (le ? b.readUInt32LE(o) : b.readUInt32BE(o));
        const U64 = (b, o) => (le ? b.readUInt32LE(o) + b.readUInt32LE(o + 4) * 4294967296 : b.readUInt32BE(o) * 4294967296 + b.readUInt32BE(o + 4));
        const shoff = is64 ? U64(h, 0x28) : U32(h, 0x20), shentsize = U16(h, is64 ? 0x3a : 0x2e), shnum = U16(h, is64 ? 0x3c : 0x30);
        if (!shoff || !shnum || shnum > 4096 || shentsize < (is64 ? 64 : 40)) return null;
        const sh = read(shoff, shnum * shentsize);
        if (!sh) return null;
        const sec = (i) => {
            const o = i * shentsize;
            return is64 ? { type: U32(sh, o + 4), off: U64(sh, o + 0x18), size: U64(sh, o + 0x20), link: U32(sh, o + 0x28), ent: U64(sh, o + 0x38) }
                : { type: U32(sh, o + 4), off: U32(sh, o + 0x10), size: U32(sh, o + 0x14), link: U32(sh, o + 0x18), ent: U32(sh, o + 0x24) };
        };
        let ds = null;
        for (let i = 0; i < shnum; i++) { const s = sec(i); if (s.type === 11) { ds = s; break; } }   // SHT_DYNSYM
        if (!ds || ds.link >= shnum) return [];
        const st = sec(ds.link), cap = maxBytes || 16 * 1024 * 1024;
        if (ds.size > cap || st.size > cap) return null;
        const syms = read(ds.off, ds.size), strs = read(st.off, st.size);
        if (!syms || !strs) return null;
        const ent = ds.ent || (is64 ? 24 : 16), out = [];
        for (let o = ent; o + ent <= syms.length; o += ent) {
            const nameOff = U32(syms, o), shndx = U16(syms, is64 ? o + 6 : o + 14);
            if (nameOff >= strs.length) continue;
            const end = strs.indexOf(0, nameOff);
            const name = strs.toString('latin1', nameOff, end < 0 ? strs.length : end);
            if (re.test(name)) out.push({ name: name, def: shndx !== 0 });
        }
        return out;
    } catch (e) {
        return null;
    } finally {
        if (fd !== undefined) try { fs.closeSync(fd); } catch (e) { /* closed */ }
    }
}
// short names for the code line: libNmeSDK.so.3 -> NmeSDK, the program itself -> its file name
const shortLib = (f) => { const b = path.basename(f); const m = /^lib(.+?)\.so(\.|$)/.exec(b); return m ? m[1] : b; };

// opts: {procDir, systemctl(args, cb) (tests: a fake)}. -> Promise of {code, lines}. code: one short line for the
// screen and the QR log's first page; lines: the detail for the log.
function probe(opts) {
    const procDir = opts.procDir || '/proc';
    const lines = [];
    const procs = [];
    let pids = [];
    try { pids = fs.readdirSync(procDir).filter((n) => /^\d+$/.test(n)); } catch (e) { /* none */ }
    pids.forEach((pid) => {
        let comm = '', maps = '';
        try { comm = fs.readFileSync(path.join(procDir, pid, 'comm'), 'utf8').trim(); } catch (e) { return; }
        try { maps = fs.readFileSync(path.join(procDir, pid, 'maps'), 'utf8'); } catch (e) { maps = ''; }
        const files = [];
        maps.split('\n').forEach((l) => { const i = l.indexOf('/'); if (i > 0) { const f = l.slice(i).trim(); if (files.indexOf(f) < 0 && !/ \(deleted\)$/.test(f)) files.push(f); } });
        const nme = files.filter((f) => /nme|iap|cinemo/i.test(path.basename(f)));
        if (comm !== 'carplay' && !nme.length) return;
        let uid = '?';
        try { const m = /^Uid:\s+(\d+)/m.exec(fs.readFileSync(path.join(procDir, pid, 'status'), 'utf8')); if (m) uid = m[1]; } catch (e) { /* gone */ }
        let unit = '';
        try { const m = /\/([^/\n]+\.service)(\/|$)/m.exec(fs.readFileSync(path.join(procDir, pid, 'cgroup'), 'utf8')); if (m) unit = m[1]; } catch (e) { /* none */ }
        procs.push({ pid: Number(pid), comm: comm, uid: uid, unit: unit, files: files, nme: nme });
    });
    procs.sort((a, b) => (a.comm === 'carplay' ? 0 : 1) - (b.comm === 'carplay' ? 0 : 1) || a.pid - b.pid);
    procs.slice(0, 6).forEach((p) => lines.push('rg proc ' + p.comm + ' pid ' + p.pid + ' uid ' + p.uid + (p.unit ? ' unit ' + p.unit : '') + ' libs ' + (p.nme.map(shortLib).join(',') || '-')));
    const cp = procs.find((p) => p.comm === 'carplay') || procs[0];
    if (!cp) return Promise.resolve({ code: 'RG no carplay', pid: 0, lines: lines.concat(['rg probe: no carplay process and no Cinemo library in any process']) });
    // every Cinemo/iAP2 object carplay maps (and carplay itself): which defines and which imports each symbol of interest
    const where = {};   // name -> {def: [lib], imp: [lib]}
    let read = 0;
    cp.files.filter((f) => /nme|iap|cinemo|carplay|airplay/i.test(path.basename(f))).slice(0, 60).forEach((f) => {
        const syms = dynsyms(f, INTEREST);
        if (!syms) return;
        read++;
        const lib = shortLib(f);
        syms.forEach((s) => {
            const w = where[s.name] || (where[s.name] = { def: [], imp: [] });
            const l = s.def ? w.def : w.imp;
            if (l.indexOf(lib) < 0) l.push(lib);
        });
    });
    const say = (name) => {
        const w = where[name];
        if (!w) return '-';
        return (w.def.join('+') || '?') + (w.imp.length ? '>' + w.imp.join('+') : '');
    };
    const names = Object.keys(where);
    const known = Object.keys(SYMS).map((k) => SYMS[k]);
    const rgNames = names.filter((n) => /RouteGuidance|Maneuver|LaneGuidance/.test(n));
    lines.push('rg ' + cp.comm + ' objects read ' + read + ', symbols of interest ' + names.length + ' (route guidance ' + rgNames.length + ')');
    Object.keys(SYMS).forEach((k) => lines.push('rg sym ' + k + ' ' + SYMS[k] + ' ' + say(SYMS[k])));
    // the other iAP2 names (another signature than the one we know), the route guidance ones first
    names.filter((n) => known.indexOf(n) < 0).sort((a, b) => (/IAP2Message|NmeTransport/.test(b) ? 1 : 0) - (/IAP2Message|NmeTransport/.test(a) ? 1 : 0) || (a < b ? -1 : 1)).slice(0, 40)
        .forEach((n) => lines.push('rg sym+ ' + n.slice(0, 120) + ' ' + say(n)));
    const code = ['RG ' + cp.comm + ' ' + cp.uid, 'dec ' + say(SYMS.dec), 'snd ' + say(SYMS.snd), 'cci ' + say(SYMS.cci), 'rgs ' + rgNames.length];
    const run = opts.systemctl;
    const unit = cp.unit || 'carplay.service';
    if (!run) return Promise.resolve({ code: code.join(' | '), pid: cp.pid, lines: lines });
    const props = ['User', 'Environment', 'EnvironmentFiles', 'DropInPaths', 'RestrictAddressFamilies', 'IPAddressDeny', 'PrivateNetwork', 'ProtectSystem', 'NoNewPrivileges', 'SystemCallFilter'];
    return new Promise((resolve) => {
        run(['show', unit].concat(props.map((p) => '--property=' + p)), (err, out) => {
            const v = {};
            String(out || '').split('\n').forEach((l) => { const i = l.indexOf('='); if (i > 0) v[l.slice(0, i)] = l.slice(i + 1); });
            if (err && !Object.keys(v).length) lines.push('rg unit ' + unit + ': ' + String(err.message || err).slice(0, 80));
            else props.forEach((p) => { if (v[p] !== undefined && v[p] !== '') lines.push('rg unit ' + unit + ' ' + p + '=' + v[p].replace(/\s+/g, ' ').slice(0, p === 'SystemCallFilter' ? 60 : 200)); });
            const pre = /LD_PRELOAD=(\S+)/.exec(v.Environment || '');
            code.push('env ' + (pre ? pre[1].split(':').map(shortLib).join('+') : '-') + (v.EnvironmentFiles ? '+ef' : ''));
            if (v.RestrictAddressFamilies && !/AF_INET(\s|$)/.test(v.RestrictAddressFamilies)) code.push('af ' + v.RestrictAddressFamilies.slice(0, 20));
            if (v.PrivateNetwork === 'yes') code.push('privnet');
            resolve({ code: code.join(' | '), pid: cp.pid, lines: lines });
        });
    });
}

// one snapshot as the app's file: one JSON line. tap and the probe's code are there with or without guidance.
function guideText(rcv, probeCode) {
    const o = { v: 1, tap: rcv ? rcv.tap : 'none' };
    if (probeCode) o.probe = probeCode;
    const s = rcv ? rcv.g.snapshot() : null;
    if (s) o.g = s;
    return JSON.stringify(o) + '\n';
}

module.exports = { MSG: MSG, PORT: PORT, MAGIC: MAGIC, KIND: KIND, ROUTE: ROUTE, SYMS: SYMS, parseMessage: parseMessage, decodeUpdate: decodeUpdate, decodeManeuver: decodeManeuver, decodeLanes: decodeLanes, Guidance: Guidance, Receiver: Receiver, dynsyms: dynsyms, probe: probe, guideText: guideText };
