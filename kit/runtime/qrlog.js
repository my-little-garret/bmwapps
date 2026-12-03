'use strict';
/**
 * qrlog.js - Settings > QR log: MyTube's recent log as QR codes on screen, to photograph with a phone. No SSH and no
 * server: the photos go with an issue (or a chat), and tools/qrlog_decode.py turns them back into the log.
 * (After akakingj/myapp-id7 kit/runtime/qrlog.js, MIT, cauliflowermossgrape: the same code format, so that repo's
 * decoder reads these too. Here the text comes from the service, redacted, and arrives later: the sheet waits for it.)
 *
 * A code: a text line "MGULOG2 d0 <app> <version> <page>/<pages>" and a newline, then that page's lines compressed
 * (raw deflate, no preset dictionary: "d0"). In a page a line's time is "+<seconds> " after the line before (the first
 * keeps hh:mm:ss). Each page is compressed on its own: any photo reads without the others. A phone's own QR reader
 * shows the first line, then gibberish.
 *
 *   pages(text, size, head)   the text cut into codes' worth of whole lines, the newest on page 1: [Buffer]
 *   logText(file)             an app log made short (the fallback when the service can't send its own): times as
 *                             hh:mm:ss under "-- <date>" lines, the SDK's chatter left out, a VIN, e-mails and tokens masked
 *   tailLines(file, max)      the newest whole lines of a file, at most max bytes (what the app hands the service)
 *   qrLogSheet(opts)          the sheet (sheet.js): opts { text() -> string | null (null: still loading), error() ->
 *                             string | null, refresh(), app, version, title, help } -> code, page and size buttons
 *
 * Node 8 (the car's): no ?. ?? or newer calls.
 */
const fs = require('fs');
const zlib = require('zlib');
const qr = require('./qrcode');
const { pill, TOP } = require('./sheet');

const SIZES = {
    // (on the car's 1920 x 720 screen: about 6, 5 and 3 screen pixels a module; version 23 is left out, a common
    // reader library reads it wrong)
    large: { version: 15, label: 'Large codes' },           // 77 modules: easiest to scan, least text per code
    medium: { version: 20, label: 'Medium codes' },         // 97
    small: { version: 30, label: 'Small codes' },           // 137: the most text, needs a steady photo
};
const ORDER = ['medium', 'large', 'small'];   // the size button's order: Medium (the start), Large (the hint's way out), Small
const MAX_PAGES = 8, LINE_MAX = 300, SDK_MAX = 160, TAIL_BYTES = 128 * 1024;
const MAGIC = 'MGULOG2 d0';

/** A file's newest whole lines, at most max bytes; [] when it can't be read. */
function tailLines(file, max) {
    try {
        const fd = fs.openSync(file, 'r');
        try {
            const st = fs.fstatSync(fd), n = Math.min(st.size, max), buf = Buffer.alloc(n);
            fs.readSync(fd, buf, 0, n, st.size - n);
            const ls = buf.toString('utf8').split('\n');
            if (n < st.size) ls.shift();                   // cut mid-line
            return ls.filter((l) => l.length);
        } finally { fs.closeSync(fd); }
    } catch (e) { return []; }
}

/** What no photo needs: a VIN, e-mail addresses, Google tokens. (The service's own redaction does far more.) */
function mask(s) {
    return String(s).replace(/\b[A-HJ-NPR-Z0-9]{17}\b/g, (x) => (/[A-Z]/.test(x) ? '<VIN>' : x))
        .replace(/[\w.+-]+@[\w-]+(?:\.[\w-]+)+/g, '[email]')
        .replace(/\bya29\.[\w.-]+/g, '[secret]').replace(/\b1\/\/[\w.-]{20,}/g, '[secret]')
        .replace(/\b(Bearer|OAuth)\s+[\w.~+\/-]+=*/gi, '$1 [secret]');
}

/** The app's log made short for the codes: the last TAIL_BYTES, times as hh:mm:ss, stack and noise lines left out. */
function logText(file) {
    let day = '', last = null;
    const out = [];
    tailLines(file, TAIL_BYTES).forEach((l) => {
        const m = /^(\d{4}-\d\d-\d\d)T(\d\d:\d\d:\d\d)\.\d+Z (\w+) (.*)$/.exec(l);
        if (!m) return;                                    // stack lines and wrapped SDK dumps
        if (/^(loop MAIN|display: \d)/.test(m[4])) return; // frame-rate lines
        // BMW's SDK: its errors only, cut short (they run to whole stack dumps); its warnings and info left out
        if (/^SDK_/.test(m[3]) && m[3] !== 'SDK_ERROR') return;
        const msg = m[4].slice(0, m[3] === 'SDK_ERROR' ? SDK_MAX : LINE_MAX);
        if (msg === last) return;                          // the same line again
        last = msg;
        if (m[1] !== day) { day = m[1]; out.push('-- ' + day + ' (UTC)'); }
        out.push(m[2] + ' a ' + (m[3] === 'INFO' ? '' : m[3] + ' ') + msg);
    });
    return mask(out.join('\n'));
}

