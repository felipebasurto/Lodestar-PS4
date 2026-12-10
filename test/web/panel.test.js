// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 gasb07
// Web panel tests: the main page and the page for older firmwares (/legacy) in jsdom with a
// mock API, and syntax checks of their scripts. Run with: cd test/web && npm ci && npm test
const fs = require('fs');
const { JSDOM, VirtualConsole } = require('jsdom');
const W = require('path').join(__dirname, '..', '..', 'web') + '/';
const INLINE = fs.readFileSync(W + 'lang.js', 'utf8') + '\n' + fs.readFileSync(W + 'shelf.js', 'utf8');
const GAMES = [
  { title_id: 'CUSA00791', name: 'N++', version: '01.10', has_patch: true, size: 4e9, state: 'ready', mount: 'rw', source: '/mnt/usb0/ps4/CUSA00791', dlc: 0, update_issue: '' },
  { title_id: 'CUSA28732', name: 'Civ VII', version: '01.16', has_patch: true, size: 9e9, state: 'running', mount: 'rw', source: '/mnt/usb0/ps4/CUSA28732', dlc: 35, update_issue: '' },
  { title_id: 'CUSA00190', name: 'Killzone', version: '01.00', has_patch: false, size: 9e9, state: 'internal', mount: '', source: '/mnt/usb0/ps4/CUSA00190', dlc: 0, update_issue: '' },
  { title_id: 'CUSA41712', name: 'Soulstice', version: '01.03', has_patch: false, size: 9e9, state: 'ready', mount: 'rw', source: '/mnt/usb0/PS4Mount/Soulstice', dlc: 1, update_issue: '', in_place: true },
  { title_id: 'CUSA34284', name: 'Moving Out 2', version: '01.04', game_version: '01.00', has_patch: true, size: 2.6e9, state: 'restart', mount: 'rw', source: '/mnt/usb0/ps4/CUSA34284', dlc: 0, update_issue: '', content_id: 'EP4064-CUSA34284_00-MOVINGOUT2000000', system_ver: '9.00', storage: 'usb0' },
  { title_id: 'CUSA00069', name: 'Rayman Legends', version: '', has_patch: false, size: 0, state: 'offline', mount: '', source: '/mnt/usb1/ps4/CUSA00069', dlc: 0, update_issue: '', content_id: '', game_version: '', system_ver: '', storage: 'usb1' }];
const CFG = { batch: true, batch_size: 5, dlc: true, dlc_mode: 'external', dlc_big: false, internal: true,
  autorun: false, autorun_ok: true, autorun_path: '/data/payloads/lodestar-ps4.bin',
  restore_batch: 5, max_restore_batch: 10, paths: ['/'], organize: false, pin: false };
let PIN_SESSION = false; // the browser's HttpOnly lodestar_session in the mock API
let REPLY_LANG; // the language the console reports (undefined: none, English)
let GAMES_VERSION = 'Lodestar test';
let LINKS = { configured: false }; // GET /api/links
// Lodestar updates: GET /api/update (what the payload kept) and what a check returns (UPD_CHECK)
const UPD_BASE = { version: 'Lodestar 3.1.1', state: 'idle', latest: '', release_url: '', message: '', progress: { done: 0, total: 0 },
  target: '/data/payloads/lodestar-ps4.bin', target_known: true, app: { available: false, state: 'idle', message: '' } };
let UPD = Object.assign({}, UPD_BASE);
let UPD_CHECK = {};
const UPD_NEWER = { state: 'available', latest: '3.2.0', release_url: 'https://github.com/felipebasurto/Lodestar-PS4/releases/tag/v3.2.0',
  app: { available: true, state: 'idle', message: '' } };
function updStep(step) { // what the payload does on each POST (the page only asks; the payload decides)
  if (step === 'check') UPD = Object.assign({}, UPD, UPD_CHECK);
  if (step === 'bin') UPD = Object.assign({}, UPD, { state: 'updated' });
  if (step === 'app') UPD = Object.assign({}, UPD, { app: Object.assign({}, UPD.app, { state: 'queued' }) });
  return { ok: true, message: 'ok' };
}
let DRIVES = [{ label: 'usb0', free: 120.5 * 1073741824, total: 500 * 1073741824 }]; // GET /api/games drives
let NOTICES = []; // GET /api/games notices
let ACTIVITY = { busy: false, phase: '', drive: '', title: '', title_id: '', done: 0, total: 0, group: 0, groups: 0, dlc_pending: [] };
let DB_CORRUPT = false;
let DB_CORRUPT_REASON = '';
let ITEMZFLOW = false;
let COEXIST = { ps4mount_installed: false, ps4mount_autorun: false, ps4mount_state: false, auto_register_blocked: false, reasons: [] };
const STORAGE = { free: 2.5e10, total: 8e10, games: 2, items: [{ id: 'install', bytes: 3e8 }, { id: 'log', bytes: 2097152 }, { id: 'appmeta', bytes: 5e5 }] }; // GET /api/storage
const DESTS = { dests: [{ id: 'usb0', label: 'usb0', folder: '/mnt/usb0/PS4Mount', free: 5e11, fits: true }] };
function reply(url) {
  if (url === '/api/update') return UPD;
  if (url === '/api/update/check') return updStep('check');
  if (url === '/api/update/bin') return updStep('bin');
  if (url === '/api/update/app') return updStep('app');
  if (url === '/api/links') return LINKS;
  if (url === '/api/dests') return DESTS;
  if (url === '/api/storage') return STORAGE;
  if (url.startsWith('/api/check?')) return { ok: true, kind: 'game', dests: DESTS.dests };
  return url.indexOf('/api/log') === 0 ? { log: 'a\nb' } : url.indexOf('/api/config') === 0 ? CFG :
    url.indexOf('/api/games') === 0 ? { version: GAMES_VERSION, lang: REPLY_LANG, db_corrupt: DB_CORRUPT,
      db_corrupt_reason: DB_CORRUPT_REASON, itemzflow: ITEMZFLOW, coexist: COEXIST, games: GAMES, drives: DRIVES,
      notices: NOTICES, activity: ACTIVITY, dlc_mode: CFG.dlc_mode || 'external' } : { ok: true, message: 'ok ' + url };
}
const tick = () => new Promise(r => setTimeout(r, 30));
const ok = (c, m) => { console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) process.exitCode = 1; };
function jsonResponse(status, payload) {
  return Response.json(payload, { status });
}
function page(file, opts) {
  const reqs = [], vc = new VirtualConsole(), nav = [];
  vc.on('jsdomError', e => { if (/navigation/i.test(e.message)) nav.push(e.message); else console.log('jsdomError', e.message); });
  // as build.sh does: the language tables where the page says <!--LANG-->
  const html = fs.readFileSync(W + file, 'utf8').replace('<!--LANG-->', () => '<script>' + INLINE + '</script>');
  const dom = new JSDOM(html, {
    url: 'http://ps4:8780/' + (opts.suffix || ''), runScripts: 'dangerously', pretendToBeVisual: true, virtualConsole: vc,
    beforeParse(w) {
      w.setInterval = () => 0;
      w.scrollTo = () => {};
      w.confirm = () => (w.__confirm !== undefined ? w.__confirm : true);
      w.__promptCount = 0;
      w.prompt = () => { w.__promptCount++; return (w.__prompt !== undefined ? w.__prompt : null); };
      if (opts.dialog) {
        w.HTMLDialogElement.prototype.showModal = function () { this.setAttribute('open', ''); };
        w.HTMLDialogElement.prototype.close = function () { this.removeAttribute('open'); };
      }
      w.fetch = (url, o) => {
        const method = (o && o.method) || 'GET';
        reqs.push({ url, method, body: o && o.body, headers: (o && o.headers) || {} });
        if (url === '/api/pin') {
          if (!CFG.pin) return Promise.resolve(jsonResponse(200, { ok: true, pin_required: false }));
          if (o && o.body === 'pin=123456') PIN_SESSION = true;
          const pass = PIN_SESSION;
          return Promise.resolve(jsonResponse(pass ? 200 : 401,
            pass ? { ok: true, pin_required: true } : { ok: false, error: 'pin_required' }));
        }
        if (CFG.pin && method === 'POST' && (!PIN_SESSION || url === opts.refuseWrite))
          return Promise.resolve(jsonResponse(401, { ok: false, error: 'pin_required' }));
        return Promise.resolve(jsonResponse(200, reply(url)));
      };
      w.XMLHttpRequest = function () {
        const x = this; x.readyState = 0; x.upload = {};
        x.open = (m, u) => { x.m = m; x.u = u; };
        x.setRequestHeader = () => {};
        x.send = b => {
          reqs.push({ url: x.u, method: x.m, body: b });
          queueMicrotask(() => {
            let pass = true, payload = reply(x.u);
            if (x.u === '/api/pin') {
              if (b === 'pin=123456') PIN_SESSION = true;
              pass = !CFG.pin || PIN_SESSION;
              payload = pass ? { ok: true, pin_required: CFG.pin } : { ok: false, error: 'pin_required' };
            } else if (CFG.pin && x.m === 'POST' && (!PIN_SESSION || x.u === opts.refuseWrite)) {
              pass = false;
              payload = { ok: false, error: 'pin_required' };
            }
            x.readyState = 4; x.status = pass ? 200 : 401; x.responseText = JSON.stringify(payload);
            if (x.onreadystatechange) x.onreadystatechange();
            if (x.onload) x.onload();
          });
        };
      };
    } });
  return { dom, w: dom.window, d: dom.window.document, reqs, nav };
}
const acorn = require('acorn');
function scripts(file) {
  // parsed as HTML (scripts not run), so the browser's own rules find the script elements
  const doc = new JSDOM(fs.readFileSync(W + file, 'utf8')).window.document;
  return Array.from(doc.querySelectorAll('script'), (el) => el.textContent);
}
function parses(code, version) {
  try { acorn.parse(code, { ecmaVersion: version }); return ''; } catch (e) { return e.message; }
}

// The value of a string argument: a literal, or literals joined with +.
function literal(node) {
  if (node.type === 'Literal' && typeof node.value === 'string') return node.value;
  if (node.type === 'BinaryExpression' && node.operator === '+') {
    const a = literal(node.left), b = literal(node.right);
    return a === null || b === null ? null : a + b;
  }
  return null;
}
// Every t('...') text of a page's scripts (the ones built from parts are listed apart).
function tKeys(file) {
  const keys = [], built = [];
  scripts(file).forEach((code) => {
    (function walk(n) {
      if (!n || typeof n.type !== 'string') return;
      if (n.type === 'CallExpression' && n.callee.type === 'Identifier' && n.callee.name === 't' && n.arguments.length) {
        const v = literal(n.arguments[0]);
        if (v === null) built.push(code.slice(n.start, n.end)); else keys.push(v);
      }
      for (const k in n) { const c = n[k]; if (Array.isArray(c)) c.forEach(walk); else if (c && typeof c.type === 'string') walk(c); }
    })(acorn.parse(code, { ecmaVersion: 2017 }));
  });
  return { keys, built };
}

