// The join question (FLIM_ASK_DIR): nobody new gets in before the host says so. usage (in server/):
//   npm run build && node test/ask_test.js
const WebSocket = require("ws");
const fs = require("fs");
const os = require("os");
const path = require("path");
const { spawn } = require("child_process");
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "bimba-ask-test-"));
const server = spawn(process.execPath, [path.join(__dirname, "..", "dist", "server.js")], {
  env: { ...process.env, PORT: "8092", FLIM_PUBLIC: "", FLIM_PASSWORD: "hk", FLIM_OWNER_KEY: "", FLIM_ASK_DIR: dir },
  stdio: "ignore",
});
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const ok = (c, what) => { console.log(`${c ? "PASS" : "FAIL"}  ${what}`); if (!c) failed++; };

async function client(msg) {
  const ws = new WebSocket("ws://127.0.0.1:8092");
  const c = { ws, msgs: [] };
  ws.on("message", (m) => c.msgs.push(JSON.parse(m.toString())));
  await new Promise((r) => ws.on("open", r));
  ws.send(JSON.stringify(msg));
  await sleep(600);
  c.got = (t) => c.msgs.find((m) => m.t === t);
  return c;
}
const join = (id) => client({ t: "join", session: "01", password: "pw", user: { id, name: id } });
const asks = () => fs.readdirSync(dir).filter((f) => f.endsWith(".ask"));
const answer = async (what) => {
  const ask = asks()[0];
  fs.writeFileSync(path.join(dir, ask.replace(/ask$/, what)), "");
  await sleep(700);
};

(async () => {
  await sleep(1000);
  const host = await client({ t: "host", password: "pw", owner: "hk", user: { id: "host", name: "host" } });
  ok(host.got("welcome") && !asks().length, "the host is not asked about");

  const mazei = await join("mazei");
  ok(!mazei.got("welcome") && asks().length === 1 && fs.readFileSync(path.join(dir, asks()[0]), "utf8") === "mazei", "a friend waits, by name");
  await answer("yes");
  ok(mazei.got("welcome") && !fs.readdirSync(dir).length, "yes: in, and the question is cleared");

  const kube = await join("kube");
  await answer("no");
  ok(!kube.got("welcome") && kube.got("error")?.code === "declined", "no: told and not let in");
  const again = await join("kube");
  ok(again.got("error")?.code === "declined" && !asks().length, "turned away: no second popup");

  mazei.ws.close();
  await sleep(300);
  const back = await join("mazei");
  ok(back.got("welcome") && !asks().length, "let in once: back without a popup");

  const gone = await join("gone");
  gone.ws.close();
  await sleep(700);
  ok(!fs.readdirSync(dir).length, "leaving while waiting clears the question");

  server.kill();
  fs.rmSync(dir, { recursive: true, force: true });
  process.exit(failed ? 1 : 0);
})();
