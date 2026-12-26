// The demo on the page: a mock of the app's windows (fl2025/client/launcher/ui.cpp). No network, nothing stored.
'use strict';
const $ = s => document.querySelector(s), $$ = s => [...document.querySelectorAll(s)];
const root = document.documentElement, win = $('#win');

function el(tag, props = {}, ...kids) {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...kids);
  return e;
}
function icon(id) {
  const s = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  s.append(document.createElementNS('http://www.w3.org/2000/svg', 'use'));
  s.firstChild.setAttribute('href', '#i-' + id);
  return s;
}
const tint = (e, c) => (e.style.setProperty('--c', c), e);
const face = p => tint(el('i', { className: 'face' }, [...p.name][0]), p.color);
const pick = a => a[Math.floor(Math.random() * a.length)];
const status = t => { $('#status').textContent = t; };

const me = { name: 'rio', color: '#b679ff' };
const nova = { name: 'nova', color: '#34d8c4' }, kai = { name: 'kai', color: '#ff6fb5' }, juno = { name: 'juno', color: '#ffb347' };
let saved = [nova, kai], invited = false, discord = true, autojoin = false;

const FL = [
  { year: 2025, ver: '25.2.5', plays: 'plays with 2025 and 2024. The older FL hosts.' },
  { year: 2026, ver: '26.2.3', plays: 'plays with 2026, and can join a 2025 or 2024 host (experimental). It has its own, simpler session window: this demo shows the 2024 / 2025 one.' },
  { year: 2024, ver: '24.2.2', plays: 'plays with 2025. The 2024 person hosts.' },
];
let fl = FL[0];

// ---- motion ----
const calm = matchMedia('(prefers-reduced-motion: reduce)');
let still = false;
function setStill(on) {
  still = on;
  root.classList.toggle('still', on);
  $('#still').setAttribute('aria-pressed', on);
  if (on) rings(0);
}
$('#still').onclick = () => { setStill(!still); if (!still) requestAnimationFrame(rings); };
calm.onchange = () => { setStill(calm.matches); if (!still) requestAnimationFrame(rings); };

// The ring of bars round the mascot, as Win::mascot() draws it.
function ring(cv, t) {
  const g = cv.getContext('2d'), size = cv.width, c = size / 2, rad = size / 3.2, bars = 72;
  const beat = t * 96 / 60, pulse = t ? Math.exp(-4 * (beat % 1)) : .4, hat = t ? Math.exp(-2.2 * (beat * 2 % 1)) : .5;
  g.clearRect(0, 0, size, size);
  g.lineCap = 'round';
  g.lineWidth = rad * .042;
  for (let i = 0; i < bars; i++) {
    const m = Math.min(i, bars - i), u = m / 36, a = Math.PI / 2 + i * 2 * Math.PI / bars;
    const low = Math.max(0, 1 - u * 2.2), high = Math.max(0, (u - .45) * 1.8), mid = Math.max(0, 1 - Math.abs(u - .45) * 4);
    const n = .5 + .5 * Math.sin(m * 1.9 + t * 2.3) * Math.cos(m * .73 - t * 1.7);
    const v = Math.min(1, .08 + .24 * n + (.35 + .65 * n) * (low * pulse + mid * pulse * .6 + high * hat * .7));
    const r0 = rad * 1.07, r1 = r0 + rad * .5 * v, k = Math.min(1, u + .2 * pulse);
    g.strokeStyle = `rgb(${162 + 93 * k} ${75 + 4 * k} ${255 - 71 * k})`;
    g.beginPath();
    g.moveTo(c + Math.cos(a) * r0, c + Math.sin(a) * r0);
    g.lineTo(c + Math.cos(a) * r1, c + Math.sin(a) * r1);
    g.stroke();
  }
  g.fillStyle = '#1b0d2e';
  g.strokeStyle = '#a24bff';
  g.lineWidth = 3;
  g.beginPath();
  g.arc(c, c, rad, 0, 7);
  g.fill();
  g.stroke();
}
const onScreen = new Set();
const watch = new IntersectionObserver(es => es.forEach(e => onScreen[e.isIntersecting ? 'add' : 'delete'](e.target)));
[...$$('[data-ring]'), win].forEach(e => watch.observe(e));
let frame = 0;
function rings(ms) {
  cancelAnimationFrame(frame);                        // one loop, however often it is started
  $$('[data-ring]').forEach(c => { if (still || onScreen.has(c)) ring(c, ms / 1000); });
  if (!still) frame = requestAnimationFrame(rings);
}