(async () => {
  // the language tables: ES5 (the old browser reads them), every text of the pages translated
  { const e = parses(fs.readFileSync(W + 'lang.js', 'utf8'), 5); ok(!e, 'lang.js is ES5' + (e ? ': ' + e : '')); }
  const L = new JSDOM('<script>' + fs.readFileSync(W + 'lang.js', 'utf8') + '</script>', { runScripts: 'dangerously' }).window.LANGS;
  ok(!parses(fs.readFileSync(W + 'shelf.js', 'utf8'), 5), 'shared shelf controls are ES5');
  {
    const dom = new JSDOM('<header style="position:sticky"></header><div id="grid"><div><button data-g="CUSA00001">g</button></div></div><script>' + INLINE + '</script>',
      { runScripts: 'dangerously', pretendToBeVisual: true });
    const sw = dom.window, sd = sw.document;
    Object.defineProperty(sw, 'innerHeight', { value: 700, configurable: true });
    sd.querySelector('header').getBoundingClientRect = () => ({ top: 0, bottom: 100, left: 0, right: 800, width: 800, height: 100 });
    const btn = sd.querySelector('[data-g]');
    btn.getBoundingClientRect = () => ({ top: 50, bottom: 900, left: 0, right: 100, width: 100, height: 850 });
    const moves = [];
    sw.scrollBy = (x, y) => moves.push(y);
    sw.bindShelfNavigation(sd.querySelector('#grid'), false, () => {}, () => {});
    btn.dispatchEvent(new sw.KeyboardEvent('keyup', { keyCode: 9, bubbles: true }));
    ok(moves.length === 1 && moves[0] === 200, 'a row clipped below the viewport scrolls down by its hidden bottom');
  }
  ['index.html', 'legacy.html'].forEach((f) => {
    const { keys, built } = tKeys(f);
    const missing = keys.filter((k) => !L.es[k]);
    ok(keys.length > 20 && !missing.length, f + ': every t() text has a Spanish one' + (missing.length ? ': ' + JSON.stringify(missing) : ''));
    ok(built.every((c) => /^t\(labels\[/.test(c) || /^t\(c\.kind\)/.test(c)), f + ': t() of a computed text only for states and pkg kinds: ' + built.join(' '));
  });
  ['Ready to play', 'Restart to play', 'Running', 'Not in library', 'Installed on console', 'Waiting to be added', 'Another copy is active', 'Drive not connected',
    'game', 'update', 'add-on', 'other'].forEach((k) => ok(!!L.es[k], 'Spanish for "' + k + '"'));
  Object.keys(L.es).forEach((k) => {
    // the same ones; a translation may use one twice ("de {0} en {0}")
    const set = (x) => [...new Set(x.match(/\{\d\}/g) || [])].sort().join(), a = set(k), b = set(L.es[k]);
    if (a !== b) ok(false, 'same placeholders in the translation of "' + k + '"');
  });

  // the browser of older firmwares: plain ES5 only
  scripts('legacy.html').forEach((code, i) => { const e = parses(code, 5); ok(!e, 'legacy script ' + i + ' is ES5' + (e ? ': ' + e : '')); });
  // the head script of the main page runs everywhere before the redirect: ES5 too
  const main = scripts('index.html');
  ok(main.length === 2, 'index has the redirect script and the panel script');
  { const e = parses(main[0], 5); ok(!e, 'index redirect script is ES5' + (e ? ': ' + e : '')); }
  { const e = parses(main[1], 2017); ok(!e, 'index panel script is ES2017' + (e ? ': ' + e : '')); }

  // --- modern page, old browser: sent to /legacy
  let p = page('index.html', { dialog: false });
  await tick();
  ok(p.nav.length > 0, 'index without <dialog> navigates away (to /legacy)');
  ok(fs.readFileSync(W + 'index.html', 'utf8').includes("location.replace('/legacy'"), 'redirect target is /legacy');

  // --- modern page
  p = page('index.html', { dialog: true });
  let { w, d, reqs } = p;
  await tick();
  ok(p.nav.length === 0, 'index with <dialog> stays');
  ok(d.querySelector('h1').textContent === 'Lodestar', 'the brand header names Lodestar');
  ok(d.querySelector('.brand-mark') !== null && fs.readFileSync(W + 'index.html', 'utf8').includes('image/svg+xml'), 'the compass-star brand mark and favicon');
  ok(d.getElementById('mc-ver').textContent === 'Lodestar test' && d.getElementById('mc-dot').className === 'dot ok', 'the header status pill follows the version the console reports');
  ok(d.querySelectorAll('.card').length === 6, 'six game cards');
  ok(d.querySelector('.card .name').textContent === 'Civ VII', 'cards sorted by name');
  { const c = d.querySelector('[data-g="CUSA34284"]');
    const writes = reqs.filter(r => r.method === 'POST').length;
    c.click();
    ok(c.querySelector('.badge').textContent === 'Restart to play' && c.getAttribute('aria-pressed') === 'true' &&
      d.getElementById('gamedlg').hasAttribute('open') && d.getElementById('g-name').textContent === 'Moving Out 2',
      'a cover opens the game page');
    ok(d.getElementById('g-facts').textContent.includes('Restart the console once to play it (not rest mode), then make sure Lodestar is loaded.'), 'the restart note is on the game page');
    c.focus(); d.getElementById('gamedlg').close(); await w.load();
    ok(d.activeElement === c && c.getAttribute('aria-pressed') === 'true' && reqs.filter(r => r.method === 'POST').length === writes,
      'refresh keeps the selected cover and focus without writing to the console'); }
  { const c = d.querySelector('[data-g="CUSA00069"]');
    c.click();
    ok(c.querySelector('.badge').textContent === 'Drive not connected' && d.getElementById('g-facts').textContent.includes('On usb1, which is not connected'), 'a game of a drive that is away says so');
    ok(!d.getElementById('g-actions').querySelector('[data-a]'), 'an offline game has no maintenance actions');
    d.getElementById('gamedlg').close(); }
  { const chip = d.querySelector('.summary span[data-f="restart"]');
    chip.focus();
    chip.dispatchEvent(new w.KeyboardEvent('keydown', { key: 'Enter', bubbles: true, cancelable: true }));
    ok(d.querySelectorAll('.card').length === 1 && d.activeElement && d.activeElement.getAttribute('data-f') === 'restart',
      'the state chips filter the cards and keyboard focus survives the redraw');
    const stateBefore = GAMES[0].state;
    GAMES[0].state = 'removed';
    w.load(); await tick();
    ok(d.activeElement && d.activeElement.getAttribute('data-f') === 'restart', 'chip focus also survives a library refresh');
    GAMES[0].state = stateBefore; }
  d.querySelector('.summary span[data-f=""]').click();
  ok(d.querySelectorAll('.card').length === 6, 'all games again');
  d.querySelector('[data-g="CUSA34284"]').click(); await tick();
  ok(d.getElementById('gamedlg').hasAttribute('open') && d.getElementById('g-name').textContent === 'Moving Out 2', 'a cover opens the full game details');
  ok(d.getElementById('g-hero').style.backgroundImage.includes('/pic/CUSA34284'), 'with its background art');
  { const t = d.getElementById('g-facts').textContent;
    ok(t.includes('EP4064-CUSA34284_00-MOVINGOUT2000000') && t.includes('game v01.00 with its update') && t.includes('9.00'), 'details: content id, versions, firmware'); }
  ok(d.querySelector('#g-actions [data-a="unmount"]') !== null, 'and its actions');
  d.getElementById('gamedlg').removeAttribute('open');
  ok(d.querySelector('#grid [data-a="restore"]') === null, 'restoring original files is not on the cards');
  w.showGame('CUSA28732');
  ok(d.querySelector('#g-actions [data-a="restore"]') !== null && d.getElementById('g-actions').textContent.includes('Restore original files'), 'a game page offers restoring its original files');
  {
    const game = GAMES.find((g) => g.title_id === 'CUSA28732');
    const previous = game.state;
    game.state = 'removed'; game.restore_pending = true;
    w.load(); await tick(); await tick();
    w.showGame(game.title_id);
    const action = d.querySelector('#g-actions [data-a="restore"]');
    ok(action && action.textContent === 'Retry restore' && !d.querySelector('#g-actions [data-a="mount"]'),
      'a partial restore offers retry and keeps Add off');
    game.state = previous; delete game.restore_pending;
    w.load(); await tick(); await tick();
  }
  w.showGame('CUSA00190');
  ok(d.querySelector('#g-actions [data-a="restore"]') === null, 'not for a game installed on the console');
  w.showGame('CUSA41712');
  ok(d.querySelector('#g-actions [data-a="restore"]') === null, 'not for a game used where it is: there are no original files');
  d.getElementById('gamedlg').removeAttribute('open');
  d.getElementById('settingsbtn').click(); await tick();
  ok(d.getElementById('setdlg').hasAttribute('open') && d.getElementById('s-rsize').value === '5', 'settings open with restore group 5');
  ok(!d.getElementById('s-organize').checked, 'the panel shows organizing off');
  const rs = d.getElementById('s-rsize');
  rs.value = '12'; rs.dispatchEvent(new w.Event('input')); ok(rs.value === '10', 'restore group 12 capped to 10');
  const gs = d.getElementById('s-size');
  gs.value = '99'; gs.dispatchEvent(new w.Event('input')); ok(gs.value === '50', 'group size capped to 50');
  const kp = (el, ch) => { const e = new w.KeyboardEvent('keypress', { key: ch, charCode: ch.charCodeAt(0), cancelable: true }); el.dispatchEvent(e); return e.defaultPrevented; };
  ok(kp(gs, 'a') && kp(gs, '-') && kp(gs, 'e') && !kp(gs, '7'), 'group size: keys other than digits are blocked');
  ok(gs.getAttribute('inputmode') === 'numeric' && d.getElementById('s-rsize').getAttribute('inputmode') === 'numeric', 'numeric keyboard on both fields');
  ok(gs.type === 'number' && d.getElementById('s-rsize').type === 'number', 'both fields are type=number (numeric keyboard on the console browser)');
  gs.value = ''; reqs.length = 0; d.getElementById('setform').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick();
  ok(reqs.length === 0 && d.getElementById('toast').textContent.includes('1 to 50'), 'empty group size refused');
  gs.value = '5';
  rs.value = '0'; reqs.length = 0; d.getElementById('s-restore').click(); await tick();
  ok(reqs.length === 0 && d.getElementById('toast').textContent.includes('1 to 10'), 'group 0 refused');
  rs.value = '3'; w.__confirm = false; d.getElementById('s-restore').click(); await tick();
  ok(reqs.length === 0, 'move all cancelled at the warning sends nothing');
  w.__confirm = true;
  { const realConfirm = w.confirm, warnings = [];
    w.confirm = (text) => { warnings.push(text); return true; };
    d.getElementById('s-restore').click(); await tick();
    w.confirm = realConfirm;
    ok(warnings[0] && warnings[0].includes('ALL 3 games'), 'move all warning counts only games whose files can move back'); }
  ok(reqs.length === 2 && reqs[0].url === '/api/config' && reqs[0].body === 'restore_batch=3', 'move all saves group 3 first');
  ok(reqs[1].url === '/api/restore' && reqs[1].method === 'POST' && reqs[1].body === undefined, 'then restores all (no body)');
  ok(!d.getElementById('setdlg').hasAttribute('open'), 'settings closed after starting');
  d.getElementById('settingsbtn').click(); await tick();
  rs.value = '1';
  d.getElementById('s-pick').click(); await tick();
  const rows = d.querySelectorAll('#p-rows tr');
  ok(d.getElementById('pickdlg').hasAttribute('open') && rows.length === 3 && !d.querySelector('#p-rows input[value="CUSA41712"]'),
    'picker lists 3 games (internal, offline and in-place left out)');
  ok(rows[1].textContent.includes('Game, update and 35 add-ons'), 'row says game, update and add-ons are moved back');
  ok(d.querySelector('#pickdlg .note').textContent.includes('all its add-ons'), 'picker note about add-ons');
  ok(d.getElementById('p-go').disabled, 'nothing selected: button disabled');
  const bx = d.querySelectorAll('#p-rows input');
  bx[0].checked = true; bx[2].checked = true; d.getElementById('p-rows').dispatchEvent(new w.Event('change', { bubbles: true }));
  ok(!d.getElementById('p-go').disabled && d.getElementById('p-info').textContent.includes('2 game(s) selected, removed from the library 1 at a time'), 'two selected, groups of 1 shown');
  reqs.length = 0; d.getElementById('p-go').click(); await tick();
  ok(reqs[0].body === 'restore_batch=1' && reqs[1].url === '/api/restore' && reqs[1].body === 'title_ids=CUSA00791,CUSA34284', 'selected restore sends the two title ids');
  ok(!d.getElementById('pickdlg').hasAttribute('open'), 'picker closed after starting');
  d.getElementById('settingsbtn').click(); await tick();
  d.getElementById('s-pick').click(); await tick();
  d.getElementById('p-all').checked = true; d.getElementById('p-all').dispatchEvent(new w.Event('change'));
  ok([...d.querySelectorAll('#p-rows input')].every(b => b.checked), 'select all checks every row');
  reqs.length = 0; rs.value = '7';
  d.getElementById('setform').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick();
  ok(reqs[0] && reqs[0].url === '/api/config' && reqs[0].body.includes('restore_batch=7'), 'Save sends restore_batch');

  // --- sending pkgs: checked first, only usable ones sent, to the chosen place
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  const sent = [], checks = [];
  let hold = false; // the next upload stays in flight until cancelled
  const DESTS = [{ id: 'usb0', label: 'usb0', folder: '/mnt/usb0/pmscan', free: 67108864 + 1500, fits: true },
    { id: 'usb1', label: 'usb1', folder: '/mnt/usb1/PS4Mount', free: 1e12, fits: true }];
  w.fetch = (url, o) => {
    if (url.indexOf('/api/check') === 0) {
      checks.push({ url, headers: (o && o.headers) || {} });
      const size = +url.split('size=')[1];
      const j = size === 1100 ? { ok: false, problem: 'unsupported PS4 package format', kind: 'game', title_id: 'CUSA00002', dests: DESTS }
        : { ok: true, problem: '', kind: size === 2000 || size === 2100 ? 'update' : 'game', title: 'Game ' + size, title_id: 'CUSA00001', app_ver: '01.00', notes: [], dests: DESTS };
      return Promise.resolve({ ok: true, json: () => Promise.resolve(j) });
    }
    return Promise.resolve({ ok: true, json: () => Promise.resolve(reply(url)) });
  };
  w.XMLHttpRequest = function () {
    const x = this, hdr = {};
    x.upload = {};
    x.open = (m, u) => { x.m = m; x.u = u; };
    x.setRequestHeader = (k, v) => { hdr[k] = v; };
    x.send = (b) => {
      sent.push({ url: x.u, method: x.m, headers: hdr, size: b.size });
      if (hold) return;
      setTimeout(() => { if (x.upload.onprogress) x.upload.onprogress({ loaded: b.size / 2 }); }, 1);
      setTimeout(() => { x.status = 200; x.responseText = JSON.stringify({ ok: true, message: 'received' }); x.onload(); }, 5);
    };
    x.abort = () => x.onabort();
  };
  ok(!d.getElementById('sendbtn').hidden, 'Send packages is offered where the browser can read files');
  d.getElementById('sendbtn').click();
  ok(d.getElementById('senddlg').hasAttribute('open'), 'send dialog opens');
  const file = (name, n) => new w.File([new Uint8Array(n)], name);
  d.getElementById('drop').ondrop({ preventDefault() {}, dataTransfer: { files: [file('Good.pkg', 1000), file('New.pkg', 1100), file('Upd.pkg', 2000)] } });
  await tick(); await tick();
  ok(checks.length === 3 && checks.every(c => c.headers['X-Lodestar'] === '1'), 'each pkg is checked first, with the panel header');
  ok(checks[0].url === '/api/check?size=1000', 'the check says the size of the whole file');
  let items = d.querySelectorAll('#queue .item');
  ok(items.length === 3, 'three pkgs in the list');
  ok(items[0].textContent.includes('Ready to send') && items[0].textContent.includes('Game 1000'), 'a good pkg is ready, with its title');
  ok(items[1].textContent.includes('Cannot be used') && items[1].textContent.includes('unsupported PS4 package format'), 'an unusable pkg is refused with the reason');
  ok(items[2].textContent.includes('not enough space in usb0'), 'a pkg that does not fit the chosen drive is refused');
  ok(d.getElementById('dest').options.length === 3 && d.getElementById('dest').value === 'usb0', 'the places come from the check, first one chosen');
  ok(d.getElementById('dest').options[1].textContent.includes('usb1') && d.getElementById('dest').options[1].textContent.includes('/mnt/usb1/PS4Mount'), 'a place shows its label, folder and free space');
  ok(d.getElementById('dest').options[2].disabled && d.getElementById('dest').options[2].textContent.includes('Console storage'),
    'internal storage off: a disabled hint says where to turn it on');
  d.getElementById('dest').value = 'usb1'; d.getElementById('dest').onchange(); await tick();
  items = d.querySelectorAll('#queue .item');
  ok(items[2].textContent.includes('Ready to send'), 'it fits the other drive');
  ok(!d.getElementById('send-go').disabled, 'Send is enabled');
  d.getElementById('send-go').click();
  for (let i = 0; i < 10; i++) await tick();
  ok(sent.length === 2, 'only the two usable pkgs are sent');
  ok(sent[0].url === '/api/upload?dest=usb1&name=Good.pkg' && sent[0].method === 'POST' && sent[0].headers['X-Lodestar'] === '1', 'upload goes to the chosen place, with the panel header');
  ok(sent[1].url.includes('name=Upd.pkg') && sent[1].size === 2000, 'then the next one, the whole file');
  items = d.querySelectorAll('#queue .item');
  ok(items[0].textContent.includes('Sent') && items[2].textContent.includes('Sent') && items[1].textContent.includes('Cannot be used'), 'both sent, the refused one stays refused');
  ok(d.getElementById('send-go').disabled && d.getElementById('send-cancel').hidden, 'nothing left to send');
  // an update dropped before its game still goes after it; a cancelled one can be sent again
  sent.length = 0;
  d.getElementById('drop').ondrop({ preventDefault() {}, dataTransfer: { files: [file('Upd2.pkg', 2100), file('Game2.pkg', 3000)] } });
  await tick(); await tick();
  hold = true;
  d.getElementById('send-go').click(); await tick();
  ok(sent.length === 1 && sent[0].url.includes('name=Game2.pkg'), 'the game is sent before the update dropped first');
  d.getElementById('send-cancel').click(); await tick();
  items = d.querySelectorAll('#queue .item');
  ok(items[4].textContent.includes('Failed') && items[4].textContent.includes('cancelled'), 'a cancelled send says so');
  ok(sent.length === 1, 'cancelling does not start the next one (its update)');
  const again = items[4].querySelector('button[data-again]');
  ok(again && !items[3].querySelector('button[data-again]'), 'Send again is offered for the failed one only');
  hold = false; checks.length = 0;
  again.click(); await tick(); await tick();
  ok(checks.length === 1 && checks[0].url === '/api/check?size=3000', 'sending again checks the pkg again');
  d.getElementById('send-go').click();
  for (let i = 0; i < 10; i++) await tick();
  ok(sent.length === 3 && sent[1].url.includes('name=Game2.pkg') && sent[2].url.includes('name=Upd2.pkg'), 'then the game, then its update');
  // internal storage on: it is a normal place to send to, no hint
  w.fillDests([{ id: 'usb0', label: 'usb0', folder: '/mnt/usb0/pmscan', free: 1e12, fits: true },
    { id: 'internal', label: 'internal storage', folder: '/data/Lodestar', free: 5e10, fits: true }]);
  let dopts = d.getElementById('dest').options;
  ok(dopts.length === 2 && dopts[1].value === 'internal' && !dopts[1].disabled && dopts[1].textContent.includes('/data/Lodestar'),
    'internal storage on: a normal place to send to');
  // the settings offer the add-on modes and the console-storage options
  d.getElementById('settingsbtn').click(); await tick();
  ok(d.getElementById('s-dlc') === null, 'no legacy dlc checkbox');
  // STORE-10: the settings say what PS4Mount keeps on the console's drive, from a read-only request
  { const rows = d.getElementById('st-rows').textContent, free = d.getElementById('st-free').textContent;
    ok(rows.includes('286 MB') && rows.includes('Pkgs sent to install') && rows.includes('2.0 MB') && free.includes('23 GB') && free.includes('75 GB'),
      'settings list what PS4Mount keeps on the console drive, and the room left');
  }
  ok(d.getElementById('s-internal') !== null && d.getElementById('s-internal').checked === true, 'internal storage is an option, on from the config');
  ok(d.getElementById('s-dlcbig') !== null && d.getElementById('s-dlcbig-row').hidden === true, 'big add-ons show only in console-storage mode');
  ok(d.getElementById('s-dlc-mode') !== null && d.getElementById('s-dlc-mode').value === 'external', 'a dlc_mode select, external by default');
  d.getElementById('s-dlc-mode').value = 'internal';
  d.getElementById('s-dlc-mode').dispatchEvent(new w.Event('change'));
  ok(d.getElementById('s-dlcbig-row').hidden === false, 'console-storage mode shows the big-add-ons switch');

  // a new PS4Mount loaded while the page is open: the page reloads itself
  {
    let reloaded = false;
    const q = page('index.html', { dialog: true });
    await tick();
    try { Object.defineProperty(q.w.location, 'reload', { value: () => { reloaded = true; } }); } catch (e) { q.w.location.reload = () => { reloaded = true; }; }
    q.w.load(); await tick();
    ok(!reloaded, 'the same version: no reload');
    const old = GAMES_VERSION; GAMES_VERSION = 'PS4Mount 9.9.9';
    q.w.load(); await tick();
    GAMES_VERSION = old;
    ok(reloaded || q.nav.length > 0, 'another version: the page reloads');
  }

  // a new PS4Mount loaded while the legacy page is open: it reloads itself too
  {
    let reloaded = false;
    const q = page('legacy.html', {});
    await tick();
    try { Object.defineProperty(q.w.location, 'reload', { value: () => { reloaded = true; } }); } catch (e) { q.w.location.reload = () => { reloaded = true; }; }
    q.w.load(); await tick();
    ok(!reloaded, 'legacy same version: no reload');
    const old = GAMES_VERSION; GAMES_VERSION = 'PS4Mount 9.9.9';
    q.w.load(); await tick();
    GAMES_VERSION = old;
    ok(reloaded || q.nav.length > 0, 'legacy another version: the page reloads');
  }

  // --- downloads from links
  ok(d.getElementById('linkbtn').hidden, 'no Import from URL button when this build has none');
  {
    const keepGames = GAMES.splice(0, GAMES.length);
    LINKS = { configured: true, jobs: [], job: { busy: false }, result: '', ok: true };
    const q = page('index.html', { dialog: true });
    await tick(); await tick();
    ok(q.d.getElementById('empty').hidden === false && q.d.getElementById('empty-links').hidden === false,
      'empty library: Import from URL appears once link imports are discovered');
    LINKS = { configured: false };
    GAMES.push.apply(GAMES, keepGames);
  }
  LINKS = { configured: true, jobs: [], job: { busy: false }, result: '', ok: true };
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick(); await tick();
  ok(!d.getElementById('linkbtn').hidden && d.getElementById('linkbtn').textContent === 'Import from URL', 'the Import from URL button');
  d.getElementById('linkbtn').click(); await tick(); await tick();
  ok(d.getElementById('linkdlg').open && d.querySelector('#l-dest option').value === 'usb0', 'its window, with the drives to save to');
  reqs.length = 0;
  d.getElementById('l-form').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick();
  ok(!reqs.some((r) => r.url.indexOf('/api/links/') === 0), 'nothing pasted: nothing sent');
  const pasted = 'https://example.com/game.part1.rar\nhttps://example.com/game.part2.rar\nhttps://example.com/f?id=1 | x.pkg';
  d.getElementById('l-text').value = pasted;
  d.getElementById('l-form').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick(); await tick();
  const add = reqs.find((r) => r.url.indexOf('/api/links/add') === 0);
  ok(add && add.url === '/api/links/add?dest=usb0' && add.method === 'POST' && add.headers['X-Lodestar'] === '1' && add.body === pasted,
    'the links go in the body as pasted, to the chosen drive, with the panel header');
  ok(d.getElementById('l-text').value === '', 'and the box is emptied once they are taken');
  ok(!('X-Lodestar-Password' in add.headers), 'no password given: none sent');
  reqs.length = 0;
  d.getElementById('l-text').value = pasted;
  d.getElementById('l-pw').value = 'a b&cñ';
  d.getElementById('l-form').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick(); await tick();
  const add2 = reqs.find((r) => r.url.indexOf('/api/links/add') === 0);
  ok(add2 && add2.headers['X-Lodestar-Password'] === 'a%20b%26c%C3%B1' && add2.url === '/api/links/add?dest=usb0',
    'a password goes percent-encoded in its own header, never in the address');
  ok(d.getElementById('l-pw').value === '', 'and is emptied with the links');
  LINKS = { configured: true, result: 'Big Game was downloaded: 2 pkg(s), 40.0 GB in ~1 h', ok: true, job: { busy: false },
    jobs: [{ id: 4, name: 'Big Game', dest: 'usb0', files: 12, state: 'queued', error: '' },
      { id: 5, name: 'Other', dest: 'internal', files: 1, state: 'failed', locked: true, error: 'the archive has a password: press Try again and write it' }] };
  w.loadLinks(); await tick();
  let lrows = d.querySelectorAll('#l-rows tr');
  ok(lrows.length === 2 && lrows[0].textContent.includes('12 parts') && lrows[0].textContent.includes('waiting'), 'the list: a download waiting, with its parts');
  ok(lrows[1].querySelector('.bad').textContent.includes('password') && lrows[1].querySelector('[data-retry]'), 'a failed one says why, and can be tried again');
  ok(!d.getElementById('l-result').hidden && d.getElementById('l-result').textContent.includes('Big Game was downloaded'), 'the last result');
  reqs.length = 0;
  w.__prompt = null;
  lrows[1].querySelector('[data-retry]').click(); await tick();
  ok(!reqs.some((r) => r.url.indexOf('/api/links/retry') === 0), 'Try again on a locked one asks for the password (cancel: nothing)');
  w.__prompt = 'secret';
  lrows[1].querySelector('[data-retry]').click(); await tick();
  ok(reqs.some((r) => r.url === '/api/links/retry?id=5' && r.headers['X-Lodestar'] === '1' && r.headers['X-Lodestar-Password'] === 'secret'),
    'Try again, with the password written');
  reqs.length = 0; w.__confirm = false;
  lrows[0].querySelector('[data-drop]').click(); await tick();
  ok(!reqs.some((r) => r.url.indexOf('/api/links/cancel') === 0), 'Remove asks first (and a no stops it)');
  w.__confirm = true;
  lrows[0].querySelector('[data-drop]').click(); await tick();
  ok(reqs.some((r) => r.url === '/api/links/cancel?id=4'), 'then removes it');
  LINKS = { configured: true, result: '', ok: true, jobs: [{ id: 4, name: 'Big Game', dest: 'usb0', files: 12, state: 'running', error: '' },
    { id: 6, name: 'Next', dest: 'usb0', files: 1, state: 'queued', error: '' }],
    job: { busy: true, id: 4, name: 'Big Game', file: 'game.part02.rar', pkg: 'game.pkg', file_index: 2, files: 12, done: 1073741824, total: 4294967296,
      speed: 12582912, elapsed: 120, retry_in: 0, phase: 'receiving' } };
  w.loadLinks(); await tick();
  let lbt = d.getElementById('lb-text').textContent, lbs = d.getElementById('lb-sub').textContent;
  ok(d.getElementById('linkbar').style.display === 'flex' && lbt.includes('Downloading Big Game') && lbt.includes('25%') && lbt.includes('12 MB/s') && lbt.includes('~4 min left'),
    'the bar under the header: ' + lbt);
  ok(lbs.includes('game.part02.rar (2/12)') && lbs.includes('extracting game.pkg') && lbs.includes('1 more waiting'), 'the part, the pkg coming out of it and the queue: ' + lbs);
  ok(d.querySelector('#l-rows tr [data-drop]').textContent === 'Cancel', 'the running one is cancelled, not removed');
  LINKS.job = Object.assign({}, LINKS.job, { phase: 'probing' });
  w.loadLinks(); await tick();
  ok(d.getElementById('lb-text').textContent === 'Checking the links of Big Game…', 'first it checks the links');
  LINKS.job = Object.assign({}, LINKS.job, { phase: 'extracting', speed: 0 });
  w.loadLinks(); await tick();
  ok(d.getElementById('lb-text').textContent.includes('Extracting Big Game'), 'then extracts what is left');
  reqs.length = 0;
  d.getElementById('lb-cancel').click(); await tick();
  ok(reqs.some((r) => r.url === '/api/links/cancel?id=4'), 'the bar cancels the download');
  LINKS = { configured: false };

  // --- restart banner, live activity, notifications, dlc_mode settings
  // (PANEL-9: the state names and what the restart notices ask)
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  {
    const rb = d.getElementById('restart-banner');
    ok(rb && !rb.hidden, 'restart banner is up while a game waits for the restart');
    ok(rb.textContent.includes('Restart the console once to play Moving Out 2 (not rest mode)'), 'banner says which game needs a restart');
    ok(d.querySelectorAll('.card').length === 6, 'the grid still shows everything');
    d.getElementById('q').value = 'a search with no results';
    d.getElementById('q').dispatchEvent(new w.Event('input'));
    d.getElementById('restart-filter').click();
    ok(d.querySelectorAll('.card').length === 1 && d.querySelector('.card').textContent.includes('Moving Out 2'),
      'Show games filters to the restart game');
    ok(d.getElementById('restart-filter').textContent === 'Show all', 'the button offers the way back');
    d.getElementById('restart-filter').click();
    ok(d.querySelectorAll('.card').length === 6, 'Show all restores the grid');
    GAMES[4].state = 'ready'; w.load(); await tick(); await tick();
    ok(d.getElementById('restart-banner').hidden, 'banner hides when no game needs the restart');
    GAMES[4].state = 'restart'; w.load(); await tick(); await tick();
    ok(!d.getElementById('restart-banner').hidden, 'and is back when one does');
  }
  {
    const phases = [
      [{ busy: true, phase: 'scanning', drive: 'usb0', done: 3, total: 10 }, 'Scanning usb0', '3 of 10'],
      [{ busy: true, phase: 'registering', drive: 'usb0', title: 'Civ VII', title_id: 'CUSA28732', done: 2, total: 5, group: 1, groups: 3 }, 'Adding 2 of 5: Civ VII', 'Group 1/3'],
      [{ busy: true, phase: 'waiting_db' }, 'Waiting for PS4 system database', ''],
      [{ busy: true, phase: 'restoring', drive: 'usb0', title: 'Old Game', title_id: 'CUSA00001', done: 1, total: 4 }, 'Restoring 1 of 4: Old Game · usb0', ''],
      [{ busy: true, phase: '', dlc_pending: [{ content_id: 'X', name: 'Map Pack', size: 1073741824, elapsed: 60 }] }, 'Installing add-ons', 'Map Pack (1.0 GB)']
    ];
    for (let i = 0; i < phases.length; i++) {
      ACTIVITY = Object.assign({ drive: '', title: '', title_id: '', done: 0, total: 0, group: 0, groups: 0, dlc_pending: [] }, phases[i][0]);
      w.load(); await tick(); await tick();
      const ab = d.getElementById('actbar');
      ok(ab.style.display === 'flex' && d.getElementById('ab-text').textContent.includes(phases[i][1]) &&
        (!phases[i][2] || ab.textContent.includes(phases[i][2])),
        'actbar ' + phases[i][1]);
    }
    ACTIVITY = Object.assign({ drive: '', title: '', title_id: '', done: 0, total: 0, group: 0, groups: 0, dlc_pending: [] },
      { busy: true, phase: 'scanning', drive: 'usb0', done: 3, total: 10 });
    w.load(); await tick(); await tick();
    ok(!d.getElementById('act-prog').hidden && +d.getElementById('act-prog').value === 3 && +d.getElementById('act-prog').max === 10,
      'progress follows done of total');
    ACTIVITY = { busy: true, phase: 'waiting_db', drive: '', title: '', title_id: '', done: 0, total: 0, group: 0, groups: 0, dlc_pending: [] };
    w.load(); await tick(); await tick();
    ok(d.getElementById('act-prog').hidden, 'no progress bar without a total');
    ACTIVITY = { busy: false, phase: '', drive: '', title: '', title_id: '', done: 0, total: 0, group: 0, groups: 0, dlc_pending: [] };
    w.load(); await tick(); await tick();
    ok(d.getElementById('actbar').style.display === 'none', 'actbar hides when idle');
  }
  {
    NOTICES = [
      { ts: 1760000000, kind: 'ready', text: 'Civ VII ready to play' },
      { ts: 1760000100, kind: 'warn', text: 'usb0: 2 new or updated PS4 game(s)' },
      { ts: 1760000200, kind: 'drive', text: 'Scanning usb1 for PS4 games...' }];
    w.load(); await tick(); await tick();
    const nb = d.getElementById('notif-count');
    ok(!nb.hidden && nb.textContent === '3', 'the bell counts the notices');
    d.getElementById('notifbtn').click();
    ok(!d.getElementById('notifpop').hidden, 'the popover opens');
    ok(d.querySelectorAll('#notifpop .nitem').length === 3, 'one row per notice');
    const np = d.getElementById('notifpop').textContent;
    ok(np.includes('Civ VII ready to play') && np.includes('Warning') && np.includes('Drive'), 'kind labels are words');
    ok(/\d{2}:\d{2}/.test(np), 'each notice has its local time');
    d.getElementById('notifbtn').click();
    ok(d.getElementById('notifpop').hidden, 'a second click closes it');
    d.getElementById('notifbtn').click();
    d.dispatchEvent(new w.KeyboardEvent('keydown', { key: 'Escape' }));
    ok(d.getElementById('notifpop').hidden, 'Escape closes it too');
    // GET /api/games "platform": chips to filter by it, shown only when there is more than one kind
    ok(d.getElementById('platforms').hidden, 'one kind of title: no platform chips');
    GAMES.push({ title_id: 'SLUS20071', platform: 'classic', name: 'Classic Test', version: '01.00', has_patch: false, size: 6e8, state: 'ready', mount: 'rw', source: '/mnt/usb0/ps4/SLUS20071', dlc: 0, update_issue: '' });
    w.load(); await tick(); await tick();
    { const chips = d.querySelectorAll('#platforms span'), all = d.querySelectorAll('.card').length;
      ok(!d.getElementById('platforms').hidden && chips.length === 3, 'two kinds of title: All platforms, PS4 games and Classics chips');
      const classic = Array.from(chips).find(c => c.getAttribute('data-p') === 'classic');
      classic.click();
      ok(d.querySelectorAll('.card').length === 1 && d.querySelector('.card .name').textContent === 'Classic Test' && all > 1, 'the Classics chip shows only the classic game');
      d.querySelector('#platforms span[data-p=""]').click();
      ok(d.querySelectorAll('.card').length === all, 'All platforms shows them all again'); }
    GAMES.pop(); w.load(); await tick(); await tick();
    NOTICES = [];
    w.load(); await tick(); await tick();
    ok(d.getElementById('notif-count').hidden, 'no badge when there are none');
    d.getElementById('notifbtn').click();
    ok(d.getElementById('notifpop').textContent.includes('No notifications yet.'), 'the empty state says so');
    d.getElementById('notifbtn').click();
  }
  {
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.getElementById('autorun-hint').textContent.includes('/data/payloads/lodestar-ps4.bin'), 'the AutoRun hint names the found payload');
    CFG.dlc_mode = 'internal'; CFG.dlc_big = true;
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.getElementById('s-dlc-mode').value === 'internal' && d.getElementById('s-dlcbig').checked === true &&
      !d.getElementById('s-dlcbig-row').hidden, 'dlc_mode internal loads with big add-ons shown');
    reqs.length = 0;
    d.getElementById('setform').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick(); await tick();
    let cfgReq = reqs.find(r => r.url === '/api/config' && r.method === 'POST');
    ok(cfgReq && cfgReq.body.includes('dlc_mode=internal&dlc=1&dlc_big=1&internal=1'),
      'saving sends dlc_mode, dlc, dlc_big and internal: ' + (cfgReq && cfgReq.body));
    CFG.dlc_mode = 'external'; CFG.dlc_big = false;
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.getElementById('s-dlc-mode').value === 'external' && d.getElementById('s-dlcbig-row').hidden === true,
      'dlc_mode external loads, big add-ons hidden again');
    reqs.length = 0;
    d.getElementById('setform').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick(); await tick();
    cfgReq = reqs.find(r => r.url === '/api/config' && r.method === 'POST');
    ok(cfgReq && cfgReq.body.includes('dlc_mode=external&dlc=1&dlc_big=0&internal=1'),
      'external still sends dlc_big and internal: ' + (cfgReq && cfgReq.body));
    d.getElementById('s-dlc-mode').value = 'off';
    reqs.length = 0;
    d.getElementById('setform').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick(); await tick();
    cfgReq = reqs.find(r => r.url === '/api/config' && r.method === 'POST');
    ok(cfgReq && cfgReq.body.includes('dlc_mode=off') && /&dlc=0(&|$)/.test(cfgReq.body), 'off means dlc=0');
    CFG.autorun_ok = false;
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.getElementById('autorun-hint').textContent.includes('Payload file not found') && d.getElementById('s-autorun').disabled,
      'no payload: the hint says where to copy it and AutoRun is off');
    CFG.autorun = true;
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.getElementById('s-autorun').checked && !d.getElementById('s-autorun').disabled,
      'an existing AutoRun entry can be turned off after the payload file is gone');
    CFG.autorun = false;
    CFG.autorun_ok = true;
  }

  // --- PANEL-16: an enabled PIN is asked once in the browser and validated through /api/pin
  CFG.pin = true;
  PIN_SESSION = false;
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  w.__prompt = '123456';
  await tick(); await tick();
  ok(w.__promptCount === 1 && reqs.some(r => r.url === '/api/pin' && r.method === 'POST' && r.body === 'pin=123456'),
    'modern panel asks the PIN once and validates it through /api/pin');
  const pinReq = reqs.find(r => r.url === '/api/pin');
  ok(pinReq && pinReq.headers['X-Lodestar'] === '1', 'the modern PIN bootstrap keeps the panel header');
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  w.__prompt = '123456';
  await tick(); await tick();
  ok(w.__promptCount === 0 && !reqs.some(r => r.url === '/api/pin' && r.body === 'pin=123456'),
    'modern panel reuses the valid PIN session instead of asking again');
  PIN_SESSION = false;
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  w.__prompt = '123456';
  await tick(); await tick();
  ok(w.__promptCount === 1 && reqs.some(r => r.url === '/api/pin' && r.method === 'POST' && r.body === 'pin=123456'),
    'legacy panel asks the PIN once and validates it through /api/pin');
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  w.__prompt = '123456';
  await tick(); await tick();
  ok(w.__promptCount === 0 && !reqs.some(r => r.url === '/api/pin' && r.body === 'pin=123456'),
    'legacy panel reuses the valid PIN session instead of asking again');

  /* PANEL-16: wait until the mock API and the resulting UI updates have settled. */
  const settleApi = () => new Promise(setImmediate);
  for (const [file, msgId] of [['index.html', 'toast'], ['legacy.html', 'msg']]) {
    for (const scenario of ['accept', 'cancel', 'refuse twice']) {
      PIN_SESSION = true;
      p = page(file, { dialog: true, refuseWrite: scenario === 'refuse twice' ? '/api/rescan' : null });
      ({ w, d, reqs } = p);
      w.__prompt = scenario === 'cancel' ? null : '123456';
      await settleApi();
      PIN_SESSION = false; // a restart invalidates the cookie
      reqs.length = 0;
      d.getElementById('rescan').click();
      await settleApi();
      const rescans = reqs.filter(r => r.url === '/api/rescan' && r.method === 'POST');
      const message = d.getElementById(msgId).textContent;
      ok(rescans.length === (scenario === 'cancel' ? 1 : 2) && w.__promptCount === 1 &&
        message.includes(scenario === 'accept' ? 'ok /api/rescan' : 'pin_required'),
        file + ' handles a refused write after restart (' + scenario + ')');
      w.close();
    }
  }

  // A raw write must return the unread 401 when authentication is cancelled.
  PIN_SESSION = true;
  LINKS = { configured: true, jobs: [], job: { busy: false }, result: '', ok: true };
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  w.__prompt = '123456';
  await settleApi();
  PIN_SESSION = false;
  d.getElementById('linkbtn').click(); await settleApi();
  d.getElementById('l-text').value = 'https://example.com/retry.pkg';
  reqs.length = 0;
  d.getElementById('l-form').dispatchEvent(new w.Event('submit', { cancelable: true }));
  await settleApi();
  ok(reqs.filter(r => r.url.indexOf('/api/links/add') === 0 && r.method === 'POST').length === 2 && w.__promptCount === 1,
    'modern link import re-authenticates a refused raw write and retries it once');

  PIN_SESSION = false;
  w.__prompt = null;
  reqs.length = 0;
  d.getElementById('l-text').value = 'https://example.com/cancel.pkg';
  d.getElementById('l-form').dispatchEvent(new w.Event('submit', { cancelable: true }));
  await settleApi();
  ok(reqs.filter(r => r.url.indexOf('/api/links/add') === 0 && r.method === 'POST').length === 1 &&
    d.getElementById('toast').textContent === 'pin_required',
    'modern link import can read the original refusal after cancelling PIN entry');
  w.close();

  for (const probe of ['accept', 'network error', 'cancel transfer']) {
    PIN_SESSION = true;
    p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
    w.__prompt = '123456';
    await settleApi();
    d.getElementById('sendbtn').click();
    const file = new w.File(['pkg'], 'game.pkg');
    const drop = new w.Event('drop', { cancelable: true });
    drop.dataTransfer = { files: [file] };
    d.getElementById('drop').dispatchEvent(drop);
    await settleApi();
    const fetch = w.fetch;
    w.fetch = (url, options) => {
      if (url === '/api/pin' && !options.body) {
        if (probe === 'network error') return Promise.reject(new Error('offline'));
        if (probe === 'cancel transfer') d.getElementById('send-cancel').click();
      }
      return fetch(url, options);
    };
    PIN_SESSION = false;
    d.getElementById('send-go').click();
    await settleApi();
    const uploads = reqs.filter(r => r.url.startsWith('/api/upload?'));
    const message = d.getElementById('queue').textContent;
    const expected = { accept: 'Sent', 'network error': 'pin_required', 'cancel transfer': 'cancelled' };
    ok(uploads.length === (probe === 'accept' ? 2 : 1) && uploads.every(r => r.body === file) &&
      message.includes(expected[probe]) && d.getElementById('send-cancel').hidden,
      'modern upload handles a refused write after restart (' + probe + ')');
    w.close();
  }
  CFG.pin = false;
  PIN_SESSION = false;

  // --- in Spanish: the console says "es"
  REPLY_LANG = 'es';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.documentElement.lang === 'es', 'the page takes the language the console reports');
  ok(d.getElementById('rescan').textContent === 'Buscar juegos' && d.getElementById('settingsbtn').textContent === 'Ajustes', 'fixed texts in Spanish');
  ok(d.getElementById('setupnote').textContent.startsWith('Primer arranque'), 'a long fixed text in Spanish');
  ok(!d.getElementById('setupnote').textContent.includes('2 minutos'), 'Spanish setup note does not promise a 2-minute auto-add');
  ok(d.getElementById('q').placeholder === 'Buscar juego o CUSA', 'placeholders in Spanish');
  { const c = d.querySelector('[data-g="CUSA34284"]'); c.click();
    ok(c.querySelector('.badge').textContent === 'Reinicia para jugar', 'states in Spanish');
    ok(d.querySelector('#g-actions [data-a="unmount"]').textContent === 'Quitar de la biblioteca', 'buttons in Spanish');
    d.getElementById('gamedlg').close();
    d.querySelector('[data-g="CUSA00069"]').click();
    ok(d.getElementById('g-facts').textContent.includes('En usb1, que no está conectado'), 'a value inside a translated text');
    d.getElementById('gamedlg').close(); }
  ok(d.getElementById('summary').textContent.includes('6 juego(s)'), 'the summary in Spanish');
  w.showGame('CUSA34284');
  ok(d.getElementById('g-facts').textContent.includes('Necesita firmware') && d.getElementById('g-facts').textContent.includes('v01.04 (juego v01.00 con su actualización)'), 'the game page in Spanish');
  d.getElementById('settingsbtn').click(); await tick();
  ok(d.getElementById('s-lang').value === 'auto' && d.getElementById('s-lang').options[0].textContent === 'El de la consola', 'the language setting, in Spanish');
  d.getElementById('s-lang').value = 'en'; reqs.length = 0;
  d.getElementById('setform').dispatchEvent(new w.Event('submit', { cancelable: true })); await tick();
  ok(reqs.some(r => r.url === '/api/config' && /(^|&)lang=en(&|$)/.test(r.body)), 'the chosen language is saved');
  REPLY_LANG = 'en'; w.load(); await tick(); await tick();
  ok(d.getElementById('rescan').textContent === 'Scan for games' && d.documentElement.lang === 'en', 'and the page switches back to English');
  ok(!d.getElementById('setupnote').textContent.includes('2 minutes'), 'English setup note does not promise a 2-minute auto-add');
  REPLY_LANG = 'fr';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('rescan').textContent === 'Scan for games', 'a language with no table: English');
  REPLY_LANG = 'es';
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('rescan').textContent === 'Buscar juegos' && d.getElementById('summary').textContent.includes('Listo'), 'the legacy page in Spanish');
  // no fixed text of either page left in English
  ['index.html', 'legacy.html'].forEach((f) => {
    const html = fs.readFileSync(W + f, 'utf8').replace(/<script>[\s\S]*?<\/script>/g, '')
      .replace('<!--LANG-->', () => '<script>' + fs.readFileSync(W + 'lang.js', 'utf8') + '</script><script>setLang("es")</script>');
    const doc = new JSDOM(html, { runScripts: 'dangerously' }).window.document, walker = doc.createTreeWalker(doc.body, 4), left = [];
    let n;
    while ((n = walker.nextNode())) {
      if (/^(SCRIPT|STYLE|PRE|TEXTAREA|OPTION)$/.test(n.parentNode.nodeName)) continue;
      const k = n.nodeValue.replace(/\s+/g, ' ').trim();
      if (k && /[a-z]{3}/.test(k) && !n.psmEn && !/^(PS4Mount|Lodestar|Log|\.pkg)$/.test(k)) left.push(k);
    }
    ok(!left.length, f + ': every fixed text in Spanish' + (left.length ? ': ' + JSON.stringify(left) : ''));
  });
  REPLY_LANG = undefined;

  // --- a slow console is not piled with requests (the list reads every pkg: over a share,
  // the whole library on each ask)
  {
    p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
    await tick();
    let inFlight = 0, most = 0;
    const held = [];
    w.fetch = (url) => {
      if (url.indexOf('/api/games') !== 0) return Promise.resolve({ ok: true, json: () => Promise.resolve(reply(url)) });
      inFlight++; most = Math.max(most, inFlight);
      return new Promise((res) => held.push(() => { inFlight--; res({ ok: true, json: () => Promise.resolve(reply(url)) }); }));
    };
    w.load(); w.load(); w.load();
    await tick();
    ok(most === 1 && held.length === 1, 'the list is asked once at a time (' + most + ' in flight)');
    held[0]();
    await tick(); await tick();
    ok(held.length === 2, 'the asks made while it was reading run once more, not once each');
    held[1]();
    await tick();
    Object.defineProperty(d, 'hidden', { configurable: true, get: () => true });
    let asked = 0, ticks = 0;
    const later = w.setTimeout;
    w.setTimeout = (fn) => { ticks++; if (ticks < 3) fn(); return 0; }; /* drive the chain by hand */
    w.poll(1, () => { asked++; return Promise.resolve(); });
    await new Promise((r) => setTimeout(r, 20)); /* its reschedules go through the stub */
    w.setTimeout = later;
    ok(asked === 0 && ticks >= 3, 'a page in a background tab asks nothing');
  }

  // App back must return from the current view before calling the panel's close route.
  p = page('index.html', { dialog: true, suffix: '?app=1' }); ({ w, d, reqs } = p); await w.load();
  const covers = [...d.querySelectorAll('[data-g]')];
  covers.forEach((cover, i) => {
    cover.getClientRects = () => [{}];
    cover.getBoundingClientRect = () => ({left: (i % 3) * 100, top: Math.floor(i / 3) * 100, width: 90, height: 90});
  });
  covers[0].focus(); reqs.length = 0;
  const key = (keyName, keyCode) => d.activeElement.dispatchEvent(new w.KeyboardEvent('keydown', {key: keyName, keyCode, bubbles: true, cancelable: true}));
  key('ArrowRight', 39);
  ok(d.activeElement === covers[1] && covers[1].getAttribute('aria-pressed') === 'true' && reqs.length === 0, 'PS4 arrows move focus and select the neighboring game without a request');
  w.showGame('CUSA34284');
  key('Escape', 27);
  ok(!d.getElementById('gamedlg').hasAttribute('open') && !reqs.length, 'PS4 back closes details before exiting');
  d.querySelector('#panel-tools summary').click();
  key('Escape', 27);
  ok(!d.getElementById('panel-tools').open && !reqs.length, 'PS4 back closes the menu before exiting');
  { const q = d.getElementById('q');
    q.getClientRects = () => [{}];
    q.getBoundingClientRect = () => ({left: 0, top: -100, width: 90, height: 30});
    q.focus(); key('ArrowDown', 40);
    ok(d.activeElement === covers[0] && !reqs.length, 'PS4 Down leaves the search field for the games'); }
  key('Escape', 27);
  ok(reqs[0] && reqs[0].url === '/api/app/close' && reqs[0].method === 'POST', 'PS4 back from the shelf closes the app');

  p = page('legacy.html', { suffix: '#app=1' }); ({ w, d, reqs } = p);
  await tick(); d.getElementById('nav-log').click(); await tick(); reqs.length = 0;
  d.getElementById('legacy-manage').click();
  key('Escape', 27);
  ok(d.getElementById('v-log').className.includes('on') && d.getElementById('legacy-tools').hidden && !reqs.length,
    'legacy PS4 back closes the open menu before leaving the log');
  key('Escape', 27);
  ok(d.getElementById('v-games').className.includes('on') && !reqs.length, 'legacy PS4 back returns from the log to the shelf');
  key('Escape', 27);
  ok(reqs[0] && reqs[0].url === '/api/app/close' && reqs[0].method === 'POST', 'legacy PS4 back exits from the shelf');

  // --- legacy page
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.querySelectorAll('.card').length === 6 && d.getElementById('ver').textContent === 'Lodestar test', 'legacy lists the games');
  ok(d.querySelector('.card .name').textContent === 'Civ VII', 'legacy cards sorted by name');
  ok(d.querySelector('h1').textContent === 'Lodestar', 'legacy names Lodestar');
  ok(d.body.textContent.includes('Restart to play') && d.getElementById('restart-banner').textContent.includes('Restart the console once to play'), 'legacy shows the restart state');
  ok(!/=>|\blet\b|\bconst\b|`|fetch\(|showModal|<dialog/.test(fs.readFileSync(W + 'legacy.html', 'utf8').split('<script>')[1]), 'legacy script is ES5 without fetch or dialog');
  d.getElementById('nav-settings').click(); await tick();
  ok(d.getElementById('v-settings').className.includes('on') && d.getElementById('s-rsize').value === '5', 'legacy settings page with group 5');
  const lr = d.getElementById('s-rsize');
  lr.value = '15'; lr.onkeyup(); ok(lr.value === '10', 'legacy caps the restore group to 10');
  const lg = d.getElementById('s-size');
  ok(lg.onkeypress({ charCode: 98, preventDefault() {} }) === false && lg.onkeypress({ charCode: 52 }) !== false, 'legacy blocks a letter key, lets a digit through');
  ok(lg.getAttribute('inputmode') === 'numeric' && d.getElementById('s-rsize').getAttribute('inputmode') === 'numeric', 'legacy numeric keyboard on both fields');
  ok(lg.type === 'number' && d.getElementById('s-rsize').type === 'number', 'legacy fields are type=number');
  lg.value = '0'; reqs.length = 0; d.getElementById('s-save').click(); await tick();
  ok(reqs.length === 0 && d.body.textContent.includes('1 to 50'), 'legacy group size 0 refused');
  lg.value = '5';
  lr.value = '2'; reqs.length = 0;
  { const realConfirm = w.confirm, warnings = [];
    w.confirm = (text) => { warnings.push(text); return true; };
    d.getElementById('s-restore').click(); await tick();
    w.confirm = realConfirm;
    ok(warnings[0] && warnings[0].includes('ALL 3 games'), 'legacy move all warning counts only games whose files can move back'); }
  ok(reqs[0].body === 'restore_batch=2' && reqs[1].url === '/api/restore' && reqs[1].body === '', 'legacy move all: group 2 then restore all');
  d.getElementById('nav-settings').click(); await tick();
  d.getElementById('s-rsize').value = '1';
  d.getElementById('s-pick').click(); await tick();
  ok(d.getElementById('v-pick').className.includes('on') && d.querySelectorAll('#p-rows tr').length === 3 && !d.querySelector('#p-rows input[value="CUSA41712"]'),
    'legacy picker page with 3 games (in-place left out too)');
  const lb = d.querySelectorAll('#p-rows input'); lb[1].click();
  lb[2].click();
  ok(d.getElementById('p-info').textContent.includes('2 game(s) selected, removed from the library 1 at a time'), 'legacy picker counts and groups');
  reqs.length = 0; d.getElementById('p-go').click(); await tick();
  ok(reqs[1].body === 'title_ids=CUSA28732,CUSA34284', 'legacy selected restore sends title ids');
  d.getElementById('nav-log').click(); await tick();
  ok(d.getElementById('v-log').className.includes('on') && d.getElementById('log').textContent === 'a\nb', 'legacy log page');
  d.getElementById('l-back').click();
  d.querySelector('[data-g="CUSA00791"]').click();
  ok(d.getElementById('v-game').className.includes('on') && d.getElementById('g-name').textContent === 'N++',
    'legacy a cover opens the game page');
  ok(d.querySelector('#g-actions [data-a="restore"][data-t="CUSA00791"]') !== null &&
    d.getElementById('g-actions').textContent.includes('Nothing is deleted'), 'legacy game page offers restoring original files');
  {
    const game = GAMES.find((g) => g.title_id === 'CUSA00791');
    const previous = game.state;
    game.state = 'removed'; game.restore_pending = true;
    w.load(); await tick(); await tick();
    w.showGame(game.title_id);
    const action = d.querySelector('#g-actions [data-a="restore"]');
    ok(action && action.textContent === 'Retry restore' && !d.querySelector('#g-actions [data-a="mount"]'),
      'a partial restore offers retry and keeps Add off');
    game.state = previous; delete game.restore_pending;
    w.load(); await tick(); await tick();
  }
  w.showGame('CUSA00190');
  ok(d.querySelector('#g-actions [data-a="restore"]') === null, 'legacy not for a game installed on the console');
  w.showGame('CUSA41712');
  ok(d.querySelector('#g-actions [data-a="restore"]') === null, 'legacy not for a game used where it is');
  w.showGame('CUSA00069');
  ok(d.querySelector('#g-actions [data-a="restore"]') === null, 'legacy not for a game whose drive is away');
  w.showGame('CUSA00791');
  reqs.length = 0; d.querySelector('#g-actions [data-a="unmount"][data-t="CUSA00791"]').click(); await tick();
  ok(reqs[0].url === '/api/unmount?title_id=CUSA00791' && reqs[0].method === 'POST', 'legacy game action posts');
  ok(d.getElementById('restart-banner').style.display === 'block' && d.getElementById('restart-banner').textContent.includes('Moving Out 2'),
    'legacy shows the restart banner');
  ACTIVITY = { busy: true, phase: 'scanning', drive: 'usb0', done: 1, total: 4, title: '', title_id: '', group: 0, groups: 0, dlc_pending: [] };
  w.load(); await tick(); await tick();
  ok(d.getElementById('actbar').style.display === 'block' && d.getElementById('ab-text').textContent.includes('Scanning usb0'), 'legacy actbar shows the scan');
  ACTIVITY = { busy: true, phase: 'restoring', drive: 'internal storage', done: 1, total: 2, title: 'Old Game', title_id: 'CUSA00001', dlc_pending: [] };
  w.load(); await tick(); await tick();
  ok(d.getElementById('ab-text').textContent.includes('Old Game · internal storage'), 'legacy restore progress identifies the actual drive');
  ACTIVITY = { busy: false, phase: '', drive: '', title: '', title_id: '', done: 0, total: 0, group: 0, groups: 0, dlc_pending: [] };
  w.load(); await tick(); await tick();
  ok(d.getElementById('actbar').style.display === 'none', 'legacy actbar hides when idle');
  d.getElementById('nav-settings').click(); await tick(); await tick();
  ok(d.getElementById('s-dlc-mode') !== null && d.getElementById('s-dlc-mode').value === 'external' &&
    d.getElementById('s-internal') !== null && d.getElementById('s-internal').checked === true &&
    d.getElementById('s-dlcbig-row').hidden === true, 'legacy dlc_mode select, external; internal and big-DLC controls');
  d.getElementById('s-dlc-mode').value = 'internal';
  d.getElementById('s-dlc-mode').dispatchEvent(new w.Event('change'));
  ok(d.getElementById('s-dlcbig-row').hidden === false, 'legacy console-storage mode shows the big-add-ons switch');
  d.getElementById('s-dlcbig').checked = true;
  reqs.length = 0; d.getElementById('s-save').click(); await tick(); await tick();
  const lcfg = reqs.find(r => r.url === '/api/config' && r.method === 'POST');
  ok(lcfg && lcfg.body.includes('dlc_mode=internal&dlc=1&dlc_big=1&internal=1'),
    'legacy saves dlc_mode, dlc, dlc_big and internal: ' + (lcfg && lcfg.body));

  // --- REG-7 / REG-8: DB corruption banner in both panels (EN + ES) and no 2-minute auto-defaults copy
  DB_CORRUPT = true;
  DB_CORRUPT_REASON = 'marker present: app.db-corrupt';
  REPLY_LANG = 'es';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('dbcorrupt-banner').hidden === false &&
    d.getElementById('dbc-main').textContent.includes('Base del sistema marcada como dañada: no sigas registrando; reinicia/recupera antes de continuar') &&
    d.getElementById('dbc-detail').textContent.includes('app.db-corrupt'),
    'modern panel shows explicit Spanish DB corruption banner (REG-7)');
  ok(!d.getElementById('setupnote').textContent.includes('2 minutos'),
    'first-start Spanish notice does not claim automatic 2-minute default registration (REG-8)');
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('dbcorrupt-banner').style.display === 'block' &&
    d.getElementById('dbc-main').textContent.includes('Base del sistema marcada como dañada: no sigas registrando; reinicia/recupera antes de continuar') &&
    d.getElementById('dbc-detail').textContent.includes('app.db-corrupt'),
    'legacy panel shows explicit Spanish DB corruption banner (REG-7)');
  REPLY_LANG = 'en';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('dbcorrupt-banner').hidden === false &&
    d.getElementById('dbc-main').textContent.includes('System database flagged as damaged: do not keep registering; restart/recover before continuing'),
    'modern panel shows explicit English DB corruption banner (REG-7)');
  ok(!d.getElementById('setupnote').textContent.includes('2 minutes'),
    'first-start English notice does not claim automatic 2-minute default registration (REG-8)');
  DB_CORRUPT = false;
  DB_CORRUPT_REASON = '';
  REPLY_LANG = undefined;
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('dbcorrupt-banner').hidden === true, 'DB corruption banner stays hidden when healthy');
  ok(d.getElementById('coexist-banner').hidden === true, 'coexistence banner stays hidden when PS4Mount is absent');
  ok(d.getElementById('itemzflow-banner').hidden === true, 'itemzflow banner stays hidden when itemzflow is absent');

  // --- PANEL-17: itemzflow warning in both panels (EN + ES)
  ITEMZFLOW = true;
  REPLY_LANG = 'en';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('itemzflow-banner').hidden === false &&
    d.getElementById('izf-main').textContent.includes("itemzflow is installed. Its game scan or database repair can corrupt the console's game database while Lodestar games are added"),
    'modern panel shows the English itemzflow warning (PANEL-17)');
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('itemzflow-banner').style.display === 'block' &&
    d.getElementById('izf-main').textContent.includes("itemzflow is installed. Its game scan or database repair can corrupt the console's game database while Lodestar games are added"),
    'legacy panel shows the English itemzflow warning (PANEL-17)');
  REPLY_LANG = 'es';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('itemzflow-banner').hidden === false &&
    d.getElementById('izf-main').textContent.includes('itemzflow está instalado. Su escaneo de juegos o la reparación de la base de datos pueden corromper la base de datos de juegos de la consola'),
    'modern panel shows the Spanish itemzflow warning (PANEL-17)');
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('itemzflow-banner').style.display === 'block' &&
    d.getElementById('izf-main').textContent.includes('itemzflow está instalado. Su escaneo de juegos o la reparación de la base de datos pueden corromper la base de datos de juegos de la consola'),
    'legacy panel shows the Spanish itemzflow warning (PANEL-17)');
  ITEMZFLOW = false;
  REPLY_LANG = undefined;

  // --- PANEL-13: PS4Mount coexistence banner in both panels (EN + ES)
  COEXIST = { ps4mount_installed: true, ps4mount_autorun: true, ps4mount_state: true, auto_register_blocked: true, reasons: ['payload', 'autorun'] };
  REPLY_LANG = 'es';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('coexist-banner').hidden === false &&
    d.getElementById('cx-main').textContent.includes('PS4Mount sigue instalado o activo en AutoRun') &&
    d.getElementById('cx-detail').textContent.includes('Lodestar nunca borra archivos de PS4Mount') &&
    d.getElementById('cx-detail').textContent.includes('payload, autorun'),
    'modern panel shows Spanish PS4Mount coexistence banner (PANEL-13)');
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('coexist-banner').style.display === 'block' &&
    d.getElementById('cx-main').textContent.includes('PS4Mount sigue instalado o activo en AutoRun'),
    'legacy panel shows Spanish PS4Mount coexistence banner (PANEL-13)');
  REPLY_LANG = 'en';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('coexist-banner').hidden === false &&
    d.getElementById('cx-main').textContent.includes('PS4Mount is still installed or active in GoldHEN AutoRun') &&
    d.getElementById('cx-detail').textContent.includes('Lodestar never deletes PS4Mount files'),
    'modern panel shows English PS4Mount coexistence banner (PANEL-13)');
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('coexist-banner').style.display === 'block' &&
    d.getElementById('cx-main').textContent.includes('PS4Mount is still installed or active in GoldHEN AutoRun') &&
    d.getElementById('cx-use').style.display === 'none',
    'legacy panel shows English PS4Mount AutoRun coexistence banner without bypass button (PANEL-13)');

  // --- PANEL-13: friendly switch fallback when PS4Mount is installed WITHOUT AutoRun
  COEXIST = { ps4mount_installed: true, ps4mount_autorun: false, ps4mount_state: true, coexist_ack: false, can_ack: true, auto_register_blocked: true, detected: 'PS4Mount', reasons: ['PSMT00001'] };
  REPLY_LANG = 'es';
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('coexist-banner').hidden === false &&
    d.getElementById('cx-main').textContent.includes('Hemos detectado PS4Mount') &&
    d.getElementById('cx-use').hidden === false &&
    d.getElementById('cx-use').textContent === 'Usar Lodestar',
    'modern panel shows Spanish switch prompt and Usar Lodestar button when PS4Mount is installed without AutoRun (PANEL-13)');
  d.getElementById('cx-use').click();
  await tick();
  ok(reqs.some(r => r.method === 'POST' && r.url === '/api/config' && r.body === 'coexist_ack=1'),
    'modern panel Usar Lodestar button posts coexist_ack=1 to /api/config (PANEL-13)');
  REPLY_LANG = 'en';
  p = page('legacy.html', {}); ({ w, d, reqs } = p);
  await tick();
  ok(d.getElementById('coexist-banner').style.display === 'block' &&
    d.getElementById('cx-main').textContent.includes('PS4Mount is installed on this console') &&
    d.getElementById('cx-use').style.display === 'inline-block' &&
    d.getElementById('cx-use').textContent === 'Use Lodestar',
    'legacy panel shows English switch prompt and Use Lodestar button when installed without AutoRun (PANEL-13)');
  d.getElementById('cx-use').click();
  await tick();
  ok(reqs.some(r => r.method === 'POST' && r.url === '/api/config' && r.body === 'coexist_ack=1'),
    'legacy panel Use Lodestar button posts coexist_ack=1 to /api/config (PANEL-13)');
  COEXIST = { ps4mount_installed: false, ps4mount_autorun: false, ps4mount_state: false, auto_register_blocked: false, reasons: [] };
  REPLY_LANG = undefined;

  // --- PANEL-12: O(1) cover selection and preserved legacy scroll/focus on Back
  p = page('legacy.html', { suffix: '#app=1' }); ({ w, d, reqs } = p);
  await tick();
  {
    const cards = Array.from(d.querySelectorAll('#grid [data-g]'));
    ok(cards.length >= 2, 'legacy grid has multiple games for selection/scroll check');
    const second = cards[1];
    const secondId = second.getAttribute('data-g');
    let scrollHistory = [];
    w.scrollTo = (x, y) => { w.pageYOffset = y; scrollHistory.push(y); };
    w.pageYOffset = 420;
    second.click();
    await tick();
    ok(d.getElementById('v-game').className.includes('on'), 'clicking second cover opens game detail view');
    ok(scrollHistory[scrollHistory.length - 1] === 0, 'opening detail view scrolls to top');
    d.getElementById('g-back').click();
    await tick();
    ok(d.getElementById('v-games').className.includes('on'), 'Back returns to games view');
    ok(scrollHistory[scrollHistory.length - 1] === 420, 'Back restores saved scroll position in legacy panel');
    ok(d.activeElement && d.activeElement.getAttribute('data-g') === secondId,
      'Back restores controller focus to previously selected cover');
    ok(second.getAttribute('aria-pressed') === 'true' && cards[0].getAttribute('aria-pressed') === 'false',
      'O(1) selectCover keeps aria-pressed accurate on legacy panel');
  }
  p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
  await tick();
  {
    const cards = Array.from(d.querySelectorAll('#grid [data-g]'));
    ok(cards.length >= 2, 'modern grid has multiple games for O(1) selectCover check');
    w.selectCover(cards[1].getAttribute('data-g'));
    ok(cards[1].getAttribute('aria-pressed') === 'true' && cards[0].getAttribute('aria-pressed') === 'false',
      'O(1) selectCover sets new cover pressed and clears previous cover in modern panel');
    w.selectCover(cards[0].getAttribute('data-g'));
    ok(cards[0].getAttribute('aria-pressed') === 'true' && cards[1].getAttribute('aria-pressed') === 'false',
      'O(1) selectCover switches back cleanly without stale pressed state');
  }
  // --- Lodestar updates (UPDATE-1, UPDATE-2, UPDATE-6): nothing is checked on its own; the buttons
  // follow the payload's state, the panel app waits for a confirmation, and the text is in both languages
  {
    UPD = Object.assign({}, UPD_BASE); UPD_CHECK = UPD_NEWER;
    p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
    await tick();
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.getElementById('upd-state').textContent === 'Not checked yet.', 'updates: the settings say nothing is checked yet');
    ok(d.getElementById('upd-bin').hidden && d.getElementById('upd-app').hidden, 'updates: no Update or panel-app button before a check');
    ok(!reqs.some(r => /^https?:/.test(r.url)) && !reqs.some(r => r.method === 'POST' && r.url.indexOf('/api/update') === 0),
      'updates: opening the settings contacts nothing and starts no check (only the state is read)');
    d.getElementById('upd-check').click(); await tick(); await tick();
    ok(reqs.filter(r => r.url === '/api/update/check' && r.method === 'POST').length === 1, 'updates: a press sends one check to the payload');
    ok(d.getElementById('upd-state').textContent === 'Version 3.2.0 available', 'updates: a newer release reads "Version 3.2.0 available"');
    ok(!d.getElementById('upd-bin').hidden && d.getElementById('upd-bin').textContent === 'Update', 'updates: Update shows for a newer release');
    ok(d.getElementById('upd-page').getAttribute('href') === UPD_NEWER.release_url && !d.getElementById('upd-page').hidden,
      'updates: the release notes link goes to the release page');
    ok(!d.getElementById('upd-app').hidden, "updates: the release's panel app is offered as a separate step");
    w.__confirm = false;
    d.getElementById('upd-app-go').click(); await tick();
    ok(!reqs.some(r => r.url === '/api/update/app'), 'updates: the panel app is not installed unless confirmed');
    w.__confirm = true;
    d.getElementById('upd-app-go').click(); await tick(); await tick();
    ok(reqs.some(r => r.url === '/api/update/app' && r.method === 'POST'), 'updates: a confirmed panel app is queued');
    d.getElementById('upd-bin').click(); await tick(); await tick();
    ok(reqs.some(r => r.url === '/api/update/bin' && r.method === 'POST'), 'updates: Update sends the install to the payload');
    ok(d.getElementById('upd-state').textContent ===
      'Updated to 3.2.0. Restart the console (or reload the payload) to use it', 'updates: the restart line after an update');
    ok(d.getElementById('upd-bin').hidden, 'updates: Update is gone once the payload file is updated');
    // the payload refused the check: its reason shows; up to date reads with the running version
    UPD = Object.assign({}, UPD_BASE);
    UPD_CHECK = { state: 'error', message: 'the release has no lodestar-ps4.bin or SHA256SUMS, so it cannot be checked' };
    d.getElementById('upd-check').click(); await tick(); await tick();
    ok(d.getElementById('upd-state').textContent === 'Error: the release has no lodestar-ps4.bin or SHA256SUMS, so it cannot be checked',
      'updates: a failed check shows the reason');
    UPD = Object.assign({}, UPD_BASE);
    UPD_CHECK = { state: 'current', latest: '3.1.1', release_url: UPD_NEWER.release_url, app: { available: false, state: 'idle', message: '' } };
    d.getElementById('upd-check').click(); await tick(); await tick();
    ok(d.getElementById('upd-state').textContent === "You're up to date (3.1.1)", 'updates: the same version reads "You\'re up to date"');
    ok(d.getElementById('upd-bin').hidden && d.getElementById('upd-app').hidden, 'updates: nothing to install when up to date');
    // Spanish: the same states, and the box's own texts
    REPLY_LANG = 'es';
    UPD = Object.assign({}, UPD_BASE); UPD_CHECK = UPD_NEWER;
    p = page('index.html', { dialog: true }); ({ w, d, reqs } = p);
    await tick();
    d.getElementById('settingsbtn').click(); await tick(); await tick();
    ok(d.querySelector('#upd-box legend').textContent === 'Actualizaciones de Lodestar', 'updates: the box title in Spanish');
    ok(d.getElementById('upd-state').textContent === 'Sin comprobar todavía.', 'updates: "not checked yet" in Spanish');
    d.getElementById('upd-check').click(); await tick(); await tick();
    ok(d.getElementById('upd-state').textContent === 'Versión 3.2.0 disponible', 'updates: "Version 3.2.0 available" in Spanish');
    ok(d.getElementById('upd-check').textContent === 'Buscar actualizaciones' && d.getElementById('upd-bin').textContent === 'Actualizar',
      'updates: the buttons in Spanish');
    REPLY_LANG = undefined;
  }
})()
  /* jsdom keeps the windows' own timers: end the process, with the code ok() left */
  .then(() => process.exit(process.exitCode || 0), (e) => { console.error(e); process.exit(1); });
