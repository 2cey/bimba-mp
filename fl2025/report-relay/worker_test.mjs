// node worker_test.mjs
import assert from 'assert';
import worker from './worker.mjs';

const kept = new Map();
const env = {
    KEY: 'k'.repeat(64),
    REPORTS: {
        put: async (id, data, o) => kept.set(id, { data, o }),
        get: async id => kept.get(id)?.data ?? null,
        list: async () => ({ keys: [...kept].map(([name, v]) => ({ name, metadata: v.o.metadata })), list_complete: true }),
    },
};
const post = (ip, form) => worker.fetch(new Request('https://relay/', { method: 'POST', body: form, headers: { 'cf-connecting-ip': ip } }), env);
const get = (path, key, e = env) => worker.fetch(new Request('https://relay/' + path, { headers: key ? { authorization: 'Bearer ' + key } : {} }), e);
const report = () => {
    const f = new FormData();
    f.set('payload_json', JSON.stringify({ content: '@everyone logs' }));
    f.set('files[0]', new Blob(['boom']), '../logs.txt');
    return f;
};

assert.strictEqual((await post('a', report())).status, 204);
assert.strictEqual((await post('b', new FormData())).status, 400);
assert.strictEqual(kept.size, 1);
assert.ok([...kept.values()][0].o.expirationTtl > 0);
assert.strictEqual((await get('')).status, 401);
assert.strictEqual((await get('', 'wrong')).status, 401);
assert.strictEqual((await get('', 'undefined', { REPORTS: env.REPORTS })).status, 401);
const [one] = await (await get('', env.KEY)).json();
assert.strictEqual(one.name, '.._logs.txt');
assert.strictEqual(one.line, '@everyone logs');
assert.strictEqual(await (await get(one.id, env.KEY)).text(), 'boom');
assert.strictEqual((await get(one.id)).status, 401);
assert.strictEqual((await get('nothing', env.KEY)).status, 404);
assert.strictEqual((await worker.fetch(new Request('https://relay/', { method: 'PUT' }), env)).status, 405);
for (let i = 0; i < 19; i++) await post('a', report());
assert.strictEqual((await post('a', report())).status, 429);
console.log('OK');
