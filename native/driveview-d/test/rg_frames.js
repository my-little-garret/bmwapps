'use strict';
// SPDX-License-Identifier: GPL-3.0-or-later
// iAP2 route guidance messages for the tests and the previews, built as the phone sends them (rg.js's layout):
// 40 40 | len | msgid | TLVs (len incl. the 4-byte header | id | value), big-endian.
const be16 = (n) => { const b = Buffer.alloc(2); b.writeUInt16BE(n & 0xffff, 0); return b; };
const be32 = (n) => { const b = Buffer.alloc(4); b.writeUInt32BE(n >>> 0, 0); return b; };
const be64 = (n) => { const b = Buffer.alloc(8); b.writeUInt32BE(Math.floor(n / 4294967296), 0); b.writeUInt32BE(n % 4294967296, 4); return b; };
const s16 = (n) => be16(n < 0 ? n + 0x10000 : n);
const u8 = (n) => Buffer.from([n & 0xff]);
const text = (s) => Buffer.concat([Buffer.from(s, 'utf8'), Buffer.from([0])]);
const tlv = (id, v) => Buffer.concat([be16(v.length + 4), be16(id), v]);
const message = (msgid, parts) => {
    const body = Buffer.concat(parts);
    return Buffer.concat([Buffer.from([0x40, 0x40]), be16(body.length + 6), be16(msgid), body]);
};

// update: {state, road, dest, eta, timeLeft, distLeft, dist, distUnits, list, count, laneIndex, laneShowing, source}
function update(o) {
    const p = [tlv(0x00, be16(0x0f0e))];
    if (o.state !== undefined) p.push(tlv(0x01, u8(o.state)));
    if (o.road !== undefined) p.push(tlv(0x03, text(o.road)));
    if (o.dest !== undefined) p.push(tlv(0x04, text(o.dest)));
    if (o.eta !== undefined) p.push(tlv(0x05, be64(o.eta)));
    if (o.timeLeft !== undefined) p.push(tlv(0x06, be64(o.timeLeft)));
    if (o.distLeft !== undefined) p.push(tlv(0x07, be32(o.distLeft)));
    if (o.dist !== undefined) p.push(tlv(0x0A, be32(o.dist)));
    if (o.distUnits !== undefined) p.push(tlv(0x0C, u8(o.distUnits)));
    if (o.list !== undefined) p.push(tlv(0x0D, Buffer.concat(o.list.map(be16))));
    if (o.count !== undefined) p.push(tlv(0x0E, be16(o.count)));
    if (o.laneIndex !== undefined) p.push(tlv(0x10, be16(o.laneIndex)));
    if (o.laneShowing !== undefined) p.push(tlv(0x12, u8(o.laneShowing)));
    if (o.source !== undefined) p.push(tlv(0x13, text(o.source)));
    return message(0x5201, p);
}
// maneuver: {index, desc, type, road, dist, side, junction, roads:[deg], exitAngle}
function maneuver(o) {
    const p = [tlv(0x00, be16(0x0f0e)), tlv(0x01, be16(o.index))];
    if (o.desc !== undefined) p.push(tlv(0x02, text(o.desc)));
    if (o.type !== undefined) p.push(tlv(0x03, u8(o.type)));
    if (o.road !== undefined) p.push(tlv(0x04, text(o.road)));
    if (o.dist !== undefined) p.push(tlv(0x05, be32(o.dist)));
    if (o.side !== undefined) p.push(tlv(0x08, u8(o.side)));
    if (o.junction !== undefined) p.push(tlv(0x09, u8(o.junction)));
    (o.roads || []).forEach((a) => p.push(tlv(0x0A, s16(a))));
    if (o.exitAngle !== undefined) p.push(tlv(0x0B, s16(o.exitAngle)));
    return message(0x5202, p);
}
// lanes: {index, lanes:[{status, angles, hi}]}
function lanes(o) {
    const p = [tlv(0x00, be16(0x0f0e)), tlv(0x01, be16(o.index))];
    o.lanes.forEach((l, i) => {
        const sub = [tlv(0x00, be16(i)), tlv(0x01, u8(l.status))].concat((l.angles || []).map((a) => tlv(0x02, s16(a))));
        if (l.hi !== undefined) sub.push(tlv(0x03, s16(l.hi)));
        p.push(tlv(0x02, Buffer.concat(sub)));
    });
    return message(0x5204, p);
}
// the tap's datagram around a message (rg.js MAGIC): MTRG | 1 | kind | pid | payload
const datagram = (kind, pid, payload) => Buffer.concat([Buffer.from('MTRG', 'latin1'), Buffer.from([1, kind]), be32(pid), payload || Buffer.alloc(0)]);

// a Kakao Navi drive as its habits are recorded (HMG_Phone_Projection_TBT): the current maneuver at index 0, the
// next at 1, "… 방면" names, the distance to the turn counting down in the updates
const KAKAO = [
    update({ state: 1, source: '카카오내비', dest: '시청역', road: '시민로', list: [0, 1], count: 3, dist: 450, distUnits: 2, distLeft: 12300, timeLeft: 1080 }),
    maneuver({ index: 0, type: 2, road: '중앙로 방면', dist: 450, side: 0 }),
    maneuver({ index: 1, type: 3, road: '한강대로', dist: 4700, side: 0 }),
    maneuver({ index: 2, type: 12, road: '시청역', dist: 900 }),
    update({ dist: 430 }),
];

module.exports = { update: update, maneuver: maneuver, lanes: lanes, datagram: datagram, message: message, tlv: tlv, be16: be16, KAKAO: KAKAO };
