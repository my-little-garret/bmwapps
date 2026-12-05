'use strict';
// SPDX-License-Identifier: GPL-3.0-or-later
// rgtap on the build host: built as for the car (x86-64, glibc symbol versions the car has), preloaded into a test
// "carplay" that calls a stand-in NmeIAP2Message::Decode. Checks: every call returns what the real one returns (an
// exception passes through), the route guidance message reaches driveview-d's receiver (rg.js) byte for byte after a
// hello, a non-pointer and a process with another name send nothing that matters, and the library needs no glibc
// newer than 2.17. Needs gcc and g++; an exec-able RGTAP_TMP (this sandbox's /tmp is noexec):
//   RGTAP_TMP=/some/dir node native/rgtap/test/test_rgtap.js
const assert = require('assert');
const cp = require('child_process');
const dgram = require('dgram');
const fs = require('fs');
const os = require('os');
const path = require('path');
const rg = require('../../driveview-d/rg.js');

const here = __dirname, src = path.join(here, '..');
const dir = fs.mkdtempSync(path.join(process.env.RGTAP_TMP || os.tmpdir(), 'rgtap-'));
const out = (f) => path.join(dir, f);
const results = [];
const ok = (name) => results.push('ok   ' + name);

function build() {
    // the flags the car build uses (Makefile): no fortify or stack protector (newer glibc symbols), unwind tables
    cp.execFileSync('gcc', ['-O2', '-fPIC', '-shared', '-fexceptions', '-fno-stack-protector', '-U_FORTIFY_SOURCE', '-Wall', '-Wextra', '-Werror',
        '-o', out('librgtap.so'), path.join(src, 'rgtap.c'), '-ldl'], { stdio: 'inherit' });
    cp.execFileSync('g++', ['-O2', '-fPIC', '-shared', '-o', out('libfakenme.so'), path.join(here, 'fake_nme.cpp')], { stdio: 'inherit' });
    cp.execFileSync('g++', ['-O2', '-o', out('carplay'), path.join(here, 'carplay.cpp'), '-L' + dir, '-lfakenme', '-Wl,-rpath,' + dir], { stdio: 'inherit' });
    fs.copyFileSync(out('carplay'), out('notcarplay'));
}

function run(prog, port) {
    return new Promise((resolve) => {
        const env = Object.assign({}, process.env, { LD_PRELOAD: out('librgtap.so'), MYTUBE_RG_PORT: String(port) });
        cp.execFile(out(prog), [], { env: env }, (err, stdout, stderr) => resolve({ code: err ? err.code : 0, stdout: stdout, stderr: stderr }));
    });
}

async function main() {
    try {
        build();
        // the ABI the car can load: nothing above GLIBC_2.17, no fortified or stack-protector calls
        const syms = cp.execFileSync('readelf', ['--dyn-syms', '-W', out('librgtap.so')], { encoding: 'utf8' });
        const vers = (syms.match(/GLIBC_[0-9.]+/g) || []).map((v) => v.slice(6).split('.').map(Number));
        assert.ok(vers.length, 'glibc symbols listed');
        vers.forEach((v) => assert.ok(v[0] < 2 || (v[0] === 2 && (v[1] || 0) <= 17), 'GLIBC_' + v.join('.') + ' is newer than the car\'s 2.17'));
        assert.ok(!/__\w+_chk|__stack_chk_fail/.test(syms), 'no fortify or stack protector calls');
        assert.ok(/ _ZN14NmeIAP2Message6DecodeEPKhi$/m.test(syms), 'exports Decode');
        ok('librgtap.so: x86-64, glibc 2.17 symbol versions at most, exports NmeIAP2Message::Decode');

        const got = [];
        const r = new rg.Receiver({ port: 0, log: () => {} });
        const sock = dgram.createSocket('udp4');
        sock.on('message', (b, from) => { got.push(b); r.datagram(b, from); });
        await new Promise((res) => sock.bind(0, '127.0.0.1', res));
        const port = sock.address().port;

        const a = await run('carplay', port);
        assert.strictEqual(a.code, 0, a.stdout + a.stderr);
        assert.ok(/calls ok/.test(a.stdout), a.stdout);
        ok('preloaded: Decode returns what the real one returns, a non-pointer is not read, an exception passes through');
        for (let i = 0; i < 50 && got.length < 3; i++) await new Promise((res) => setTimeout(res, 20));
        assert.strictEqual(got[0].toString('latin1', 0, 4), 'MTRG');
        assert.strictEqual(got[0][5], 2, 'a hello first');
        assert.ok(/decode=_ZN14NmeIAP2Message6DecodeEPKhi/.test(got[0].slice(10).toString()), got[0].slice(10).toString());
        const msgs = got.filter((b) => b[5] === 1).map((b) => b.slice(10));
        const update = msgs.filter((m) => m.length === 19 && m[0] === 0x40 && m[4] === 0x52);
        // the two calls that returned (the throwing one never gets to the copy, made after the real call)
        assert.strictEqual(update.length, 2, msgs.map((m) => m.length).join(','));
        assert.ok(update.every((m) => m.equals(update[0])));
        assert.strictEqual(r.tap, 'live');
        assert.strictEqual(r.g.upd.dist, 430, 'parsed by the receiver');
        ok('the route guidance message reaches the receiver byte for byte, after a hello naming the hooked symbol');

        got.length = 0;
        const b = await run('notcarplay', port);
        assert.strictEqual(b.code, 0, b.stdout + b.stderr);
        await new Promise((res) => setTimeout(res, 100));
        assert.strictEqual(got.length, 0, 'another process: nothing sent');
        ok('a process not named carplay: passes calls through, sends nothing');
        sock.close();
    } catch (e) {
        results.push('FAIL ' + (e && e.stack || e));
    } finally {
        cp.execFileSync('rm', ['-rf', dir]);
    }
    console.log(results.join('\n'));
    process.exit(results.some((x) => x.indexOf('FAIL') === 0) ? 1 : 0);
}
main();