/** A page's lines with each time after the first as "+<seconds>" since the line before (a step back: the time again). */
function relTimes(lines) {
    let last = null;
    return lines.map((l) => {
        const m = /^(\d\d):(\d\d):(\d\d) (.*)$/.exec(l);
        if (!m) return l;
        const t = +m[1] * 3600 + +m[2] * 60 + +m[3], out = last === null || t < last ? l : '+' + (t - last) + ' ' + m[4];
        last = t;
        return out;
    });
}
const pack = (lines) => zlib.deflateRawSync(Buffer.from(relTimes(lines).join('\n'), 'utf8'), { level: 9 });

/**
 * The text cut into pages, each the most whole lines whose compressed size fits the size's code, from the newest back:
 * page 1 has the newest lines (oldest first within a page), and the oldest are left out when they don't all fit in
 * MAX_PAGES. -> [Buffer] (header line + deflate)
 */
function pages(text, size, head) {
    const cap = qr.capacity(SIZES[size].version, 'L');
    const top = (n, of) => MAGIC + ' ' + String(head || 'app').replace(/\s+/g, ' ').trim() + ' ' + n + '/' + of + '\n';
    const room = cap - Buffer.byteLength(top(MAX_PAGES, MAX_PAGES));
    const lines = String(text || '').split('\n').filter((l) => l.length);
    // each page starts with its day (the "-- date" line before its first line), so every page reads alone
    const days = [];
    lines.forEach((l, i) => { days[i] = /^-- /.test(l) ? null : (i && (/^-- /.test(lines[i - 1]) ? lines[i - 1] : days[i - 1])) || null; });
    const part = (a, b) => (days[a] ? [days[a]] : []).concat(lines.slice(a, b));
    const rev = [];
    let end = lines.length;
    while (end > 0 && rev.length < MAX_PAGES) {
        // the most lines ending at `end` that fit (binary search: compressed size grows with the lines)
        let lo = 1, hi = end;
        if (pack(part(end - 1, end)).length > room) { end--; continue; }   // one line too long alone: left out
        while (lo < hi) {
            const mid = Math.ceil((lo + hi) / 2);
            if (pack(part(end - mid, end)).length <= room) lo = mid; else hi = mid - 1;
        }
        rev.push(pack(part(end - lo, end)));
        end -= lo;
    }
    if (!rev.length) rev.push(pack(['(the log is empty)']));
    return rev.map((z, i) => Buffer.concat([Buffer.from(top(i + 1, rev.length), 'utf8'), z]));
}