// ---- views and message boxes ----
function show(view) {
  const inside = win.contains(document.activeElement) || $('#project').contains(document.activeElement);
  closeAsk();
  $$('[data-view]').forEach(v => { v.hidden = v.dataset.view !== view; });
  $$('[data-go]').forEach(b => b.setAttribute('aria-pressed', b.dataset.go === view));
  $('#project').hidden = view !== 'session';
  $('#stage').classList.toggle('live', view === 'session');
  $('#burst').hidden = true;
  if (inside) win.focus({ preventScroll: true });
}
let askBack = null;
function closeAsk() {
  $('#ask').hidden = true;
  $('#views').inert = false;
  if (askBack) askBack.focus({ preventScroll: true });
  askBack = null;
}
// buttons: [label, action, main?]. The last one is what Escape does.
function ask(text, ...buttons) {
  const inside = win.contains(document.activeElement);  // someone reading further down keeps their focus
  if (inside) askBack = document.activeElement;
  $('#asktext').textContent = text;
  $('#askbtns').replaceChildren(...buttons.map(([label, act, main]) =>
    el('button', { type: 'button', className: main ? 'btn main' : 'btn', onclick() { closeAsk(); if (act) act(); } }, label)));
  $('#ask').hidden = false;
  $('#views').inert = true;
  if (inside) $('#askbtns').firstChild.focus({ preventScroll: true });
}
$('#ask').onkeydown = e => { if (e.key === 'Escape') $('#askbtns').lastChild.click(); };

// ---- start screen ----
FL.forEach((f, i) => $('#fl').append(el('label', {},
  el('input', { type: 'radio', name: 'fl', checked: !i, onchange() { fl = f; status(`FL Studio ${f.year} ${f.plays}`); } }),
  `FL Studio ${f.year}  (${f.ver})`)));

function card(cls, mark, title, sub, act, color) {
  const c = el('button', { type: 'button', className: 'card ' + cls, onclick: act },
    typeof mark === 'string' ? el('i', {}, icon(mark)) : face(mark), el('span', {}, el('b', {}, title), el('small', {}, sub)));
  if (cls.includes('big')) c.append(icon('go'));
  return color ? tint(c, color) : c;
}
function start() {
  leave();
  $('[data-me]').textContent = me.name;
  $('#cards').replaceChildren(
    card('wide big first', 'host', 'Host a session', 'Copies your invite: send it to someone once', () => host('midnight run v3.flp')),
    invited ? card('wide big', 'link', 'Add juno and join', 'Invite copied. They see a log of what you do', () => { invited = false; saved.push(juno); join(juno); }, '#ff4fb8')
            : card('wide big', 'link', 'Join with an invite', 'Copy the invite they sent you, then click here', noInvite, '#ff4fb8'),
    ...(saved.length ? [el('p', { className: 'cap' }, 'SAVED PEOPLE')] : []),
    ...saved.map(p => card(saved.length % 2 && p === saved.at(-1) ? 'wide' : '', p, 'Join ' + p.name, 'They see a log of what you do', () => join(p), p.color)),
    card('wide', 'recover', 'Recover after a crash', 'Hosts and opens your newest automatic backup', () => host('recovered.flp'), '#ffb347'),
    card('', 'open', 'Just open FL', 'Use the buttons in its toolbar', () => ask('The real app now opens FL Studio without a session. You can still host or join from the buttons in its toolbar.', ['OK', null, true])),
    card('', 'setup', 'Settings', 'Name, Discord, FL folder', () => GO.setup()),
    card('wide', 'report', 'Send a problem report', 'Sends the logs now, or turns automatic logs on or off', () => ask('The real app can send its logs to the developer from here. Nothing is sent from this demo.', ['OK', null, true])));
  show('start');
}
function noInvite() {
  if (saved.includes(juno)) return ask('Copy the whole invite someone sent you first, then click here.\n\nIn this demo, juno is already saved: click Join juno.', ['OK', null, true]);
  ask('Copy the whole invite someone sent you first, then click here.\n\nFor this demo, juno sent you one:\nbimba-demo-invite-not-real',
    ['Copy juno’s invite', () => { invited = true; start(); status('The app noticed the invite: the second button now says “Add juno and join”.'); }, true], ['Cancel']);
}
$('#ver').onclick = e => {
  const b = e.currentTarget;
  if (!b.classList.contains('old')) return status('Green: this is the current version.');
  b.textContent = 'Updating…';
  status('The version button updates the app. Then it restarts by itself.');
  setTimeout(() => { b.className = 'ver'; b.textContent = 'demo build'; status('Updated: the button is green again.'); }, 1600);
};

