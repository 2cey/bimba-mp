// The version button's downloads: the files of the newest release of the public repository, served on a local
// port so the updater (client/launcher/update.h) checks the signature and hashes as for a host's update.
//   node cloud.js serve <port> [experimental]
// GitHub's asset names can't hold "/": release.py uploads server/x.js as server__x.js.
'use strict';
const http = require('http');
const { Readable, pipeline } = require('stream');

const RELEASES = 'https://github.com/2cey/bimba-mp/releases/';
const BASE = RELEASES + 'latest/download/';
const EXPERIMENTAL = RELEASES + 'download/experimental/';     // one pre-release, its files replaced each time

// The one of these releases with the newest build; the first when none can be read.
async function newest(bases) {
    let best = bases[0], top = 0;
    for (const base of bases) {
        try {
            const r = await fetch(base + 'update.manifest', { signal: AbortSignal.timeout(8000) });
            const v = r.ok ? Number((/\nversion (\d+)/.exec(await r.text()) || [])[1]) : 0;
            if (v > top) { top = v; best = base; }
        } catch { /* that one can't be reached */ }
    }
    return best;
}

function serve(port, base = BASE) {
    const server = http.createServer(async (req, res) => {
        try {
            const m = /^\/update\/([\w-]+(?:\/[\w-]+)*(?:\.[\w-]+)+)$/.exec(req.url);
            if (!m) return res.writeHead(404).end();
            const r = await fetch(await base + m[1].replace(/\//g, '__'), { signal: AbortSignal.timeout(300000) });
            if (!r.ok) return res.writeHead(404).end();
            res.writeHead(200);                  // passed on as it arrives, so the updater never waits for a whole file
            pipeline(Readable.fromWeb(r.body), res, () => {});
        } catch {
            res.destroy();                       // offline or cut off: the updater keeps what it has
        }
    });
    server.listen(port, '127.0.0.1');
    return server;
}

module.exports = { serve, newest };
if (require.main === module && process.argv[2] === 'serve')
    serve(Number(process.argv[3]), process.argv[4] === 'experimental' ? newest([BASE, EXPERIMENTAL]) : BASE);
