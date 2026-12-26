// node cloud_test.js: files served from a folder standing in for a release, through cloud.js.
'use strict';
const assert = require('assert');
const http = require('http');
const cloud = require('./cloud.js');

(async () => {
    const assets = { 'update.manifest': 'list', 'server__server.js': 'code', 'bimba_engine.dll': 'x'.repeat(3 << 20) };
    const page = http.createServer((q, r) => {
        const d = assets[q.url.slice(1)];
        if (d) r.end(d); else r.writeHead(404).end();
    }).listen(0, '127.0.0.1');
    await new Promise(ok => page.once('listening', ok));
    const local = cloud.serve(0, `http://127.0.0.1:${page.address().port}/`);
    await new Promise(ok => local.once('listening', ok));
    const get = async n => {
        const r = await fetch(`http://127.0.0.1:${local.address().port}/update/${n}`);
        return r.ok ? r.text() : null;
    };
    assert.strictEqual(await get('update.manifest'), 'list');
    assert.strictEqual(await get('server/server.js'), 'code');
    assert.strictEqual(await get('bimba_engine.dll'), assets['bimba_engine.dll']);
    assert.strictEqual(await get('nothing.txt'), null);
    assert.strictEqual(await get('a/..%2f..%2fx.y'), null);
    const two = http.createServer((q, r) => {
        const v = { '/old/update.manifest': 5, '/new/update.manifest': 9 }[q.url];
        if (v) r.end(`bimba-update 1\nversion ${v}\n`); else r.writeHead(404).end();
    }).listen(0, '127.0.0.1');
    await new Promise(ok => two.once('listening', ok));
    const at = p => `http://127.0.0.1:${two.address().port}/${p}/`;
    assert.strictEqual(await cloud.newest([at('old'), at('new')]), at('new'));
    assert.strictEqual(await cloud.newest([at('new'), at('old')]), at('new'));
    assert.strictEqual(await cloud.newest([at('old'), at('missing')]), at('old'));
    two.close();
    page.close();
    local.close();
    console.log('OK');
})().catch(e => { console.error(e); process.exit(1); });
