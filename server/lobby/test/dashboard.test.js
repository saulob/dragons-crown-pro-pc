import assert from 'node:assert/strict';
import { test } from 'node:test';

import { ADMIN_CSS, ADMIN_HTML, ADMIN_JS } from '../src/admin_page.js';
import { MIN_SAMPLE, readSummaryQuery } from '../src/device_diagnostics.js';
import { metricsDay } from '../src/metrics.js';
import { ROOM, makeLobby } from './harness.js';

const DAY_MS = 24 * 3600 * 1000;

class Node {
  constructor(tag) {
    this.tag = tag;
    this.children = [];
    this.attrs = {};
    this.listeners = {};
    this.style = {};
    this.className = '';
    this.hidden = false;
    this.value = '';
    this.offsetWidth = 50;
    this.offsetHeight = 20;
    this.ownText = '';
  }

  get firstChild() { return this.children[0] ?? null; }

  get textContent() { return this.ownText + this.children.map((c) => c.textContent).join(''); }

  set textContent(text) {
    this.children = [];
    this.ownText = String(text);
  }

  appendChild(child) {
    this.children.push(child);
    return child;
  }

  removeChild(child) {
    this.children = this.children.filter((c) => c !== child);
    return child;
  }

  setAttribute(name, value) { this.attrs[name] = String(value); }

  getAttribute(name) { return this.attrs[name] ?? null; }

  addEventListener(type, fn) { (this.listeners[type] ??= []).push(fn); }

  fire(type, event = { clientX: 10, clientY: 10 }) { for (const fn of this.listeners[type] ?? []) fn(event); }

  getBoundingClientRect() { return { left: 0, top: 0, right: 900, bottom: 200, width: 900, height: 200 }; }

  focus() {}

  find(predicate, found = []) {
    for (const child of this.children) {
      if (predicate(child)) found.push(child);
      child.find(predicate, found);
    }
    return found;
  }

  hasClass(name) { return (this.attrs.class ?? this.className).split(' ').includes(name); }
}

function cardsOf(html) {
  return [...html.matchAll(/<div class="card"[^>]*data-help="([^"]*)"/g)].map((m) => {
    const card = new Node('div');
    card.setAttribute('data-help', m[1]);
    return card;
  });
}

async function dashboard(env, days) {
  const ids = new Map();
  const get = (id) => {
    if (!ids.has(id)) ids.set(id, new Node('div'));
    return ids.get(id);
  };
  const cards = cardsOf(ADMIN_HTML);
  const document = {
    hidden: false,
    getElementById: get,
    createElement: (tag) => new Node(tag),
    createElementNS: (ns, tag) => new Node(tag),
    createTextNode: (text) => Object.assign(new Node('#text'), { ownText: text }),
    querySelectorAll: () => cards,
    addEventListener() {},
  };
  get('range').value = String(days);
  get('tip').hidden = true;
  const fetch = async (path) => ({
    ok: true,
    status: 200,
    json: async () => (path.startsWith('/admin/api/incidents') ? env.lobby.incidentList()
      : path.startsWith('/admin/api/summary') ? env.lobby.metricsSummary()
      : path.startsWith('/admin/api/android') ? env.lobby.androidSummary(readSummaryQuery(new URL(path, 'https://x').searchParams))
      : env.lobby.metricsHistory(Number(new URL(path, 'https://x').searchParams.get('days')))),
  });
  const storage = { getItem: () => 'token', setItem() {}, removeItem() {} };
  new Function('document', 'window', 'fetch', 'sessionStorage', 'setInterval', 'clearInterval', ADMIN_JS)(
    document, { innerWidth: 1200, innerHeight: 800 }, fetch, storage, () => 0, () => {});
  for (let i = 0; i < 10; i++) await new Promise((resolve) => setImmediate(resolve));
  return { ids, get, cards, tip: get('tip') };
}

const dayAgo = (env, n) => metricsDay(env.clock.now - n * DAY_MS);

function putDay(env, n, columns) {
  const names = Object.keys(columns);
  env.host.sql.run(`INSERT INTO metrics_daily (day, ${names.join(', ')}) VALUES (?, ${names.map(() => '?').join(', ')})`,
    dayAgo(env, n), ...Object.values(columns));
}

const everyText = (page) => [...page.ids.values()].map((n) => n.textContent).join('\n');
const tipLines = (page) => page.tip.children.map((c) => c.textContent);
const valueLabels = (page, id) => page.get(id).find((n) => n.hasClass('value-label')).map((n) => n.textContent);
const hits = (page, id) => page.get(id).find((n) => n.hasClass('hit'));