// ---- settings ----
let draft = [], armed = false;
const say = (t, c = '#ffb347') => { $('#say').textContent = t; $('#say').style.color = c; };
function setup() {
  leave();
  draft = [...saved];
  armed = false;
  say('');
  $('#dir').value = `C:\\Program Files\\Image-Line\\FL Studio ${fl.year}`;
  $('#found').textContent = `✓ FL Studio ${fl.ver}`;
  $('#name').value = me.name;
  $('#discord').checked = discord;
  $('#auto').checked = autojoin;
  $('#newinvite').textContent = 'New invite';
  autoText();
  people();
  show('setup');
}
const autoText = () => { $('#autotext').textContent = $('#auto').checked ? 'Anyone with your invite joins straight away.' : 'You get a popup when someone wants to join.'; };
$('#auto').onchange = autoText;
function people() {
  $('#saved').replaceChildren(...draft.length ? draft.map(p => {
    const x = el('button', { type: 'button', ariaLabel: `Remove ${p.name}`, onclick() { draft = draft.filter(q => q !== p); people(); say(`${p.name} is off your list.`, '#b3a3ca'); win.focus({ preventScroll: true }); } }, icon('x'));
    return tint(el('div', {}, face(p), p.name, x), p.color);
  }) : ['Nobody yet. Join someone once and they show up here.']);
}
$('#browse').onclick = () => say('The real app lets you pick the folder here.', '#b3a3ca');
$('#newinvite').onclick = e => {
  armed = !armed;
  e.currentTarget.textContent = armed ? 'Yes, replace it' : 'New invite';
  if (armed) say("The old invite stops working: anyone who has it can't join you any more. Press again to do it.");
  else say('New invite made. Share it next time you host.', '#3ddc97');
};
$('#cancel').onclick = start;
$('#setup').onsubmit = e => {
  e.preventDefault();
  const name = $('#name').value.replace(/[^\p{L}\p{N} ._-]/gu, '').trim();
  if (!/[\p{L}\p{N}]/u.test(name)) { say('Enter a username with at least one letter or digit.', '#ff8a98'); $('#name').focus(); return; }
  me.name = name;
  saved = draft;
  discord = $('#discord').checked;
  autojoin = $('#auto').checked;
  start();
  status('Saved.');
};

// ---- the simplified project ----
const pads = {};
function grid(id, rows, on, labels) {
  const box = $('#' + id);
  const all = pads[id] = [];
  rows.forEach(([name, color], r) => {
    box.append(el('span', {}, name));
    for (let s = 0; s < 8; s++) {
      const b = tint(el('button', { type: 'button', className: s >> 2 ? 'alt' : '', tabIndex: all.length ? -1 : 0, ariaLabel: `${name}, ${labels} ${s + 1}` }), color);
      b.dataset.row = name;
      b.setAttribute('aria-pressed', on[r].includes(s));
      b.onclick = () => { flip(b); mine(id === 'pattern' ? 'edited notes in pattern 3' : 'edited the playlist'); };
      all.push(b);
      box.append(b);
    }
  });
  // one Tab stop per grid, arrows inside
  box.onkeydown = e => {
    const i = all.indexOf(e.target), d = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -8, ArrowDown: 8 }[e.key];
    if (i < 0 || !d) return;
    e.preventDefault();
    const to = all[i + d];
    if (to) to.focus();
  };
  box.addEventListener('focusin', e => { if (all.includes(e.target)) all.forEach(b => { b.tabIndex = b === e.target ? 0 : -1; }); });
}
grid('pattern', [['Kick', '#b04dff'], ['Clap', '#ff4fb8'], ['Hats', '#4fd8ff'], ['808', '#ffa640']], [[0, 3], [4], [0, 2, 4, 6], [3, 7]], 'step');
grid('playlist', [['Drums', '#b04dff'], ['Bass', '#ffa640'], ['Keys', '#4fd8ff']], [[0, 1, 2, 3], [2, 3], []], 'bar');
function flip(b) {
  b.setAttribute('aria-pressed', b.getAttribute('aria-pressed') !== 'true');
  b.classList.remove('hit');
  void b.offsetWidth;                                 // restarts the animation
  b.classList.add('hit');
}

