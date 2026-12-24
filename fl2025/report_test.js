// node report_test.js: report.js against a local stand-in for the webhook. Prints OK.
'use strict';
const assert = require('assert');
const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const crypto = require('crypto');
const report = require('./report.js');

(async () => {
    const got = [];
    let limited = false;
    const server = http.createServer((req, res) => {
        const chunks = [];
        req.on('data', c => chunks.push(c));
        req.on('end', async () => {
            if (!limited) { limited = true; res.writeHead(429, { 'retry-after': '1' }); return res.end(); }
            const form = await new Response(Buffer.concat(chunks), { headers: { 'content-type': req.headers['content-type'] } }).formData();
            const file = form.get('files[0]');
            got.push({ json: JSON.parse(form.get('payload_json')), name: file.name, data: Buffer.from(await file.arrayBuffer()) });
            res.writeHead(204);
            res.end();
        });
    });
    await new Promise(r => server.listen(0, '127.0.0.1', r));
    const url = `http://127.0.0.1:${server.address().port}/hook`;
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'bimba-report-'));

    // an engine file goes out in parts (after one "wait") and comes back byte for byte
    const dll = path.join(dir, 'e.dll'), bytes = crypto.randomBytes(2500);
    fs.writeFileSync(dll, bytes);
    await report.sendEngine(url, dll, '25.1.0.4000', '@everyone <kai>', 1000);
    assert.strictEqual(got.length, 3);
    assert.strictEqual(got[0].name, 'FLEngine_x64-25.1.0.4000.dll.gz.part1of3');
    assert.strictEqual(got[0].json.content, 'FL 25.1.0.4000 engine from everyone kai (1/3)');
    assert.deepStrictEqual(got[0].json.allowed_mentions, { parse: [] });
    const parts = got.map(g => { const p = path.join(dir, g.name); fs.writeFileSync(p, g.data); return p; });
    report.join(path.join(dir, 'back.dll'), parts.reverse());
    assert.ok(fs.readFileSync(path.join(dir, 'back.dll')).equals(bytes));

    // logs lose names, invites, passwords, tickets and addresses; versions stay
    const dirty = 'open C:\\Users\\Some Person\\Documents\\a.flp and C:/Users/somebody/x.wav\n'
        + 'link https://2cey.github.io/bimba-join/#abc:def:me\npassword: hunter2\n'
        + `ticket ${'a2'.repeat(30)}\npeer 84.15.2.200 local 127.0.0.1:5000\nFL build 25.2.3.5171`;
    await report.sendLogs(url, '25.2.3.5171', 'kai', true, report.redact(dirty));
    assert.ok(got[3].json.content.endsWith('(FL crashed)'));
    const text = got[3].data.toString('utf8');
    for (const leak of ['Some Person', 'somebody', 'bimba-join', 'hunter2', 'a2a2a2a2', '84.15.2.200'])
        assert.ok(!text.includes(leak), 'leaked ' + leak);
    for (const kept of ['C:\\Users\\<user>\\Documents\\a.flp', '127.0.0.1:5000', 'FL build 25.2.3.5171'])
        assert.ok(text.includes(kept), 'lost ' + kept);

    assert.ok(report.WEBHOOK.test('https://discord.com/api/webhooks/123/ab_c-D'));
    assert.ok(!report.WEBHOOK.test('https://evil.example/api/webhooks/123/abc'));
    assert.ok(report.RELAY.test('https://bimba-reports.someone.workers.dev'));
    assert.ok(!report.RELAY.test('https://bimba-reports.someone.workers.dev.evil.example/'));

    // the real logs of this PC gather without throwing and without this account's name
    const mine = report.gatherLogs();
    assert.ok(mine.includes('===== engine log =====') && mine.includes('===== Windows crash records for FL ====='));
    assert.ok(!mine.toLowerCase().includes('users\\' + path.basename(os.homedir()).toLowerCase()), 'account name in logs');

    server.close();
    fs.rmSync(dir, { recursive: true, force: true });
    console.log('OK');
})().catch(e => { console.error(e); process.exit(1); });
