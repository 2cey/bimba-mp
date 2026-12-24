// Sends an unsupported FL engine file, or the logs after a crash, to the developer's Discord webhook.
// The app asks the user first (client/launcher/report.h), then runs:
//   node report.js engine <FLEngine_x64.dll> <FL version> <name>
//   node report.js logs <FL version> <name> [crashed]
// Where to: the one line in report-url.txt next to this file (the relay, report-relay/), else report-webhook.txt
// (private builds only: a webhook URL in a public download could be abused by anyone).
// The developer puts an engine file back together with:
//   node report.js join <FLEngine_x64.dll> <part> [<part> ...]
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const zlib = require('zlib');
const { execFileSync } = require('child_process');

const PART = 8 * 1024 * 1024;       // Discord refuses a file over 10 MB
const TAIL = 1024 * 1024;           // only the end of each log
const WEBHOOK = /^https:\/\/(?:(?:ptb|canary)\.)?discord(?:app)?\.com\/api\/webhooks\/\d+\/[\w-]+$/;

const RELAY = /^https:\/\/[a-z0-9-]+\.[a-z0-9-]+\.workers\.dev\/?$/;

// Logs name people's Windows accounts, invites and addresses. None of that is needed to fix a crash.
function redact(text) {
    return text
        .replace(/([A-Za-z]:(?:\\{1,2}|\/)Users(?:\\{1,2}|\/))[^\\/"\r\n]+/gi, '$1<user>')
        .replace(/https?:\/\/[^\s"']*bimba-join[^\s"']*/gi, '<invite>')
        .replace(/("?(?:password|pw)"?\s*[:=]\s*"?)[^\s",}]+/gi, '$1<hidden>')
        .replace(/\b[a-z2-7]{48,}\b/g, '<ticket>')
        .replace(/\b(?!127\.)(?:(?:25[0-5]|2[0-4]\d|1?\d?\d)\.){3}(?:25[0-5]|2[0-4]\d|1?\d?\d)(?![.\d])/g, '<ip>');
}

async function post(url, content, name, data) {
    for (let attempt = 0; attempt < 5; attempt++) {
        const form = new FormData();
        // the name comes from the user: nothing in it may ping anyone
        form.set('payload_json', JSON.stringify({ content, allowed_mentions: { parse: [] } }));
        form.set('files[0]', new Blob([data]), name);
        const r = await fetch(url, { method: 'POST', body: form });
        if (r.ok) return;
        if (r.status !== 429) throw new Error('Discord said HTTP ' + r.status);
        await new Promise(done => setTimeout(done, 1000 * (Number(r.headers.get('retry-after')) || 5)));
    }
    throw new Error('Discord kept saying to wait');
}

const clean = (s, keep) => String(s || '?').replace(keep, '').slice(0, 40) || '?';
const version = v => clean(v, /[^\d.]/g);
const who = n => clean(n, /[^\w .-]/g);

async function sendEngine(url, dll, ver, name, part = PART) {
    const gz = zlib.gzipSync(fs.readFileSync(dll), { level: 9 });
    const total = Math.ceil(gz.length / part);
    for (let i = 0; i < total; i++) {
        const file = `FLEngine_x64-${version(ver)}.dll.gz` + (total > 1 ? `.part${i + 1}of${total}` : '');
        await post(url, `FL ${version(ver)} engine from ${who(name)} (${i + 1}/${total})`, file,
            gz.subarray(i * part, (i + 1) * part));
    }
}

function tail(file) {
    const size = fs.statSync(file).size;
    const buf = Buffer.alloc(Math.min(size, TAIL));
    const fd = fs.openSync(file, 'r');
    fs.readSync(fd, buf, 0, buf.length, size - buf.length);
    fs.closeSync(fd);
    return buf.toString('utf8');
}

// Windows' own record of FL crashing: faulting module, exception code and offset.
function crashRecords() {
    try {
        const out = execFileSync('wevtutil', ['qe', 'Application', '/c:40', '/rd:true', '/f:text',
            "/q:*[System[Provider[@Name='Application Error']]]"], { encoding: 'utf8', windowsHide: true });
        return out.split(/(?=^Event\[\d+\])/m).filter(e => /FL64\.exe/i.test(e)).slice(0, 5).join('\n');
    } catch (e) {
        return 'could not read the Windows event log: ' + e.message;
    }
}

function gatherLogs() {
    const sections = [];
    const add = (title, read) => {
        try { sections.push(`===== ${title} =====\n${read() || '(nothing)'}`); }
        catch (e) { sections.push(`===== ${title} =====\n(not found)`); }
    };
    add('engine log', () => tail(path.join(os.tmpdir(), 'bimba_engine_fl25.log')));
    add('newest session log', () => {
        const dir = path.join(os.homedir(), 'Documents', 'bimba');
        const logs = fs.readdirSync(dir).filter(f => /^session .*\.log$/.test(f))
            .map(f => path.join(dir, f)).sort((a, b) => fs.statSync(b).mtimeMs - fs.statSync(a).mtimeMs);
        return logs.length ? tail(logs[0]) : '';
    });
    add('Windows crash records for FL', crashRecords);
    return redact(sections.join('\n\n'));
}

async function sendLogs(url, ver, name, crashed = false, text = gatherLogs()) {
    await post(url, `Logs from ${who(name)}, FL ${version(ver)}${crashed ? ' (FL crashed)' : ''}`, 'bimba-logs.txt',
        Buffer.from(text, 'utf8'));
}

function join(out, parts) {
    const order = p => Number((/\.part(\d+)of\d+$/.exec(p) || [0, 1])[1]);
    const gz = Buffer.concat([...parts].sort((a, b) => order(a) - order(b)).map(p => fs.readFileSync(p)));
    fs.writeFileSync(out, zlib.gunzipSync(gz), { flag: 'wx' });
}

async function main(args) {
    if (args[0] === 'join') return join(args[1], args.slice(2));
    const relay = path.join(__dirname, 'report-url.txt');
    const url = fs.readFileSync(fs.existsSync(relay) ? relay : path.join(__dirname, 'report-webhook.txt'), 'utf8').trim();
    if (!WEBHOOK.test(url) && !RELAY.test(url)) throw new Error('not a Discord webhook or a relay URL');
    if (args[0] === 'engine') return sendEngine(url, args[1], args[2], args[3]);
    if (args[0] === 'logs') return sendLogs(url, args[1], args[2], args[3] === 'crashed');
    throw new Error('usage: report.js engine <dll> <version> <name> | logs <version> <name> | join <out> <parts>');
}

if (require.main === module)
    main(process.argv.slice(2)).catch(e => { console.error(e.message); process.exitCode = 1; });

module.exports = { redact, sendEngine, sendLogs, gatherLogs, join, WEBHOOK, RELAY };