// ---- the session window ----
const HITS = [0x0489, 0x1010, 0xf555, 0x4908], ROWS = ['#b04dff', '#ff4fb8', '#4fd8ff', '#ffa640'];   // struct Beat
const cells = HITS.flatMap((bits, r) => Array.from({ length: 16 }, (_, s) =>
  tint(el('i', { className: (bits >> s & 1 ? 'hit' : '') + (s >> 2 & 1 ? ' alt' : '') }), ROWS[r])));
$('#seq').append(...cells);
let step = 0;
setInterval(() => {
  if (still || !ses || !ses.live || document.hidden || !onScreen.has(win)) return;
  step = (step + 1) % 16;
  cells.forEach((c, i) => c.classList.toggle('cur', i % 16 === step));
  $$('#dots b').forEach((d, i) => d.classList.toggle('on', i === step >> 2));
  pads.pattern.forEach((b, i) => b.classList.toggle('play', i % 8 === step >> 1));
}, 60000 / 140 / 4);

let ses = null, timers = [];
const later = (ms, f) => timers.push(setTimeout(f, ms));
function leave() {
  timers.forEach(clearTimeout);
  timers = [];
  ses = null;
}
function open(project, head, isHost) {
  leave();
  ses = { project, head, isHost, live: false, at: Date.now(), reactions: 0, who: [] };
  $('#feed').replaceChildren();
  $('#cursors').replaceChildren();
  $('#copy').hidden = !isHost;
  $('#moment').className = 'btn main';
  $('#moment').lastChild.textContent = 'Save this moment';
  enter(me);
  draw();
  show('session');
}
function draw() {
  $('#proj').textContent = ses.live ? ses.project : 'Starting FL Studio...';
  $('#head').textContent = ses.head;
  $('#state').textContent = ses.live ? 'LIVE' : 'STARTING';
  $('#state').classList.toggle('wait', !ses.live);
  $('#bpm').textContent = ses.live ? '140' : '--';
  $$('#bar button').forEach(b => { b.disabled = !ses.live; });
  $$('.pads button').forEach(b => { b.disabled = !ses.live; });
  const list = ses.who.map(w => w.card);
  if (list.length < 2) list.push(el('div', { className: 'ghost' }, el('b', {}, ses.live ? 'Waiting for others' : 'Getting the studio ready'), el('br'), ses.live ? 'Send them the invite link' : 'Everyone shows up here'));
  $('#crew').replaceChildren(...list);
}
function go(f) {                                      // FL is open
  later(1500, () => { ses.live = true; draw(); f(); });
}
function enter(p) {
  const doing = el('small', {}, p === me ? 'Making moves' : 'In the project'), num = el('strong', {}, '0');
  const card = tint(el('div', { className: 'who' }, face(p), el('div', {}, el('b', {}, p.name, ...p === me ? [el('u', {}, 'you')] : []), doing), num), p.color);
  const w = { p, card, doing, num, count: 0 };
  if (p !== me) {
    w.cursor = tint(el('div', { className: 'cursor' }, el('span', {}, p.name)), p.color);
    w.cursor.style.translate = `${ses.who.length * 100}px 20px`;
    $('#cursors').append(w.cursor);
  }
  ses.who.push(w);
}
function log(p, text, color) {
  const now = new Date().toTimeString().slice(0, 5);
  $('#feed').prepend(tint(el('li', {}, el('span', {}, el('b', {}, p.name), text), el('time', {}, now)), color || p.color));
  if ($('#feed').children.length > 60) $('#feed').lastChild.remove();
}
function changed(w, text, doing) {
  w.num.textContent = '🔥 ' + ++w.count;
  w.doing.textContent = doing || text;
  w.card.classList.add('hot');
  later(700, () => w.card.classList.remove('hot'));
  log(w.p, text);
}
let quiet = 0;
function mine(text) {                                 // clicks close together are one change
  const now = Date.now(), w = ses.who[0];
  if (now - quiet > 1500 || w.doing.textContent !== text) changed(w, text);
  quiet = now;
}
function arrive(p) {
  enter(p);
  draw();
  log(p, 'joined');
  status(`${p.name} joined. Watch their changes land in the project, or make your own.`);
}

