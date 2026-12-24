// node worker_test.mjs
import assert from 'assert';
import worker from './worker.mjs';

let sent;
globalThis.fetch = async (url, o) => { sent = { url, form: o.body }; return new Response(null, { status: 200 }); };
const env = { WEBHOOK: 'https://discord.com/api/webhooks/1/x' };
const post = (ip, form) => worker.fetch(new Request('https://relay/', { method: 'POST', body: form, headers: { 'cf-connecting-ip': ip } }), env);
const report = () => {
    const f = new FormData();
    f.set('payload_json', JSON.stringify({ content: '@everyone logs', allowed_mentions: { parse: ['everyone'] } }));
    f.set('files[0]', new Blob(['boom']), '../logs.txt');
    f.set('username', 'someone else');
    return f;
};

assert.strictEqual((await post('a', report())).status, 204);
assert.strictEqual(sent.url, env.WEBHOOK);
assert.deepStrictEqual(JSON.parse(sent.form.get('payload_json')).allowed_mentions, { parse: [] });
assert.strictEqual(sent.form.get('files[0]').name, '.._logs.txt');
assert.strictEqual(await sent.form.get('files[0]').text(), 'boom');
assert.strictEqual(sent.form.get('username'), null);
sent = null;
assert.strictEqual((await post('b', new FormData())).status, 400);
assert.strictEqual((await worker.fetch(new Request('https://relay/'), env)).status, 405);
assert.strictEqual(sent, null);
for (let i = 0; i < 19; i++) await post('a', report());
assert.strictEqual((await post('a', report())).status, 429);
console.log('OK');