test('zero distributions show No data yet: no NaN, Infinity, percentages or bars', async () => {
  const env = makeLobby();
  const page = await dashboard(env, 30);
  for (const id of ['d-occupancy', 'd-lifetime']) {
    const box = page.get(id);
    assert.ok(box.textContent.includes('No data yet'), id);
    assert.ok(!box.textContent.includes('%'), id);
    assert.equal(box.find((n) => n.hasClass('fill')).length, 0, id);
    assert.equal(box.find((n) => n.hasClass('row')).length, 0, id);
  }
  assert.ok(page.get('activity-note').textContent.startsWith('Room lifecycle statistics begin as rooms end.'));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('a distribution with data shows counts, percentages and no bar for zero values', async () => {
  const env = makeLobby();
  putDay(env, 0, { rooms_closed: 20, rooms_with_guest: 15, party_total: 35 });
  const day = dayAgo(env, 0);
  env.host.sql.run(`INSERT INTO metrics_daily_dimensions VALUES (?, 'occupancy', '1', 5)`, day);
  env.host.sql.run(`INSERT INTO metrics_daily_dimensions VALUES (?, 'occupancy', '2', 15)`, day);
  const page = await dashboard(env, 30);
  const rows = page.get('d-occupancy').find((n) => n.hasClass('row'));
  const counts = rows.map((r) => r.find((n) => n.hasClass('count'))[0].textContent);
  assert.deepEqual(counts, ['5 · 25%', '15 · 75%', '0 · 0%', '0 · 0%']);
  const widths = rows.map((r) => r.find((n) => n.hasClass('fill'))[0].style.width);
  assert.deepEqual(widths.map((w) => Math.round(parseFloat(w))), [33, 100, 0, 0]);
  assert.ok(page.get('d-lifetime').textContent.includes('No data yet'));
  assert.ok(page.get('activity-note').textContent.includes('rooms that ended (20)'));
  assert.ok(!/NaN|Infinity|undefined/.test(everyText(page)));
});

test('the period comparison names both exact ranges and labels the previous period', async () => {
  const env = makeLobby();
  putDay(env, 0, { sessions: 5, rooms_created: 0, room_joins: 15 });
  putDay(env, 40, { sessions: 0, rooms_created: 0, room_joins: 10 });
  const page = await dashboard(env, 30);
  const first = dayAgo(env, 29);
  const last = dayAgo(env, 0);
  assert.equal(page.get('compare-note').textContent, `${first} to ${last} compared with ${dayAgo(env, 59)} to ${dayAgo(env, 30)}.`);
  const table = page.get('compare');
  assert.deepEqual(table.find((n) => n.tag === 'th').map((n) => n.textContent), ['Metric', 'This period', 'Previous period', 'Change']);
  const row = (name) => table.find((n) => n.tag === 'tr' && n.children[0]?.textContent === name);
  const change = (name) => row(name)[0].children[3].textContent;
  assert.equal(change('Sessions'), 'new');
  assert.equal(change('Rooms created'), '-');
  assert.equal(change('Successful joins'), '+5 (+50%)');
  assert.ok(!/NaN|Infinity|undefined/.test(table.textContent));
});

test('overview cards carry their explanations and show them on hover and keyboard focus', async () => {
  const env = makeLobby();
  const page = await dashboard(env, 7);
  const helps = page.cards.map((c) => c.getAttribute('data-help'));
  assert.equal(helps.length, 7);
  assert.deepEqual(helps, [
    'Players connected to the online service right now, counted once per connected account',
    'Players currently occupying a seat in an online room',
    'Multiplayer rooms currently open',
    'Highest number of players online at the same time today',
    'Online sessions started today, with reconnects inside the existing 10-minute deduplication window not counted again',
    'Multiplayer rooms created today',
    'Successful room joins today, not unique players, and the same player can contribute more than one join',
  ]);
  assert.equal([...ADMIN_HTML.matchAll(/class="card" tabindex="0" data-help=/g)].length, 7);
  assert.ok(!/\son[a-z]+\s*=/i.test(ADMIN_HTML));
  assert.ok(ADMIN_HTML.includes('Joins today'));
  for (const [i, card] of page.cards.entries()) {
    assert.ok(card.listeners.mousemove && card.listeners.mouseleave && card.listeners.focus && card.listeners.blur);
    card.fire('mousemove');
    assert.equal(page.tip.hidden, false);
    assert.deepEqual(tipLines(page), [helps[i]]);
    card.fire('mouseleave');
    assert.equal(page.tip.hidden, true);
    card.fire('focus', {});
    assert.equal(page.tip.hidden, false);
    assert.deepEqual(tipLines(page), [helps[i]]);
    card.fire('blur', {});
    assert.equal(page.tip.hidden, true);
  }
});

const CHARTS = [['h-sessions', 'sessions', 'Sessions'], ['h-rooms', 'rooms_created', 'Rooms created'],
  ['h-joins', 'room_joins', 'Successful joins'], ['h-peak-online', 'peak_online', 'Peak online'],
  ['h-peak-rooms', 'peak_in_rooms', 'Peak in rooms']];

function seedDaily(env) {
  putDay(env, 0, { sessions: 1175, rooms_created: 805, room_joins: 415, peak_online: 18, peak_in_rooms: 10 });
  putDay(env, 2, { sessions: 3, rooms_created: 2, room_joins: 1, peak_online: 4, peak_in_rooms: 2 });
}

test('daily bars carry value labels for 7 and 30 days, none for zero bars', async () => {
  for (const days of [7, 30]) {
    const env = makeLobby();
    seedDaily(env);
    const page = await dashboard(env, days);
    assert.deepEqual(valueLabels(page, 'h-sessions'), ['3', '1,175'], `${days} days`);
    assert.deepEqual(valueLabels(page, 'h-peak-online'), ['4', '18'], `${days} days`);
    for (const [id] of CHARTS) assert.equal(valueLabels(page, id).length, 2, id);
    for (const [id] of CHARTS) assert.equal(hits(page, id).length, days, id);
  }
});

test('daily bars carry no value labels for 90 and 365 days, and keep their tooltips', async () => {
  for (const days of [90, 365]) {
    const env = makeLobby();
    seedDaily(env);
    const page = await dashboard(env, days);
    for (const [id] of CHARTS) {
      assert.deepEqual(valueLabels(page, id), [], `${id} ${days}`);
      assert.equal(hits(page, id).length, days, id);
    }
  }
});

test('daily chart tooltips show the metric name and value, never a DOM object', async () => {
  const env = makeLobby();
  seedDaily(env);
  const page = await dashboard(env, 30);
  const expected = { 'h-sessions': 'Sessions: 1,175', 'h-rooms': 'Rooms created: 805', 'h-joins': 'Successful joins: 415',
    'h-peak-online': 'Peak online: 18', 'h-peak-rooms': 'Peak in rooms: 10' };
  for (const [id] of CHARTS) {
    const slots = hits(page, id);
    slots.at(-1).fire('mousemove');
    const [date, metric] = tipLines(page);
    assert.ok(/^\d{1,2} [A-Z][a-z]{2}$/.test(date), date);
    assert.equal(metric, expected[id]);
    slots.at(0).fire('mousemove');
    assert.ok(/^[A-Za-z ]+: 0$/.test(tipLines(page)[1]));
    slots.at(0).fire('mouseleave');
    assert.equal(page.tip.hidden, true);
  }
  assert.ok(!/\[object/.test(everyText(page)) && !ADMIN_JS.includes('[object'));
});

function putDimensions(env, n, dimension, values) {
  for (const [value, count] of Object.entries(values)) {
    env.host.sql.run('INSERT INTO metrics_daily_dimensions VALUES (?, ?, ?, ?)', dayAgo(env, n), dimension, value, count);
  }
}

const rowsOf = (page, id) => page.get(id).find((n) => n.hasClass('row')).map((r) => ({
  name: r.find((n) => n.hasClass('name'))[0].textContent,
  count: r.find((n) => n.hasClass('count'))[0].textContent,
  width: r.find((n) => n.hasClass('fill'))[0].style.width,
}));

function seedParties(env) {
  putDimensions(env, 0, 'character', { Fighter: 30, Elf: 20, Wizard: 10, Sorceress: 40 });
  putDimensions(env, 1, 'character', { Fighter: 10 });
  putDimensions(env, 0, 'host_character', { Fighter: 3, Elf: 1 });
  putDimensions(env, 0, 'party_size', { 1: 5, 2: 10, 4: 5 });
  putDimensions(env, 0, 'party_composition', { 'Fighter+Elf': 6, 'Fighter+Fighter+Elf': 3, 'Amazon+Sorceress': 11 });
  putDimensions(env, 0, 'party_duplicate', { yes: 5, no: 15 });
}

test('with no party reports the section says No data yet: no NaN, Infinity, percentages, bars or cards', async () => {
  const env = makeLobby();
  const page = await dashboard(env, 30);
  assert.ok(ADMIN_HTML.includes('Characters &amp; parties'));
  assert.ok(page.get('party-note').textContent.startsWith('No data yet.'));
  assert.equal(page.get('party-cards').children.length, 0);
  for (const id of ['d-character', 'd-host', 'd-party-size', 'd-composition']) {
    const box = page.get(id);
    assert.ok(box.textContent.includes('No data yet'), id);
    assert.ok(!box.textContent.includes('%'), id);
    assert.equal(box.find((n) => n.hasClass('fill')).length, 0, id);
    assert.equal(box.find((n) => n.hasClass('row')).length, 0, id);
  }
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('the section explains that these are anonymous aggregate snapshots from compatible clients', () => {
  assert.match(ADMIN_HTML, /Anonymous aggregate party snapshots from compatible clients/);
  assert.match(ADMIN_HTML, /not that nobody played/);
});

test('class popularity shows every class with its count and share of appearances', async () => {
  const env = makeLobby();
  seedParties(env);
  const page = await dashboard(env, 30);
  const rows = rowsOf(page, 'd-character');
  assert.deepEqual(rows.map((r) => r.name), ['Fighter', 'Amazon', 'Dwarf', 'Elf', 'Wizard', 'Sorceress']);
  assert.deepEqual(rows.map((r) => r.count), ['40 · 36%', '0 · 0%', '0 · 0%', '20 · 18%', '10 · 9%', '40 · 36%']);
  assert.deepEqual(rows.map((r) => parseFloat(r.width)), [100, 0, 0, 50, 25, 100]);
  assert.ok(!/NaN|Infinity|undefined/.test(everyText(page)));
});

test('host classes, party sizes and the repeated-class figure render from their own counts', async () => {
  const env = makeLobby();
  seedParties(env);
  const page = await dashboard(env, 30);
  assert.deepEqual(rowsOf(page, 'd-host').map((r) => r.count), ['3 · 75%', '0 · 0%', '0 · 0%', '1 · 25%', '0 · 0%', '0 · 0%']);
  assert.deepEqual(rowsOf(page, 'd-party-size').map((r) => [r.name, r.count]),
    [['1 player', '5 · 25%'], ['2 players', '10 · 50%'], ['3 players', '0 · 0%'], ['4 players', '5 · 25%']]);
  const cards = page.get('party-cards').find((n) => n.hasClass('card')).map((c) => c.textContent);
  assert.deepEqual(cards, ['Parties reported20', 'Average party size2.25', 'With repeated classes5 · 25%']);
  assert.ok(page.get('party-note').textContent.startsWith('Last 30 days.'));
});

test('compositions are listed most common first, with the share of reported parties', async () => {
  const env = makeLobby();
  seedParties(env);
  const page = await dashboard(env, 30);
  assert.deepEqual(rowsOf(page, 'd-composition').map((r) => [r.name, r.count]),
    [['Amazon + Sorceress', '11 · 55%'], ['Fighter + Elf', '6 · 30%'], ['Fighter + Fighter + Elf', '3 · 15%']]);
});

test('only the top twelve compositions are listed and the rest are counted, never drawn', async () => {
  const env = makeLobby();
  putDimensions(env, 0, 'party_size', { 2: 21 });
  const values = {};
  const names = ['Fighter', 'Amazon', 'Dwarf', 'Elf', 'Sorceress', 'Wizard'];
  let n = 0;
  for (let i = 0; i < 6 && n < 15; i++) for (let j = i; j < 6 && n < 15; j++, n++) values[`${names[i]}+${names[j]}`] = 15 - n;
  putDimensions(env, 0, 'party_composition', values);
  const page = await dashboard(env, 30);
  const rows = rowsOf(page, 'd-composition');
  assert.equal(rows.length, 12);
  assert.ok(page.get('d-composition').textContent.includes('3 more not shown'));
  assert.ok(!/NaN|Infinity/.test(page.get('d-composition').textContent));
});

test('a range without reports names the first day anything was reported instead of showing zero use', async () => {
  const env = makeLobby();
  putDimensions(env, 40, 'party_size', { 2: 4 });
  putDimensions(env, 40, 'character', { Fighter: 4, Elf: 4 });
  const page = await dashboard(env, 7);
  const note = page.get('party-note').textContent;
  assert.ok(note.includes('No data yet in the last 7 days'));
  assert.ok(note.includes(dayAgo(env, 40)));
  assert.equal(page.get('party-cards').children.length, 0);
  assert.ok(page.get('d-character').textContent.includes('No data yet'));
  assert.ok(!/NaN|Infinity|undefined/.test(everyText(page)));
});

test('missing host figures leave that block empty without breaking the others', async () => {
  const env = makeLobby();
  putDimensions(env, 0, 'party_size', { 3: 2 });
  putDimensions(env, 0, 'character', { Wizard: 6 });
  putDimensions(env, 0, 'party_composition', { 'Wizard+Wizard+Wizard': 2 });
  putDimensions(env, 0, 'party_duplicate', { yes: 2 });
  const page = await dashboard(env, 30);
  assert.ok(page.get('d-host').textContent.includes('No data yet'));
  assert.deepEqual(rowsOf(page, 'd-character').find((r) => r.name === 'Wizard').count, '6 · 100%');
  const cards = page.get('party-cards').find((n) => n.hasClass('card')).map((c) => c.textContent);
  assert.deepEqual(cards, ['Parties reported2', 'Average party size3.00', 'With repeated classes2 · 100%']);
});

test('the dashboard reads only its metrics and report endpoints, the Android section and no extra request for parties', () => {
  assert.deepEqual([...ADMIN_JS.matchAll(/api\('([^']+)/g)].map((m) => m[1]).sort(), ['/admin/api/android?', '/admin/api/history?days=', '/admin/api/incidents', '/admin/api/incidents/', '/admin/api/summary']);
  assert.equal([...ADMIN_JS.matchAll(/fetch\(/g)].length, 1);
  assert.ok(!/innerHTML|eval\(|new Function/.test(ADMIN_JS));
});

const STORY_FIELDS = { online_protocol: 1, version: '1.2.0', platform: 'Windows', story_session: true };

function storyHost(env, name, step = 1) {
  const client = env.connect(`198.51.100.${(env.storyIps = (env.storyIps ?? 0) + 1)}`);
  assert.equal(client.hello({ ...STORY_FIELDS, name }).code, 'ok');
  const reply = client.call('room.create', { ...ROOM, ints: [...ROOM.ints, [0x7f01, step]] });
  assert.equal(reply.code, 'ok');
  return { client, room: reply.room };
}

test('the Early Story section shows live figures, totals, who played and who is playing now', async () => {
  const env = makeLobby();
  const empty = await dashboard(env, 30);
  assert.ok(empty.get('story-users-note').textContent.includes('No Early Story Online session has been recorded yet'));
  assert.deepEqual(empty.get('story-live').find((n) => n.hasClass('card')).map((c) => c.textContent),
    ['Early Story rooms0', 'Early Story parties0', 'Waiting for player0', 'Early Story players0']);

  const first = storyHost(env, 'HostA');
  const guest = env.connect('198.51.100.90');
  assert.equal(guest.hello({ ...STORY_FIELDS, name: 'GuestA' }).code, 'ok');
  assert.equal(guest.call('room.join', { room: first.room.id }).code, 'ok');
  storyHost(env, 'HostB');
  env.advance(5 * 60 * 1000);
  const page = await dashboard(env, 30);
  assert.deepEqual(page.get('story-live').find((n) => n.hasClass('card')).map((c) => c.textContent),
    ['Early Story rooms2', 'Early Story parties1', 'Waiting for player1', 'Early Story players3']);
  assert.deepEqual(page.get('story-totals').find((n) => n.hasClass('card')).map((c) => c.textContent),
    ['Parties created2', 'Guest joins1', 'Sessions3', 'Unique users3']);
  const table = page.get('story-users');
  const rows = table.find((n) => n.tag === 'tr').slice(1).map((tr) => tr.children.map((td) => td.textContent));
  assert.deepEqual(table.find((n) => n.tag === 'th').map((th) => th.textContent),
    ['Online Name', 'Account ID', 'Role', 'Sessions', 'Last Used', 'Status']);
  assert.deepEqual(rows.map((r) => [r[0], r[2], r[3]]).sort(), [['GuestA', 'Guest', '1'], ['HostA', 'Host', '1'], ['HostB', 'Host', '1']]);
  assert.ok(rows.every((r) => r[5].startsWith('Playing now')));
  assert.ok(rows.find((r) => r[0] === 'GuestA')[5].includes('Guest · 2 players · 5 min'));
  assert.ok(rows.find((r) => r[0] === 'HostB')[5].includes('Host · 1 player · 5 min'));
  assert.ok(page.get('story-note').textContent.includes('earlier use is not known'));
  assert.ok(!everyText(page).includes('NaN') && !everyText(page).includes('undefined'));
});

test('a user no longer playing says so, and a lobby without the section leaves the rest of the page intact', async () => {
  const env = makeLobby();
  const { client, room } = storyHost(env, 'Gone');
  client.call('room.leave', { room: room.id });
  const page = await dashboard(env, 30);
  const rows = page.get('story-users').find((n) => n.tag === 'tr').slice(1).map((tr) => tr.children.map((td) => td.textContent));
  assert.deepEqual(rows.map((r) => [r[0], r[5]]), [['Gone', 'Not playing']]);

  const original = env.lobby.metricsSummary.bind(env.lobby);
  env.lobby.metricsSummary = () => { const { story, ...old } = original(); return old; };
  const older = await dashboard(env, 30);
  assert.ok(older.get('story-note').textContent.includes('has not reported'));
  assert.equal(older.get('c-online').textContent, '1');
});

test('names in the Early Story table are text, never markup', async () => {
  const env = makeLobby();
  storyHost(env, '<b>Bold</b>');
  const page = await dashboard(env, 30);
  const cell = page.get('story-users').find((n) => n.tag === 'td')[0];
  assert.equal(cell.textContent, '<b>Bold</b>');
  assert.equal(cell.tag, 'td');
  assert.equal(cell.children.length, 0);
});

test('the Early Story table shows 10 users and the Boss Battle section shows parties, plays and 10 bosses', async () => {
  const env = makeLobby();
  for (let i = 0; i < 12; i++) {
    const { client, room } = storyHost(env, `User${i}`);
    client.call('room.leave', { room: room.id });
    env.advance(1000);
  }
  const bossFields = { ...STORY_FIELDS, boss_battle_session: true };
  const bossHost = env.connect('198.51.100.200');
  assert.equal(bossHost.hello({ ...bossFields, name: 'BossHost' }).code, 'ok');
  const room = bossHost.call('room.create', { ...ROOM, ints: [...ROOM.ints, [0x7f03, 1]] }).room;
  const guest = env.connect('198.51.100.201');
  assert.equal(guest.hello({ ...bossFields, name: 'BossGuest' }).code, 'ok');
  assert.equal(guest.call('room.join', { room: room.id, boss_battle: true }).code, 'ok');
  for (let boss = 0; boss < 12; boss++) {
    for (const [phase, id] of [[2, boss], [1, 255]]) {
      env.advance(60 * 1000);
      const hex = [1, phase, 0, id, 0, 0, 0, 0].map((b) => b.toString(16).padStart(2, '0')).join('');
      assert.equal(bossHost.call('room.set_internal', { room: room.id, bin_int: [[0x7f04, hex]] }).code, 'ok');
    }
  }
  const page = await dashboard(env, 30);
  assert.equal(page.get('story-users').find((n) => n.tag === 'tr').length - 1, 10);
  assert.ok(page.get('story-users-note').textContent.includes('10 most recent users'));
  assert.deepEqual(page.get('story-totals').find((n) => n.hasClass('card')).map((c) => c.textContent).slice(-1), ['Unique users12']);
  assert.deepEqual(page.get('boss-live').find((n) => n.hasClass('card')).map((c) => c.textContent),
    ['Boss Battle parties1', 'Waiting for player0', 'Boss Battle players2']);
  assert.deepEqual(page.get('boss-totals').find((n) => n.hasClass('card')).map((c) => c.textContent),
    ['Parties created1', 'Boss plays12', 'Unique users2']);
  const table = page.get('boss-top');
  assert.deepEqual(table.find((n) => n.tag === 'th').map((th) => th.textContent), ['Rank', 'Boss', 'Plays']);
  const rows = table.find((n) => n.tag === 'tr').slice(1).map((tr) => tr.children.map((td) => td.textContent));
  assert.equal(rows.length, 10);
  assert.deepEqual(rows[0], ['1', 'Harpy', '1']);
  assert.deepEqual(rows[9], ['10', 'Medusa', '1']);
  assert.ok(page.get('boss-note').textContent.includes('earlier use is not known'));
});

const commsCards = (page) => page.get('comms-totals').find((n) => n.hasClass('card')).map((c) => c.textContent);
const commsRows = (page) => page.get('comms-table').find((n) => n.tag === 'tr').slice(1).map((tr) => tr.children.map((td) => td.textContent));

test('Comms Wheel Usage follows Multiplayer activity and shows Phrase, Uses and Share', () => {
  const activity = ADMIN_HTML.indexOf('>Multiplayer activity<');
  const usage = ADMIN_HTML.indexOf('>Comms Wheel Usage<');
  const next = ADMIN_HTML.indexOf('>Characters &amp; parties<');
  assert.ok(activity > 0 && activity < usage && usage < next);
});

test('with no Comms Wheel use every phrase is listed with 0 and 0.0% and Most Used says No data yet', async () => {
  const page = await dashboard(makeLobby(), 30);
  assert.deepEqual(commsCards(page), ['Total Uses0', 'Most UsedNo data yet']);
  assert.deepEqual(page.get('comms-table').find((n) => n.tag === 'th').map((th) => th.textContent), ['Phrase', 'Uses', 'Share']);
  assert.deepEqual(commsRows(page), ['Hello', 'Thanks', 'Good job', 'Follow me', 'Group up', 'Need help', 'Ready', "Let's go"]
    .map((name) => [name, '0', '0.0%']));
});

test('Comms Wheel Usage totals the eight counters, sorts by uses with message order breaking ties, and shows one-decimal shares', async () => {
  const env = makeLobby();
  const client = env.connect('203.0.113.7');
  assert.equal(client.hello({ online_protocol: 1, version: '1.4.0', platform: 'Windows' }).code, 'ok');
  assert.equal(client.call('comms.report', { counts: [24, 10, 8, 15, 20, 40, 12, 11] }).code, 'ok');
  const page = await dashboard(env, 30);
  assert.deepEqual(commsCards(page), ['Total Uses140', 'Most UsedNeed help · 40 uses · 28.6%']);
  assert.deepEqual(commsRows(page), [['Need help', '40', '28.6%'], ['Hello', '24', '17.1%'], ['Group up', '20', '14.3%'],
    ['Follow me', '15', '10.7%'], ['Ready', '12', '8.6%'], ["Let's go", '11', '7.9%'], ['Thanks', '10', '7.1%'], ['Good job', '8', '5.7%']]);
  assert.ok(page.get('comms-note').textContent.includes('Nothing else is kept'));
});

test('equal Comms Wheel counts keep message order and the first of them is the most used', async () => {
  const env = makeLobby();
  const client = env.connect('203.0.113.7');
  assert.equal(client.hello({ online_protocol: 1, version: '1.4.0', platform: 'Windows' }).code, 'ok');
  assert.equal(client.call('comms.report', { counts: [0, 5, 0, 0, 0, 0, 5, 0] }).code, 'ok');
  const page = await dashboard(env, 30);
  assert.deepEqual(commsCards(page), ['Total Uses10', 'Most UsedThanks · 5 uses · 50.0%']);
  assert.deepEqual(commsRows(page).slice(0, 3), [['Thanks', '5', '50.0%'], ['Ready', '5', '50.0%'], ['Hello', '0', '0.0%']]);
});

const putDimension = (env, dimension, value, count, n = 0) =>
  env.host.sql.run(`INSERT INTO metrics_daily_dimensions VALUES (?, ?, ?, ?)`, dayAgo(env, n), dimension, value, count);

test('Difficulty in multiplayer rooms follows the platform section and sits before Comms Wheel Usage', () => {
  const platforms = ADMIN_HTML.indexOf('<h2>Platforms in multiplayer rooms</h2>');
  const mix = ADMIN_HTML.indexOf('id="d-mix"');
  const title = ADMIN_HTML.indexOf('<h2 class="sub">Difficulty in multiplayer rooms</h2>');
  const difficulty = ADMIN_HTML.indexOf('id="d-difficulty"');
  const comms = ADMIN_HTML.indexOf('Comms Wheel Usage');
  assert.equal(ADMIN_HTML.split('Difficulty in multiplayer rooms').length - 1, 1);
  assert.ok(ADMIN_HTML.includes('<h2 class="sub">Difficulty in multiplayer rooms</h2>') && ADMIN_CSS.includes('h2.sub { margin-top: 24px; }'));
  assert.ok(platforms > 0 && platforms < mix && mix < title && title < difficulty && difficulty < comms);
});

test('the difficulty section with no data says so, adds no bars and shows no NaN', async () => {
  const env = makeLobby();
  const page = await dashboard(env, 30);
  const box = page.get('d-difficulty');
  assert.ok(box.textContent.includes('No data yet'));
  assert.equal(box.find((n) => n.hasClass('fill')).length, 0);
  assert.ok(page.get('difficulty-note').textContent.startsWith('Last 30 days'));
  assert.ok(!page.get('difficulty-note').textContent.includes('No data yet'));
  assert.equal(page.get('difficulty-unknown').textContent, '');
  assert.equal(page.get('d-difficulty').textContent.split('No data yet').length - 1, 1);
  assert.equal(page.get('d-difficulty').find((n) => n.tag === 'h3').length, 1);
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('the difficulty section shows the four rows with bars, counts and percentages of the known rooms', async () => {
  const env = makeLobby();
  putDay(env, 0, { rooms_closed: 20, rooms_with_guest: 12, party_total: 40 });
  for (const [value, count] of [['normal', 5], ['hard', 3], ['infernal', 1], ['ultimate', 1]]) putDimension(env, 'difficulty', value, count);
  const page = await dashboard(env, 30);
  const rows = page.get('d-difficulty').find((n) => n.hasClass('row'));
  assert.deepEqual(rows.map((r) => r.find((n) => n.hasClass('name'))[0].textContent), ['Normal', 'Hard', 'Infernal', 'Ultimate']);
  assert.deepEqual(rows.map((r) => r.find((n) => n.hasClass('count'))[0].textContent), ['5 · 50%', '3 · 30%', '1 · 10%', '1 · 10%']);
  assert.deepEqual(rows.map((r) => Math.round(parseFloat(r.find((n) => n.hasClass('fill'))[0].style.width))), [100, 60, 20, 20]);
  const note = page.get('difficulty-note').textContent + page.get('difficulty-unknown').textContent;
  assert.ok(note.includes('Last 30 days, multiplayer rooms that ended and reported the host character difficulty (10)'));
  assert.ok(note.includes('Unknown: 2 of 12 multiplayer rooms did not report a difficulty.'));
  assert.ok(!/NaN|Infinity|undefined/.test(everyText(page)));
});

test('rooms without a reported difficulty stay out of the percentages and are counted as unknown', async () => {
  const env = makeLobby();
  putDay(env, 0, { rooms_closed: 9, rooms_with_guest: 9, party_total: 18 });
  putDimension(env, 'difficulty', 'hard', 1);
  putDimension(env, 'difficulty', 'ultimate', 3);
  const page = await dashboard(env, 30);
  const counts = page.get('d-difficulty').find((n) => n.hasClass('row'))
    .map((r) => r.find((n) => n.hasClass('count'))[0].textContent);
  assert.deepEqual(counts, ['0 · 0%', '1 · 25%', '0 · 0%', '3 · 75%']);
  assert.ok(page.get('difficulty-unknown').textContent.includes('Unknown: 5 of 9'));
});

test('difficulty older than the selected period is left out, and platform and room sections are unaffected by it', async () => {
  const env = makeLobby();
  putDay(env, 0, { rooms_closed: 4, rooms_with_guest: 4, party_total: 8, rooms_cross_platform: 1, rooms_android: 1 });
  putDimension(env, 'platform_mix', 'Windows+Android', 3);
  putDimension(env, 'platform_mix', 'Windows', 1);
  putDimension(env, 'difficulty', 'normal', 2);
  putDimension(env, 'difficulty', 'infernal', 50, 40);
  const page = await dashboard(env, 30);
  const counts = page.get('d-difficulty').find((n) => n.hasClass('row')).map((r) => r.find((n) => n.hasClass('count'))[0].textContent);
  assert.deepEqual(counts, ['2 · 100%', '0 · 0%', '0 · 0%', '0 · 0%']);
  const withoutDifficulty = makeLobby();
  putDay(withoutDifficulty, 0, { rooms_closed: 4, rooms_with_guest: 4, party_total: 8, rooms_cross_platform: 1, rooms_android: 1 });
  putDimension(withoutDifficulty, 'platform_mix', 'Windows+Android', 3);
  putDimension(withoutDifficulty, 'platform_mix', 'Windows', 1);
  const plain = await dashboard(withoutDifficulty, 30);
  for (const id of ['d-mix', 'platform-note', 'platform-cards', 'activity', 'd-occupancy', 'd-lifetime']) {
    assert.equal(page.get(id).textContent, plain.get(id).textContent, id);
  }
  assert.ok(page.get('d-mix').textContent.includes('Windows + Android'));
});

const integrityCards = (page) => page.get('integrity-live').find((n) => n.hasClass('card')).map((c) => c.textContent);

test('Online Integrity follows Boss Battle Online and shows every character integrity state', async () => {
  const boss = ADMIN_HTML.indexOf('>Boss Battle Online<');
  const section = ADMIN_HTML.indexOf('>Online Integrity<');
  assert.ok(boss > 0 && boss < section && section < ADMIN_HTML.indexOf('>Historical activity<'));
  const env = makeLobby();
  for (const flags of [0, 0, 1, 2, 3, undefined]) {
    const client = env.connect();
    const fields = { online_protocol: 1, version: '1.5.1', platform: 'Windows' };
    assert.equal(client.hello(flags === undefined ? fields : { ...fields, integrity_flags: flags }).code, 'ok');
  }
  const page = await dashboard(env, 30);
  assert.deepEqual(integrityCards(page), ['Clean now2', 'Cheats Used now1', 'Editor Used now1', 'Cheats & Editor Used now1', 'Unknown now1']);
  const sessions = page.get('d-integrity').textContent;
  for (const label of ['Clean', 'Cheats Used', 'Editor Used', 'Cheats & Editor Used', 'Unknown']) {
    assert.ok(sessions.includes(label), label);
  }
  assert.ok(page.get('integrity-note').textContent.includes('Clean online is not required'));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('with nobody online every integrity state shows 0 and the session rows say No data yet', async () => {
  const page = await dashboard(makeLobby({ cleanOnlineRequired: true }), 30);
  assert.deepEqual(integrityCards(page), ['Clean now0', 'Cheats Used now0', 'Editor Used now0', 'Cheats & Editor Used now0', 'Unknown now0']);
  assert.ok(page.get('d-integrity').textContent.includes('No data yet'));
  assert.ok(page.get('integrity-note').textContent.includes('Clean online is required'));
});

test('Boss Battle Results shows every requested indicator, a dash for a rate with no data, and switches period', async () => {
  const env = makeLobby();
  const empty = await dashboard(env, 30);
  const cards = empty.get('bt-cards').textContent;
  for (const label of ['Unique Boss Battle Players', 'Solo Players', 'Multiplayer Players', 'Boss Attempts', 'Bosses Defeated',
    'Defeats', 'Abandoned Attempts', 'Fight All Runs', 'Fight All Clears', 'Clean Results', 'Ineligible Results',
    'Unknown Integrity Results', 'Win Rate']) assert.ok(cards.includes(label), label);
  assert.ok(cards.includes('Win Rate\u2013'));
  assert.ok(empty.get('bt-note').textContent.includes('partial'));
  assert.ok(empty.get('bt-played').textContent.includes('No attempt in this period.'));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(empty)));

  const client = env.connect('198.51.100.9');
  client.hello({ presence: false, version: '1.6.0' });
  const id = (n) => n.toString(16).padStart(32, '0');
  const base = { kind: 'attempt', format: 1, boss: 'kraken', class: 'dwarf', mode: 'solo', outcome: 'win', timing: 1,
    fight_ms: 90000, wall_ms: 95000, integrity: 0, attempt_flags: 0, eligible: true, ineligible: [], age_ms: 5, version: '1.6.0' };
  assert.equal(client.call('boss.report', { events: [{ ...base, id: id(1) }, { ...base, id: id(2), outcome: 'death', integrity: null,
    eligible: false, ineligible: ['integrity_unknown'] }] }).code, 'ok');
  const page = await dashboard(env, 30);
  const text = page.get('bt-cards').textContent;
  assert.ok(text.includes('Boss Attempts2') && text.includes('Bosses Defeated1') && text.includes('Win Rate50%'), text);
  assert.ok(page.get('bt-played').textContent.includes('Kraken'));
  assert.ok(page.get('bt-classes').textContent.includes('Dwarf'));
  assert.ok(page.get('bt-integrity').textContent.includes('Character: Unknown1'));
  assert.ok(page.get('bt-health').textContent.includes('Accepted2'));
  assert.ok(page.get('bt-hardest').textContent.includes('No boss has enough'));
  page.get('bt-period').value = 'all';
  page.get('bt-period').fire('change');
  assert.ok(page.get('bt-cards').textContent.includes('Boss Attempts2'));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('Combat Statistics without records says so: no NaN, no zero totals passed off as data', async () => {
  const env = makeLobby();
  const page = await dashboard(env, 30);
  const cards = page.get('cb-cards').textContent;
  assert.ok(cards.includes('Combat Participants') && cards.includes('Total Damage–'), cards);
  assert.ok(page.get('cb-classes').textContent.includes('No combat record yet.'));
  assert.ok(page.get('cb-batches-note').textContent.startsWith('No combat batch has reached this Worker version yet'));
  assert.ok(page.get('cb-note').textContent.includes('Last accepted batch: none yet.'));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('Combat Statistics shows exact totals, classes and batch answers by reason', async () => {
  const env = makeLobby();
  const now = env.clock.now;
  env.host.sql.run(`INSERT INTO lb_combat_stats VALUES ('all', 'a', ?, 2, 9007199254740993, 4000, 12, 5, ?)`, 'x'.repeat(32), now);
  env.host.sql.run(`INSERT INTO lb_combat_stats VALUES ('all', 'b', ?, 5, 100, 60, 1, 0, ?)`, 'y'.repeat(32), now - 1000);
  env.host.sql.run(`INSERT INTO lb_combat VALUES ('all', 'a', ?, 2, 321, ?)`, 'x'.repeat(32), now);
  env.host.sql.run(`INSERT INTO lb_combat_receipts VALUES ('a', ?)`, '1'.repeat(32));
  const day = metricsDay(now);
  for (const [key, n] of [['combat:accepted', 3], ['combat:duplicate', 2], ['combat:rejected:integrity', 4],
    ['combat:rejected:batch', 1], ['combat:not_participating', 6]]) {
    env.host.sql.run('INSERT INTO boss_telemetry_health (day, key, n) VALUES (?, ?, ?)', day, key, n);
  }
  const page = await dashboard(env, 30);
  const cards = page.get('cb-cards').textContent;
  for (const text of ['Combat Participants2', 'Characters with Combat Records2', 'Total Damage9,007,199,254,741,093',
    'Highest Hit4,000', 'Enemies Defeated13', 'Critical Hits5', 'Damage Taken321', 'Accepted Batches1']) {
    assert.ok(cards.includes(text), text);
  }
  const classes = page.get('cb-classes').textContent;
  assert.ok(classes.includes('elf') && classes.includes('wizard') && classes.includes('9,007,199,254,740,993'));
  const batches = page.get('cb-batches').textContent;
  for (const text of ['Total Combat Batches10', 'Accepted Batches3', 'Rejected Batches5', 'Duplicate Batches2',
    'Not Participating6']) assert.ok(batches.includes(text), text);
  const reasons = page.get('cb-reasons').textContent;
  assert.ok(reasons.indexOf('Character not clean (Save Integrity)') < reasons.indexOf('Invalid batch (format or fields)'));
  assert.ok(page.get('cb-note').textContent.includes(new Date(now).toISOString()));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

const androidReport = (n, fields = {}) => ({
  id: n.toString(16).padStart(32, '0'), format: 1, age_ms: 0, version: '1.7.0', share: true,
  device: { android: '14', api: 34, manufacturer: 'realme', model: 'RMX3630', ram_mib: 5630 },
  graphics: { vulkan_device: 'Mali-G57 MC2', driver: 'system', driver_version: 'v1.r38p1', vulkan_version: '1.1.177' },
  session: { outcome: 'normal', duration_s: 600, foreground_s: 600, frames: 18000, rss_peak_mib: 2800,
    frame_ms: [0, 0, 0, 0, 0, 18000, 0, 0, 0, 0, 0, 0, 0, 0] },
  ...fields,
});

function shareAndroid(env, reports) {
  for (let i = 0; i < reports.length; i += 2) {
    env.advance(120_000);
    const client = env.connect(`198.51.100.${10 + i}`);
    assert.equal(client.hello({ presence: false, version: '1.7.0', platform: 'Android', online_protocol: 1 }).code, 'ok');
    assert.equal(client.call('device.report', { reports: reports.slice(i, i + 2) }).code, 'ok');
  }
}

test('the Android Devices section follows Online Integrity and offers period and filter selectors', () => {
  const integrity = ADMIN_HTML.indexOf('>Online Integrity<');
  const android = ADMIN_HTML.indexOf('>Android Devices<');
  assert.ok(integrity > 0 && integrity < android && android < ADMIN_HTML.indexOf('>Historical activity<'));
  for (const id of ['ad-days', 'ad-version', 'ad-android', 'ad-gpu', 'ad-driver', 'ad-model']) {
    assert.ok(ADMIN_HTML.includes(`<select id="${id}">`), id);
    assert.ok(ADMIN_HTML.includes(`<label for="${id}">`), id);
  }
});

test('with no Android report the section says so and shows no NaN or undefined', async () => {
  const env = makeLobby();
  const page = await dashboard(env, 30);
  assert.ok(page.get('ad-note').textContent.includes('Share Device Diagnostics'));
  assert.ok(page.get('ad-models').textContent.includes('No run in this selection.'));
  assert.ok(page.get('ad-d-model').textContent.includes('No data yet'));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('Android figures show their sample sizes and withhold comparisons from too few runs', async () => {
  const env = makeLobby();
  const reports = [];
  for (let i = 1; i <= MIN_SAMPLE; i++) reports.push(androidReport(i));
  reports.push(androidReport(100, { device: { android: '13', manufacturer: 'motorola', model: 'Edge30' },
    session: { outcome: 'native_crash', signal: 4, duration_s: 30 } }));
  shareAndroid(env, reports);
  const page = await dashboard(env, 30);
  const rowsOf = (id) => page.get(id).find((n) => n.tag === 'tr').map((r) => r.children.map((c) => c.textContent));
  const models = rowsOf('ad-models');
  assert.deepEqual(models[0].slice(0, 5), ['Device', 'Runs', 'Crash Rate', 'Abnormal Rate', 'Average FPS']);
  const realme = models.find((r) => r[0] === 'RMX3630');
  assert.equal(realme[1], String(MIN_SAMPLE));
  assert.equal(realme[4], '30');
  assert.equal(realme[6], '33.4 ms');
  assert.equal(realme[11], String(MIN_SAMPLE));
  const edge = models.find((r) => r[0] === 'Edge30');
  assert.deepEqual([edge[1], edge[2], edge[4], edge[11]], ['1', '–', '–', '0 (too few)']);
  const outcomes = rowsOf('ad-outcomes');
  assert.deepEqual(outcomes.find((r) => r[0] === 'Native crash'), ['Native crash', '1', '17%']);
  assert.ok(page.get('ad-d-crash').textContent.includes('sigill'));
  assert.ok(page.get('ad-d-ram').textContent.includes('Unavailable') && page.get('ad-d-ram').textContent.includes('4 to 6 GB'));
  assert.deepEqual(page.get('ad-model').children.map((o) => o.value), ['', 'RMX3630', 'Edge30']);
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

const androidCards = (page) => Object.fromEntries(page.get('ad-cards').find((n) => n.hasClass('card')).map((card) => {
  const [label, value, detail] = card.children.map((c) => c.textContent);
  return [label, { value, detail }];
}));

test('Android cards keep the figure apart from the runs behind it', async () => {
  const env = makeLobby();
  const measured = { outcome: 'normal', duration_s: 600, foreground_s: 600, frames: 18000, rss_peak_mib: 1942,
    frame_ms: [0, 0, 0, 0, 0, 18000, 0, 0, 0, 0, 0, 0, 0, 0] };
  const reports = [];
  for (let i = 1; i <= MIN_SAMPLE; i++) reports.push(androidReport(i, { session: { ...measured, pss_peak_mib: 2200,
    pss_avg_mib: i <= 2 ? 2145 : undefined } }));
  reports.push(androidReport(100, { session: { outcome: 'killed', duration_s: 30 } }));
  shareAndroid(env, reports);
  const page = await dashboard(env, 30);
  const cards = androidCards(page);
  assert.deepEqual(cards['Android Runs'], { value: '6', detail: 'last 30 days' });
  assert.deepEqual(cards['Normal Exits'], { value: '5', detail: '83.3% of runs' });
  assert.deepEqual(cards['Abnormal Exits'], { value: '1', detail: '16.7% of runs' });
  assert.deepEqual(cards['Crash Rate'], { value: '0%', detail: '0 of 6 runs' });
  assert.deepEqual(cards['Average FPS'], { value: '30 FPS', detail: '5 of 6 runs' });
  assert.deepEqual(cards['Frame Time p95'], { value: '33.4 ms', detail: '5 of 6 runs' });
  assert.deepEqual(cards['Average Peak RSS'], { value: '1,942 MiB', detail: '5 of 6 runs' });
  assert.deepEqual(cards['Average PSS'], { value: '–', detail: '2 of 6 runs · needs 5' });
  assert.ok(Object.values(cards).every((c) => c.detail));
  assert.ok(!/\bn=/.test(page.get('ad-cards').textContent));
  assert.ok(!/NaN|Infinity|undefined|\[object/.test(everyText(page)));
});

test('Android counts from too few runs are not turned into percentages', async () => {
  const env = makeLobby();
  shareAndroid(env, [androidReport(1), androidReport(2)]);
  const cards = androidCards(await dashboard(env, 30));
  assert.deepEqual(cards['Normal Exits'], { value: '2', detail: '2 of 2 runs' });
  assert.deepEqual(cards['Crash Rate'], { value: '–', detail: '0 of 2 runs' });
});

test('a filter selection reloads the section with only the matching runs', async () => {
  const env = makeLobby();
  shareAndroid(env, [androidReport(1), androidReport(2, { device: { android: '13', model: 'Edge30' } })]);
  const page = await dashboard(env, 30);
  page.get('ad-android').value = '13';
  page.get('ad-android').fire('change');
  for (let i = 0; i < 10; i++) await new Promise((resolve) => setImmediate(resolve));
  const cards = androidCards(page);
  assert.equal(cards['Android Runs'].value, '1');
  assert.equal(cards['Average FPS'].detail, '1 of 1 runs · needs 5');
  assert.equal(page.get('ad-android').value, '13');
  assert.deepEqual(page.get('ad-android').children.map((o) => o.value).sort(), ['', '13', '14']);
});

test('platform mixes are listed in a table under their complete names, with direct and relayed rooms', async () => {
  const env = makeLobby();
  putDay(env, 0, { rooms_closed: 5, rooms_with_guest: 5, rooms_relayed: 2, party_total: 12, rooms_cross_platform: 4, rooms_android: 4 });
  putDimension(env, 'platform_mix', 'Windows+Linux+Steam Deck+Android', 1);
  putDimension(env, 'platform_mix', 'Steam Deck+Android', 2);
  putDimension(env, 'platform_mix', 'Android', 1);
  putDimension(env, 'platform_mix', 'Windows+Linux', 1);
  const page = await dashboard(env, 30);
  const rows = page.get('d-mix').find((n) => n.tag === 'tr').map((r) => r.children.map((c) => c.textContent));
  assert.deepEqual(rows[0], ['Platforms in a room', 'Rooms', 'Share']);
  assert.ok(rows.some((r) => r[0] === 'Windows + Linux + Steam Deck + Android' && r[1] === '1'));
  assert.ok(rows.some((r) => r[0] === 'Steam Deck + Android' && r[2] === '40%'));
  const cards = page.get('platform-cards').find((n) => n.hasClass('card')).map((c) => c.textContent);
  assert.ok(cards.includes('Rooms that stayed direct3 · 60%'));
  assert.ok(cards.includes('Rooms that used relay2 · 40%'));
});

async function dashboardWithClients(env, clients) {
  const real = env.lobby.metricsSummary.bind(env.lobby);
  env.lobby.metricsSummary = () => JSON.parse(JSON.stringify({ ...real(), clients }));
  return dashboard(env, 30);
}

const clientsRows = (page) => page.get('d-clients').find((n) => n.tag === 'tbody')[0]?.children
  .map((tr) => tr.children.map((td) => td.textContent)) ?? [];

function connectVersions(env, versions) {
  for (const [i, version] of versions.entries()) {
    assert.equal(env.connect(`198.51.100.${i + 1}`).hello({ online_protocol: 1, version, platform: 'Windows' }).code, 'ok');
  }
}

test('the whole dashboard script lists every reported version with counts that match the live chart', async () => {
  const env = makeLobby();
  connectVersions(env, ['1.7.0', '7.5', '7.5', '7.6']);
  const page = await dashboard(env, 30);
  assert.match(page.get('status').textContent, /^Updated /);
  const cells = clientsRows(page);
  assert.deepEqual(cells.map((c) => [c[0], c[1], c[2], c[3], c[9], c[11]]).sort(),
    [['1.7.0', 'Windows', '(not stated)', '1', '1', '1'], ['7.5', 'Windows', '(not stated)', '1', '2', '2'],
      ['7.6', 'Windows', '(not stated)', '1', '1', '1']]);
  assert.equal(page.get('d-clients-note').textContent, '4 connections · 4 accounts · 4 counted online · format 2');
  const chart = page.get('d-version').textContent;
  for (const v of ['v1.7.0', 'v7.5', 'v7.6']) assert.ok(chart.includes(v), v);
});

test('whatever shape the lobby sends for clients, the script finishes, draws the later panels and the panel says what it got', async () => {
  const legacyRow = { version: '7.5', platform: 'Windows', online_protocol: 1, game: 'g', kind: 'game', listed: false,
    in_room: false, flags: [], connections: 1, accounts: 1 };
  const cases = [
    [undefined, /sent no clients data/], [null, /sent no clients data/], ['text', /form this page does not know \(string\)/],
    [7, /form this page does not know \(number\)/], [{}, /form this page does not know/], [{ rows: 5 }, /form this page does not know/],
    [{ format: 2, error: 'broken attachment' }, /^Unavailable: broken attachment/],
    [{ format: 2, connections: 0, accounts: 0, online: 0, rows: [] }, /^No signed-in connections \(format 2\)/],
    [[legacyRow], /older revision than this page: 1 rows/],
    [{ format: 2, connections: 1, accounts: 1, online: 1, rows: [null] }, /could not draw/],
    [{ format: 2, connections: 1, accounts: 1, online: 1, rows: [{}] }, /^1 connections/],
  ];
  for (const [clients, note] of cases) {
    const env = makeLobby();
    connectVersions(env, ['7.5']);
    const page = await dashboardWithClients(env, clients);
    const label = JSON.stringify(clients);
    assert.match(page.get('status').textContent, /^Updated /, label);
    assert.ok(page.get('daily').children.length > 0, label);
    assert.match(page.get('d-clients-note').textContent, note, label);
  }
});

test('an older lobby\'s list of rows is still shown, with the columns it lacks marked not stated', async () => {
  const env = makeLobby();
  connectVersions(env, ['7.5']);
  const page = await dashboardWithClients(env, [{ version: '7.5', platform: 'Windows', online_protocol: 1, game: 'g', kind: 'game',
    listed: false, in_room: false, flags: ['combat_room'], connections: 2, accounts: 1 }]);
  assert.deepEqual(clientsRows(page), [['7.5', 'Windows', '(not stated)', '1', 'g', 'game', 'no', 'no', 'combat_room', '2', '1',
    '(not stated)']]);
});

test('the panel never starts blank, and a summary that cannot load leaves the first message in place', () => {
  assert.match(ADMIN_HTML, /id="d-clients-note" class="empty">Waiting for the first summary\./);
});

test('the Shared Online section names each client with a shape and text, and shows reported text only as text', async () => {
  const env = makeLobby({ log: () => {} });
  const crown = { game: 'DragonsCrownPro', online_protocol: 1, version: 'OpenCrown 1.4', platform: 'Android', client: 'OpenCrown' };
  const host = env.connect('198.51.100.1');
  assert.equal(host.hello({ ...crown, name: 'SecretAlice' }).code, 'ok');
  const { room } = host.call('room.create', ROOM);
  const guest = env.connect('198.51.100.2');
  assert.equal(guest.hello({ online_protocol: 1, version: '2.1.0', platform: 'Windows', game: 'DragonsCrownPro', client: 'DCP-PC' })
    .code, 'ok');
  assert.equal(guest.call('room.join', { code: room.code }).code, 'ok');
  const odd = env.connect('198.51.100.3');
  assert.equal(odd.hello({ online_protocol: 1, version: '<img src=x>', client: '<script>x</script>' }).code, 'ok');
  const page = await dashboard(env, 30);
  assert.match(page.get('status').textContent, /^Updated /);
  const projects = page.get('so-projects').textContent;
  for (const text of ['OpenCrown', 'Dragon\'s Crown Pro', 'Other client', 'Legacy or unknown client', 'v1.4', 'Android']) {
    assert.ok(projects.includes(text), text);
  }
  assert.ok(page.get('so-projects').find((n) => n.tag === 'svg').length >= 4);
  assert.match(page.get('so-classes').textContent, /Mixed clients1/);
  const active = page.get('so-active').textContent;
  assert.ok(active.includes('Dragon\'s Crown Pro PC + OpenCrown') && active.includes('Android, Windows'), active);
  const text = everyText(page);
  for (const secret of ['SecretAlice', room.code, host.account, '198.51.100']) assert.ok(!text.includes(secret), secret);
  assert.ok(!page.get('so-projects').find((n) => n.tag === 'script' || n.tag === 'img').length);
  assert.ok(page.get('so-h-projects').textContent.includes('OpenCrown'));
});