/** The QR log sheet. opts: see the top. */
function qrLogSheet(opts) {
    const o = opts || {};
    const st = { size: 'medium', page: 0, list: null, codes: {}, text: null };      // Medium each time it opens
    const head = () => (o.app || 'app') + ' ' + (o.version || '');
    const text = () => { try { return o.text ? o.text() : null; } catch (e) { return null; } };
    const load = () => {
        const s = text();
        if (s == null) return;                             // still loading: the sheet says so
        st.text = s;
        st.list = pages(s, st.size, head());
        st.page = Math.min(st.page, st.list.length - 1);
        st.codes = {};
    };
    const refresh = () => { st.list = null; st.text = null; st.page = 0; if (o.refresh) o.refresh(); load(); };
    const turn = (d) => { if (st.list) st.page = Math.max(0, Math.min(st.list.length - 1, st.page + d)); };
    const nextSize = () => {
        st.size = ORDER[(ORDER.indexOf(st.size) + 1) % ORDER.length]; st.page = 0;
        if (st.text != null) { st.list = pages(st.text, st.size, head()); st.codes = {}; }
    };
    // the buttons, in the controller's order: turning moves along them, pressing uses one (Next first)
    const BUTTONS = [
        { id: 'prev', label: () => 'Previous page', run: () => { turn(-1); return null; } },
        { id: 'next', label: () => 'Next page', run: () => { turn(1); return null; } },
        { id: 'size', label: () => SIZES[st.size].label, run: () => { nextSize(); return null; } },
        { id: 'refresh', label: () => 'Refresh log', run: () => { refresh(); return null; } },
        { id: 'back', label: () => 'Back', run: () => 'close' },
    ];
    st.focus = 1;
    const code = (i) => st.codes[i] || (st.codes[i] = qr.encode(st.list[i], { version: SIZES[st.size].version, ecl: 'L' }));
    load();
    return {
        title: o.title || 'QR log',
        qrlog: true,
        draw(r, t) {
            if (!st.list) load();                          // the service's text arrived since the last frame
            r.clear(t.bg);
            const targets = [], bottom = 512 + (r.extra || 0) - 6, box = bottom - (TOP + 4), x0 = 40;
            if (st.list) {
                // the code: as big as the page allows, black on white with its quiet zone (4 modules). Each module a whole
                // number of screen pixels (sc: screen pixels a page pixel), so no seams between the rows to trip a reader.
                const q = code(st.page), sc = r.textScale || 1, n = q.size + 8;
                const dev = Math.max(1, Math.floor(box * sc / n)), side = dev * n / sc;
                const ox = Math.round((x0 + (box - side) / 2) * sc), oy = Math.round((TOP + 4 + (box - side) / 2) * sc);
                const at = (v, k) => (v + k * dev) / sc;   // module edge k (with the quiet zone) in page pixels
                r.fillRect(at(ox, 0), at(oy, 0), side, side, '#ffffff');
                for (let y = 0; y < q.size; y++) {
                    for (let x = 0; x < q.size;) {
                        if (!q.get(x, y)) { x++; continue; }
                        let e = x;
                        while (e < q.size && q.get(e, y)) e++;
                        r.fillRect(at(ox, x + 4), at(oy, y + 4), (e - x) * dev / sc, dev / sc, '#000000');
                        x = e;
                    }
                }
            } else {
                // waiting for the service (it gathers its log and the health check: up to about 10 s)
                r.strokeRoundRect(x0, TOP + 4, box, box, 8, 2, t.dim);
                const err = o.error ? o.error() : null;
                r.text(err || 'Gathering the log...', x0 + box / 2, TOP + 4 + box / 2, 24, t.dim, { align: 'center' });
            }
            // the text and the buttons on the right
            const tx = x0 + box + 50, tw = 1600 - 40 - tx;
            r.text(o.title || 'QR log', tx, TOP + 46, 34, t.text, { font: 'bold' });
            if (st.list) r.text((st.page + 1) + ' / ' + st.list.length, tx, TOP + 92, 26, t.text, { literal: true });
            const help = (typeof o.help === 'function' ? o.help() : o.help) || ['Photograph every page with your phone', 'and send the photos with your question.', 'The newest lines are on page 1.'];
            help.forEach((h, i) => r.text(h, tx, TOP + 138 + i * 32, 22, t.dim));
            // the buttons: the controller's one lit (Next until the controller moves it)
            const by = TOP + 250, bw = Math.floor((tw - 16) / 2), sy = by + 68, ky = sy + 68;
            const place = { prev: [tx, by, bw], next: [tx + bw + 16, by, bw], size: [tx, sy, bw], refresh: [tx + bw + 16, sy, bw], back: [tx, ky, tw] };
            BUTTONS.forEach((b, i) => {
                const p = place[b.id];
                pill(r, t, p[0], p[1], p[2], 50, b.label(), i === st.focus);
                targets.push({ x: p[0], y: p[1] - 6, w: p[2], h: 62, act: () => { st.focus = i; return b.run(); } });
            });
            r.text(st.size === 'small' ? 'Small: more text per code, hold the phone steady.' : st.size === 'large' ? 'Large: easiest to scan, more pages.' : 'Too hard to scan? Try Large codes.',
                tx, Math.min(bottom - 8, ky + 92), 20, t.dim);
            return targets;
        },
        // the controller: turning (or pushing up / down) moves along the buttons, pressing uses the lit one, left goes
        // back; pushed up from the first button: the header's tabs
        move(d) { st.focus = Math.max(0, Math.min(BUTTONS.length - 1, st.focus + (d > 0 ? 1 : -1))); },
        press() { return BUTTONS[st.focus].run(); },
        back() { return 'close'; },
        top() { return st.focus === 0; },
        /** The codes' contents as they are now; null while loading (tests). */
        contents() { return st.list ? st.list.slice() : null; },
        /** The page shown, the size and how many pages (tests). */
        state() { return { page: st.page, size: st.size, pages: st.list ? st.list.length : 0, focus: st.focus }; },
    };
}

module.exports = { qrLogSheet, pages, logText, tailLines, mask, SIZES, MAGIC };
