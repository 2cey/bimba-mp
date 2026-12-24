// Crash reports come here instead of going straight to Discord, so the webhook stays on Cloudflare and not inside
// an app anyone can download. Free plan. Once, in this folder:
//   npx wrangler login
//   npx wrangler secret put WEBHOOK      (paste the Discord webhook URL when asked)
//   npx wrangler deploy                  (put the https://....workers.dev URL it prints into ../report-url.txt)
const seen = new Map();   // shortcut: per Cloudflare location and forgotten on restart; use a rate limiting binding if spammed

function tooMany(ip, now = Date.now()) {
    const recent = (seen.get(ip) || []).filter(t => now - t < 10 * 60_000);
    recent.push(now);
    seen.set(ip, recent);
    if (seen.size > 1000) seen.delete(seen.keys().next().value);
    return recent.length > 20;
}

export default {
    async fetch(request, env) {
        const say = (status, headers) => new Response(null, { status, headers });
        if (request.method !== 'POST') return say(405);
        if (tooMany(request.headers.get('cf-connecting-ip') || '?')) return say(429, { 'retry-after': '600' });
        if (Number(request.headers.get('content-length') || 0) > 10 << 20) return say(413);
        let form;
        try { form = await request.formData(); } catch { return say(400); }
        const file = form.get('files[0]');
        if (!file || typeof file === 'string' || file.size > 9 << 20) return say(400);
        let content = '';
        try { content = String(JSON.parse(form.get('payload_json')).content); } catch { /* no line of text */ }
        // rebuilt from scratch: nothing else of the sender's reaches Discord, and nobody gets pinged
        const out = new FormData();
        out.set('payload_json', JSON.stringify({ content: content.slice(0, 200), allowed_mentions: { parse: [] } }));
        out.set('files[0]', file, String(file.name).replace(/[^\w.-]/g, '_').slice(0, 80));
        const r = await fetch(env.WEBHOOK, { method: 'POST', body: out });
        const wait = r.headers.get('retry-after');
        return say(r.ok ? 204 : r.status, wait ? { 'retry-after': wait } : {});
    },
};
