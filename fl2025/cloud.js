// The version button's downloads: the files of the newest release of the public repository, served on a local
// port so the updater (client/launcher/update.h) checks the signature and hashes as for a host's update.
//   node cloud.js serve <port>
// GitHub's asset names can't hold "/": release.py uploads server/x.js as server__x.js.
'use strict';
const http = require('http');
const { Readable, pipeline } = require('stream');

const BASE = 'https://github.com/2cey/bimba-mp/releases/latest/download/';

function serve(port, base = BASE) {
    const server = http.createServer(async (req, res) => {
        try {
            const m = /^\/update\/([\w-]+(?:\/[\w-]+)*(?:\.[\w-]+)+)$/.exec(req.url);
            if (!m) return res.writeHead(404).end();
            const r = await fetch(base + m[1].replace(/\//g, '__'), { signal: AbortSignal.timeout(300000) });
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

module.exports = { serve };
if (require.main === module && process.argv[2] === 'serve') serve(Number(process.argv[3]));
