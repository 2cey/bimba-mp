// Crash reports land here and stay 30 days. The publisher downloads the new ones with ../reports.py, so nothing has to
// be passed around by hand and no address that could be abused is inside the app. Free plan. Once, in this folder:
//   npx wrangler login
//   npx wrangler kv namespace create REPORTS    (put the id it prints into wrangler.toml)
//   npx wrangler secret put KEY                 (the same long random line as in ../reports.key)
//   npx wrangler deploy                         (put the https://....workers.dev URL it prints into ../report-url.txt)
const seen = new Map();   // shortcut: per Cloudflare location and forgotten on restart; use a rate limiting binding if spammed

function tooMany(ip, now = Date.now()) {
    const recent = (seen.get(ip) || []).filter(t => now - t < 10 * 60_000);
    recent.push(now);
    seen.set(ip, recent);
    if (seen.size > 1000) seen.delete(seen.keys().next().value);
    return recent.length > 20;
}

const KEEP = 30 * 86400;

// Only for the holder of KEY: GET / lists the reports, GET /<id> is one of them.
async function read(request, env, id) {
    if (!env.KEY || request.headers.get('authorization') !== 'Bearer ' + env.KEY) return new Response(null, { status: 401 });
    if (id) {
        const data = await env.REPORTS.get(id, 'arrayBuffer');
        return data ? new Response(data) : new Response(null, { status: 404 });
    }
    const all = [];
    let cursor;
    do {
        const page = await env.REPORTS.list({ cursor });
        for (const k of page.keys) all.push({ id: k.name, ...k.metadata });
        cursor = page.list_complete ? undefined : page.cursor;
    } while (cursor);
    return Response.json(all);
}

export default {
    async fetch(request, env) {
        const say = (status, headers) => new Response(null, { status, headers });
        if (request.method === 'GET') return read(request, env, decodeURIComponent(new URL(request.url).pathname.slice(1)));
        if (request.method !== 'POST') return say(405);
        if (tooMany(request.headers.get('cf-connecting-ip') || '?')) return say(429, { 'retry-after': '600' });
        if (Number(request.headers.get('content-length') || 0) > 10 << 20) return say(413);
        let form;
        try { form = await request.formData(); } catch { return say(400); }
        const file = form.get('files[0]');
        if (!file || typeof file === 'string' || file.size > 9 << 20) return say(400);
        let line = '';
        try { line = String(JSON.parse(form.get('payload_json')).content); } catch { /* no line of text */ }
        // nothing of the sender's is kept but the file, its cleaned name and one short line
        const name = String(file.name).replace(/[^\w.-]/g, '_').slice(0, 80);
        const id = new Date().toISOString().replace(/[:.]/g, '-') + '_' + crypto.randomUUID().slice(0, 8);
        try {
            await env.REPORTS.put(id, await file.arrayBuffer(), { expirationTtl: KEEP, metadata: { name, line: line.slice(0, 200) } });
        } catch {
            return say(503, { 'retry-after': '600' });          // full, or over the day's free writes
        }
        return say(204);
    },
};
