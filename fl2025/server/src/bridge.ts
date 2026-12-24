// An FL 2026 friend in this session. Its app (Pulp, client/) is a fork of flim, so the ops are nearly the same:
// this is what differs. Layouts: client/dev/FL2026-internals.md and each engine's CLIP_SIZE / PATOP_SLOT.
import { Op } from "./protocol";

const CLIP_25 = 0x50, CLIP_26 = 0x58;          // a playlist clip record
const SLOTS_25 = 10;                           // effect slots per mixer track (FL 2026: 25)
const PATOP_25 = [0xd8, 0xe0, 0xe8, 0xf0, 0xf8, 0x100];    // pattern menu actions, same order in both
const PATOP_26 = [0xe8, 0xf8, 0x108, 0x110, 0x118, 0x120];
const FL26_ONLY = /^(alive|saving|hello|sync\.opts|digest|sel|view|solo|mix\.struct|fx\.struct|shared\.|arr\.)/;

function resizeClips(data: unknown, from: number, to: number): string {
  const src = Buffer.from(String(data ?? ""), "base64");
  const n = Math.floor(src.length / from);
  const out = Buffer.alloc(n * to);
  for (let i = 0; i < n; i++) {
    const r = out.subarray(i * to, (i + 1) * to);
    src.copy(r, 0, i * from, i * from + Math.min(from, to));
    // +0x4c is 0 in every FL 2025 clip of the example projects and -1 in every FL 2026 one
    const mark = r.readUInt32LE(0x4c);
    if (to > from && mark === 0) r.writeUInt32LE(0xffffffff, 0x4c);
    if (to < from && mark === 0xffffffff) r.writeUInt32LE(0, 0x4c);
  }
  return out.toString("base64");
}

interface Event { id: number; extended: boolean; at: number; data: number; end: number }

// The events of an FLP image (project or plugin preset); null if it isn't one. FL 2026 adds id byte 172: an
// escape to a 32-bit id (client/engine/pulp_engine.c, flp_walk).
function events(d: Buffer): { start: number; list: Event[] } | null {
  if (d.length < 22 || d.toString("latin1", 0, 4) !== "FLhd") return null;
  const head = 8 + d.readUInt32LE(4);
  if (head + 8 > d.length || d.toString("latin1", head, head + 4) !== "FLdt") return null;
  const list: Event[] = [];
  let o = head + 8;
  while (o < d.length) {
    const at = o;
    let id = d[o++], extended = false, len = 0;
    if (id === 172) {
      if (o + 4 > d.length) return null;
      id = d.readUInt32LE(o);
      o += 4;
      extended = true;
    }
    const size = id < 0x100 ? id >>> 6 : id >>> 30;
    if (id === 54 && d.toString("latin1", o, o + 4) === "F\0L\0") {   // FL 2025's version string, UTF-16Z
      while (o + len + 1 < d.length && (d[o + len] | d[o + len + 1])) len += 2;
      len += 2;
    } else if (size < 3) len = 1 << size;
    else {
      let b = 0x80;
      for (let shift = 0; b & 0x80; shift += 7) {
        if (o >= d.length || shift > 28) return null;
        b = d[o++];
        len += (b & 0x7f) * 2 ** shift;
      }
    }
    if (o + len > d.length) return null;
    list.push({ id, extended, at, data: o, end: o + len });
    o += len;
  }
  return { start: head + 8, list };
}

// The FL version a project was saved with, e.g. "25.2.3.5171" ("" if it doesn't say).
export function flVersion(b64: unknown): string {
  const d = Buffer.from(String(b64 ?? ""), "base64");
  const e = events(d)?.list.find((x) => x.id === 199 && !x.extended);
  return e ? d.toString("latin1", e.data, e.end).replace(/\0.*$/, "") : "";
}

// A preset from FL 2026 for the host's FL: without the events only FL 2026 can read, and with the host's
// version on it (FL asks "created using a more recent version" otherwise, and that can crash it).
function forHost(b64: unknown, version: string): string {
  const d = Buffer.from(String(b64 ?? ""), "base64");
  const ev = events(d);
  if (!ev) return String(b64 ?? "");
  const parts: Buffer[] = [];
  for (const e of ev.list) {
    if (e.extended) continue;
    if (e.id === 199 && version) {
      const v = Buffer.from(version + "\0", "latin1");
      parts.push(Buffer.from([199, v.length]), v);
    } else if (e.id === 159 && version && e.end - e.data === 4) {
      const build = Buffer.alloc(5);
      build[0] = 159;
      build.writeUInt32LE(Number(version.split(".")[3]) || 0, 1);
      parts.push(build);
    } else parts.push(d.subarray(e.at, e.end));
  }
  const body = Buffer.concat(parts);
  const head = Buffer.from(d.subarray(0, ev.start));
  head.writeUInt32LE(body.length, ev.start - 4);
  return Buffer.concat([head, body]).toString("base64");
}

// An op from the FL 2026 friend, as the host's FL takes it (null: nothing for it to do).
export function fromFl26(op: Op, hostVersion: string): Op | null {
  const kind = String(op.kind);
  if (FL26_ONLY.test(kind)) return null;
  if (typeof op.slot === "number" && op.slot >= SLOTS_25) return null;     // an effect slot FL 2025 doesn't have
  switch (kind) {
    case "notes.set": {                        // one channel's notes: "ch" there, a "part" here
      if (typeof op.ch !== "number" || op.ch < 0) return op;
      const { ch, ...rest } = op;
      return { ...rest, kind: "notes.part", grp: ch };
    }
    case "clips.set": {
      const data = resizeClips(op.data, CLIP_26, CLIP_25);
      if (typeof op.trk !== "number" || op.trk < 0) return { ...op, data };
      const { trk, ...rest } = op;             // one playlist track
      return { ...rest, kind: "clips.part", grp: trk, data };
    }
    case "pat.op": {
      const i = PATOP_26.indexOf(Number(op.s));
      return i < 0 ? null : { ...op, s: PATOP_25[i] };
    }
    case "param.set": {                        // mixer knob ids carry the effect slot
      const id = Number(op.id) >>> 0;
      return id >= 0x70000000 && (((id - 0x70000000) >>> 16) & 63) >= SLOTS_25 ? null : op;
    }
    case "plug.state":
    case "chan.add":
      return { ...op, data: forHost(op.data, hostVersion) };
    default:
      return op;
  }
}

// An op from the FL 2025 side, as the FL 2026 friend takes it. Its parser wants "ch" / "trk" before "data".
export function toFl26(op: Op): Op {
  switch (op.kind) {
    case "notes.part":
      return { kind: "notes.set", key: op.key, pat: op.pat, ch: op.grp, data: op.data };
    case "clips.part":
      return { kind: "clips.set", key: op.key, arr: op.arr, trk: op.grp, data: resizeClips(op.data, CLIP_25, CLIP_26) };
    case "clips.set":
      return { ...op, data: resizeClips(op.data, CLIP_25, CLIP_26) };
    case "pat.op": {
      const i = PATOP_25.indexOf(Number(op.s));
      return i < 0 ? op : { ...op, s: PATOP_26[i] };
    }
    default:
      return op;
  }
}