function host(project) {
  open(project, 'Hosting. Your invite link is copied: a new person clicks it once.', true);
  status('In the real app your invite is on the clipboard now. Send it, and wait for someone to join.');
  go(() => {
    later(1400, () => knock(nova));
    later(9000, () => knock(kai));
    later(3000, work);
  });
}
function knock(p) {
  if (autojoin) return arrive(p);
  if (!$('#ask').hidden) return later(2000, () => knock(p));
  ask(`${p.name} wants to join your session.\n\nLet them in?`, ['Yes', () => arrive(p), true],
    ['No', () => { status(`${p.name} was not let in. They ask again in a moment.`); later(7000, () => knock(p)); }]);
  status(`${p.name} wants to join. You decide who gets in.`);
}
function join(p) {
  open('midnight run v3.flp', `Joined ${p.name}.`, false);
  status(`You are in ${p.name}'s project now. They see a log of what you change.`);
  go(() => {
    log(me, "got the host's project");
    arrive(p);
    later(5000, () => arrive(p === kai ? nova : kai));
    later(1200, work);
  });
}
function live() {                                     // the shortcut above the window: everyone is already in
  open('midnight run v3.flp', 'Hosting. Your invite link is copied: a new person clicks it once.', true);
  ses.live = true;
  arrive(nova);
  arrive(kai);
  later(700, work);
}

const OTHER = [
  ['changed Demo Synth on channel 4', 'Demo Synth'], ['added Demo Reverb on mixer track 7 slot 2', 'Mixer - Insert 7'],
  ['moved 3 channels in the rack', 'Channel rack'], ['changed Demo EQ on mixer track 5 slot 1', 'Mixer - Insert 5'],
];
let turn = 0;
function work() {                                     // one change from someone else, then the next
  later(1500 + Math.random() * 1300, work);
  const others = ses.who.slice(1);
  if (!others.length || !$('#ask').hidden || document.hidden || !onScreen.has($('#win'))) return;
  const w = pick(others);
  turn++;
  if (turn === 9) return react(Math.floor(Math.random() * 3), w.p);
  if (turn % 4 === 3) return changed(w, ...pick(OTHER));
  const id = turn % 4 === 1 ? 'playlist' : 'pattern', b = pick(pads[id]);
  const at = b.getBoundingClientRect(), box = $('#project').getBoundingClientRect();
  w.cursor.style.translate = `${at.left - box.left + at.width / 2}px ${at.top - box.top + at.height / 2}px`;
  later(still ? 0 : 560, () => {
    flip(b);
    if (id === 'pattern') changed(w, 'edited notes in pattern 3', 'Piano roll - ' + b.dataset.row);
    else changed(w, 'edited the playlist', 'Playlist');
  });
}

const REACT = [['🔥', '#ff7a2f', "says it's fire", "say it's fire"], ['💯', '#ff3b5c', 'keeps it 100', 'keep it 100'],
               ['', '#b04dff', 'says run it back', 'say run it back'], ['💀', '#c9d3e6', 'is dead', 'are dead']];
