// An FL 2026 friend (Pulp's messages) in a flim session (bridge.ts). usage (in server/):
//   npm run build && node test/bridge_test.js
const WebSocket = require("ws");
const http = require("http");
const crypto = require("crypto");
const fs = require("fs");
const os = require("os");
const path = require("path");
const { spawn } = require("child_process");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "bimba-bridge-test-"));
const server = spawn(process.execPath, [path.join(__dirname, "..", "dist", "server.js")], {
  env: { ...process.env, PORT: "8093", FLIM_PUBLIC: "", FLIM_PASSWORD: "hk", FLIM_OWNER_KEY: "", FLIM_ASK_DIR: "", TEMP: tmp, TMP: tmp },
  stdio: "ignore",
});
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const ok = (c, what) => { console.log(`${c ? "PASS" : "FAIL"}  ${what}`); if (!c) failed++; };
const sha = (b) => crypto.createHash("sha256").update(b).digest("hex");

async function client(hello) {
  const ws = new WebSocket("ws://127.0.0.1:8093");
  const c = { ws, msgs: [] };
  ws.on("message", (m) => c.msgs.push(JSON.parse(m.toString())));
  await new Promise((r) => ws.on("open", r));
  ws.send(JSON.stringify(hello));
  await sleep(500);
  c.op = async (op) => { ws.send(JSON.stringify({ t: "op", op })); await sleep(300); };
  c.last = () => c.msgs.filter((m) => m.t === "op").at(-1)?.op;
  c.count = () => c.msgs.filter((m) => m.t === "op").length;
  return c;
}

function blob(method, key, hex, body) {
  return new Promise((done) => {
    const req = http.request({ port: 8093, path: `/blob/${hex}`, method, headers: { "x-pulp-key": key, ...(body ? { "content-length": body.length } : {}) } }, (res) => {
      const parts = [];
      res.on("data", (d) => parts.push(d));
      res.on("end", () => done({ status: res.statusCode, body: Buffer.concat(parts) }));
    });
    req.end(body);
  });
}

const flp = (...events) => {
  const body = Buffer.concat(events);
  const head = Buffer.alloc(22);
  head.write("FLhd", 0); head.writeUInt32LE(6, 4); head.write("FLdt", 14); head.writeUInt32LE(body.length, 18);
  return Buffer.concat([head, body]).toString("base64");
};
const version = (v) => Buffer.concat([Buffer.from([199, v.length + 1]), Buffer.from(v + "\0")]);
const clip = (size, mark, track) => {
  const r = Buffer.alloc(size);
  r.writeUInt16LE(track, 12); r.writeUInt32LE(mark, 0x4c);
  return r;
};

(async () => {
  await sleep(1000);
  const user = (id) => ({ id, name: id });
  const host = await client({ t: "host", password: "pw", owner: "hk", user: user("host") });
  const old = await client({ t: "join", session: "01", password: "pw", caps: ["notes.merge"], user: user("old") });
  const key = sha("pw");
  ok((await blob("HEAD", key, "0".repeat(64))).status === 401, "no FL 2026 friend yet: its sample key opens nothing");

  const neu = await client({ t: "join_room", room: "", password: "pw", room_password: "", caps: ["notes.merge", "token"], notes: "lock", user: user("neu") });
  ok(neu.msgs.some((m) => m.t === "welcome" && m.role === "member"), "FL 2026 joins with its own join message");
  const bad = await client({ t: "join_room", room: "", password: "no", user: user("bad") });
  ok(bad.msgs.some((m) => m.code === "bad_password"), "a wrong password is still refused");

  await host.op({ kind: "project.load", name: "a.flp", data: flp(version("25.2.3.5171")) });
  ok(neu.last()?.kind === "project.load", "the host's project reaches FL 2026 as it is");

  // host -> friends
  await host.op({ kind: "notes.part", key: "pat:1:2", pat: 1, grp: 2, data: "AAAA" });
  ok(neu.last().kind === "notes.set" && neu.last().ch === 2 && /"pat":1,"ch":2,"data"/.test(JSON.stringify(neu.last())), "one channel's notes, fields in Pulp's order");
  ok(old.last().kind === "notes.part" && old.last().grp === 2, "another FL 2025 friend gets it unchanged");
  await host.op({ kind: "clips.part", key: "clips:0:499", arr: 0, grp: 499, data: clip(80, 0, 499).toString("base64") });
  let c = Buffer.from(neu.last().data, "base64");
  ok(neu.last().kind === "clips.set" && neu.last().trk === 499 && c.length === 88 && c.readUInt32LE(0x4c) === 0xffffffff && c.readUInt16LE(12) === 499, "a playlist track, with FL 2026's longer clips");
  await host.op({ kind: "pat.op", s: 0xd8, p: [1] });
  ok(neu.last().s === 0xe8 && old.last().s === 0xd8, "clone pattern: each side's own number");

  // FL 2026 -> others
  await neu.op({ kind: "clips.set", key: "clips:0:499", arr: 0, trk: 499, data: Buffer.concat([clip(88, 0xffffffff, 499), clip(88, 0xffffffff, 499)]).toString("base64") });
  c = Buffer.from(host.last().data, "base64");
  ok(host.last().kind === "clips.part" && host.last().grp === 499 && c.length === 160 && c.readUInt32LE(0x4c) === 0, "its clips arrive in FL 2025's size");
  await neu.op({ kind: "notes.set", key: "pat:1:3", pat: 1, ch: 3, data: "BBBB" });
  ok(host.last().kind === "notes.part" && host.last().grp === 3, "its notes change one channel only");

  let n = host.count();
  await neu.op({ kind: "alive" });
  await neu.op({ kind: "arr.add", i: 1 });
  await neu.op({ kind: "fx.clear", trk: 1, slot: 12 });
  await neu.op({ kind: "param.set", id: 0x70000000 + (((1 << 6) | 12) << 16) + 0x8000, v: 1 });
  ok(host.count() === n, "what FL 2025 doesn't have is left out");
  await neu.op({ kind: "param.set", id: 0x70000000 + (1 << 22) + 0x1fc0, v: 1 });
  ok(host.count() === n + 1, "a mixer volume goes through");

  const ext = Buffer.from([172, 0x00, 0x01, 0, 0, 7]); // an FL 2026 extended event (byte sized)
  await neu.op({ kind: "plug.state", unit: "fx", trk: 1, slot: 0, data: flp(version("26.2.3.5893"), ext, Buffer.from([10, 1])) });
  ok(host.last().data === flp(version("25.2.3.5171"), Buffer.from([10, 1])), "its plugin preset: host's version on it, FL 2026 events gone");

  // large changes
  const body = Buffer.from(JSON.stringify({ t: "op", op: { kind: "notes.set", key: "pat:2:0", pat: 2, ch: 0, data: "A".repeat(40000) } }));
  ok((await blob("PUT", key, sha(body), body)).status < 300, "FL 2026 can upload with its own key");
  await neu.op({ kind: "big", h: sha(body), n: body.length, key: "pat:2:0" });
  ok(host.last().kind === "notes.part" && host.last().data.length === 40000, "a large change reaches FL 2025 in full");

  console.log(failed ? `${failed} FAILED` : "all passed");
  server.kill();
  fs.rmSync(tmp, { recursive: true, force: true });
  process.exit(failed ? 1 : 0);
})();