let burstEnd = 0;
function react(kind, p) {
  const [emoji, color, they, you] = REACT[kind], own = p === me, len = own ? 1100 : 2600;
  const b = tint($('#burst'), color);
  ses.reactions++;
  b.className = own ? 'mine' : '';
  b.style.setProperty('--len', len + 'ms');
  b.replaceChildren(el('span', { className: 'e' }, emoji || icon('back')), el('b', {}, own ? 'You' : p.name), el('em', {}, own ? you : they));
  b.hidden = true;
  void b.offsetWidth;
  b.hidden = false;
  clearTimeout(burstEnd);
  burstEnd = setTimeout(() => { b.hidden = true; }, len);
  if (!own) status(`${p.name} ${they}.`);
}
function myReaction(kind) {
  if (!ses || !ses.live) return;
  react(kind, me);
  const others = ses.who.slice(1);
  if (others.length && !ses.answer) {                 // someone answers, once in a while
    ses.answer = true;
    later(1900, () => react(pick([0, 1, 2]), pick(others).p));
    later(12000, () => { ses.answer = false; });
  }
}
$$('[data-react]').forEach(b => { b.onclick = () => myReaction(+b.dataset.react); });
$('#session').onkeydown = e => { if (/^[1-4]$/.test(e.key) && !e.repeat && !e.ctrlKey && !e.altKey && !e.metaKey) myReaction(e.key - 1); };

$('#moment').onclick = e => {
  const b = e.currentTarget, text = b.lastChild;
  if (b.dataset.busy) return;
  b.dataset.busy = 1;
  text.textContent = 'Saving...';
  setTimeout(() => {
    text.textContent = 'Moment saved';
    b.classList.add('good');
    if (ses) log(me, 'saved this moment');
    status('In the real app everyone keeps a dated copy of the project, in Documents\\bimba\\moments.');
  }, 700);
  setTimeout(() => { text.textContent = 'Save this moment'; b.classList.remove('good'); delete b.dataset.busy; }, 2700);
};
$('#copy').onclick = e => {
  const t = e.currentTarget.lastChild;
  t.textContent = 'Copied';
  setTimeout(() => { t.textContent = 'Copy invite link'; }, 2000);
  status('Demo only: nothing was put on your clipboard.');
};
$('#folder').onclick = () => status('The real app opens Documents\\bimba, with your saved moments and session logs.');

// ---- after the session ----
$('#closefl').onclick = () => {
  const s = ses, total = s.who.reduce((n, w) => n + w.count, 0);
  if (s.who.length < 2 || total < 5) {                // as recap_worth()
    start();
    return status('FL closed. After a longer session with others you get a “Session Wrapped” card here.');
  }
  leave();
  const rank = [...s.who].sort((a, b) => b.count - a.count), rows = s.isHost ? rank : [s.who[0]];
  const minutes = Math.max(2, Math.round((Date.now() - s.at) / 60000));
  $('#total').textContent = s.isHost ? total : s.who[0].count;
  $('#cooked').textContent = s.isHost ? 'changes cooked together' : 'changes you cooked';
  $('#wrapsub').textContent = `${s.project}  ·  ${minutes} min` + (s.reactions ? `  ·  ${s.reactions} reaction${s.reactions > 1 ? 's' : ''}` : '');
  $('#rank').replaceChildren(...rows.map((w, i) => tint(el('div', { className: 'who' }, face(w.p),
    el('div', {}, el('b', {}, w.p.name, ...i || !s.isHost ? [] : [el('u', {}, 'MVP')]), el('progress', { max: Math.max(1, rank[0].count), value: w.count, ariaLabel: 'Changes' })),
    el('strong', {}, String(w.count))), w.p.color)));
  show('wrap');
  status('FL closed, so the session is over. This card sums it up.');
};
$('#done').onclick = start;
const HINT = 'Start with “Host a session”, or join with an invite.';
const GO = {
  start() { start(); status(HINT); },
  setup() { setup(); status('What you save here is used by the demo until you reload the page.'); },
  session: live,
};
$('#winclose').onclick = GO.start;
$$('[data-go]').forEach(b => { b.onclick = GO[b.dataset.go]; });

start();
setStill(calm.matches);
if (!still) requestAnimationFrame(rings);
