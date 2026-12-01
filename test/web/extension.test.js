// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 gasb07
// The browser extension (extension/): what it takes from a download (common.js, run with a
// stand-in for the browser's API), and that every text it shows is in both languages.
const fs = require('fs');
const vm = require('vm');
const path = require('path');
const E = path.join(__dirname, '..', '..', 'extension') + '/';
const ok = (c, m) => { console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) process.exitCode = 1; };

const ctx = { chrome: { i18n: { getMessage: () => '' }, storage: { local: {} } }, URL, fetch: () => Promise.reject(new Error('no')) };
vm.createContext(ctx);
vm.runInContext(fs.readFileSync(E + 'common.js', 'utf8'), ctx);
const { kindOf, baseOf, lineOf, nameOf } = ctx;

// --- what goes to the console, and how
ok(kindOf('Game.pkg') === 'file' && kindOf('bundle.ZIP') === 'file' && kindOf('one.rar') === 'file', 'a pkg, a ZIP, a RAR of its own: sent at once');
ok(kindOf('g.part1.rar') === 'part' && kindOf('g.PART12.rar') === 'part' && kindOf('g.r00') === 'part' && kindOf('g.r123') === 'part',
  'the parts of a RAR (name.partN.rar, name.rNN): to the basket');
ok(kindOf('setup.exe') === '' && kindOf('page.html') === '' && kindOf('pkg') === '' && kindOf('') === '', 'anything else: left to the browser');
ok(baseOf('[SITE.COM]-Game.part2.rar') === '[site.com]-game' && baseOf('game.r01') === 'game' && baseOf('game.rar') === 'game',
  'the archive a part belongs to');
const direct = 'https://host.example/files/Game.part1.rar?token=x';
ok(lineOf(direct, 'Game.part1.rar') === direct, 'a link with the name in it goes as it is');
ok(lineOf('https://host.example/get?id=7', 'Game.pkg') === 'https://host.example/get?id=7 | Game.pkg', 'a link without it gets | and the name');
ok(lineOf('https://host.example/files/%5BSITE%5D-Game.pkg', '[SITE]-Game.pkg') === 'https://host.example/files/%5BSITE%5D-Game.pkg',
  'a name percent-encoded in the address is found');
ok(nameOf({ filename: '/home/u/Downloads/Game.pkg', url: 'https://x/y' }) === 'Game.pkg' &&
  nameOf({ filename: 'C:\\Users\\u\\Game.rar', url: 'https://x/y' }) === 'Game.rar', 'the name of a download from its file (Linux, Windows)');
ok(nameOf({ filename: '', url: 'https://x/a/Game%20One.part3.rar?t=1' }) === 'Game One.part3.rar', 'or from its address while it has none');

// --- texts: every one used is in English and Spanish
const en = JSON.parse(fs.readFileSync(E + '_locales/en/messages.json', 'utf8'));
const es = JSON.parse(fs.readFileSync(E + '_locales/es/messages.json', 'utf8'));
const src = ['popup.html', 'popup.js', 'background.js', 'relay.js', 'common.js', 'manifest.json'].map((f) => fs.readFileSync(E + f, 'utf8')).join('\n');
const used = new Set();
for (const m of src.matchAll(/data-msg="([A-Za-z]+)"|msg\('([A-Za-z]+)'|__MSG_([A-Za-z]+)__/g)) used.add(m[1] || m[2] || m[3]);
const missing = [...used].filter((k) => !en[k] || !es[k]);
ok(used.size > 20 && !missing.length, 'every text in both languages' + (missing.length ? ': missing ' + missing.join(', ') : ''));
ok(Object.keys(en).sort().join() === Object.keys(es).sort().join(), 'the same texts in English and Spanish');
const man = JSON.parse(fs.readFileSync(E + 'manifest.json', 'utf8'));
ok(man.manifest_version === 3 && man.background.scripts.join() === 'common.js,relay.js,background.js' &&
  /importScripts\('common\.js', 'relay\.js'\)/.test(fs.readFileSync(E + 'background.js', 'utf8')),
  'Chrome (service worker) and Firefox (scripts) load the same files in the same order');
ok(man.optional_host_permissions.length === 2 && !man.host_permissions, 'no site is reached without asking (only optional host permissions)');

// --- a refused or unreachable console must not cost the user the browser download
function backgroundCase(send, failSave) {
  const store = { host: 'ps4', dest: 'usb0', on: true, relay: false, basket: [], pin: '123456' };
  const calls = { cancel: 0, erase: 0, notify: [], requests: [] };
  const chrome = {
    i18n: { getMessage: (key) => key },
    storage: { local: {
      get: (defaults) => Promise.resolve(Object.assign({}, defaults, store)),
      set: (obj) => {
        if (failSave) return Promise.reject(new Error('storage full'));
        Object.assign(store, obj); return Promise.resolve();
      }
    } },
    downloads: {
      cancel: () => { calls.cancel++; return Promise.resolve(); },
      erase: () => { calls.erase++; return Promise.resolve(); },
      onDeterminingFilename: { addListener: () => {} },
      onCreated: { addListener: () => {} },
      onChanged: { addListener: () => {} }
    },
    notifications: { create: (x) => { calls.notify.push(x.message); } },
    action: { setBadgeText: () => {}, setBadgeBackgroundColor: () => {} },
    alarms: { create: () => {}, onAlarm: { addListener: () => {} } },
    runtime: { id: 'lodestar-test', getURL: () => 'moz-extension://lodestar-test/', onMessage: { addListener: () => {} } },
    declarativeNetRequest: { updateSessionRules: () => Promise.resolve() }
  };
  const c = {
    chrome, URL, console,
    fetch: (url, opts) => {
      calls.requests.push({ url: String(url), opts: opts || {} });
      if (String(url).indexOf('/api/links/add') >= 0) {
        if (send === 'down') return Promise.reject(new Error('no route'));
        return Promise.resolve({ ok: true, json: () => Promise.resolve(send === 'ok' ? { ok: true, message: 'taken' } : { ok: false, message: 'no room' }) });
      }
      return Promise.resolve({ ok: true, json: () => Promise.resolve({}) });
    }
  };
  vm.createContext(c);
  vm.runInContext(fs.readFileSync(E + 'common.js', 'utf8'), c);
  vm.runInContext(fs.readFileSync(E + 'relay.js', 'utf8'), c);
  vm.runInContext(fs.readFileSync(E + 'background.js', 'utf8'), c);
  return { c, calls, store };
}
async function directDownload(send) {
  const x = backgroundCase(send);
  const taken = await x.c.take({ id: 7, url: 'https://files.example/Game.pkg', finalUrl: 'https://files.example/Game.pkg' }, 'Game.pkg');
  return { taken, calls: x.calls };
}
(async () => {
  const refused = await directDownload('refused');
  ok(refused.taken === false && refused.calls.cancel === 0, 'a console refusal leaves the browser download alive');
  const down = await directDownload('down');
  ok(down.taken === false && down.calls.cancel === 0, 'an unreachable console leaves the browser download alive');
  const accepted = await directDownload('ok');
  ok(accepted.taken === true && accepted.calls.cancel === 1 && accepted.calls.erase === 1, 'an accepted direct download is cancelled here');
  const sentPin = accepted.calls.requests.find(r => r.url.indexOf('/api/links/add') >= 0);
  ok(sentPin && sentPin.opts.headers['X-Lodestar-PIN'] === '123456', 'the extension sends its configured PIN with panel writes');

  const relayCase = backgroundCase('ok');
  relayCase.c.relayPost('ps4', '/claim', null, '123456');
  const relayPin = relayCase.calls.requests.find(r => r.url.indexOf(':8781/claim') >= 0);
  ok(relayPin && relayPin.opts.headers['X-Lodestar-PIN'] === '123456', 'the extension sends its configured PIN with relay blocks');
  const part = backgroundCase('ok');
  const partTaken = await part.c.take({ id: 8, url: 'https://files.example/Game.part1.rar' }, 'Game.part1.rar');
  ok(partTaken === true && part.calls.cancel === 1, 'a RAR part still waits in the basket, not in the browser downloads');
  const race = backgroundCase('ok');
  await Promise.all([
    race.c.take({ id: 9, url: 'https://files.example/Game.part1.rar' }, 'Game.part1.rar'),
    race.c.take({ id: 10, url: 'https://files.example/Game.part2.rar' }, 'Game.part2.rar')
  ]);
  ok(race.store.basket.length === 2 && race.store.basket[0].name === 'Game.part1.rar' && race.store.basket[1].name === 'Game.part2.rar',
    'two RAR parts taken together both stay in the basket');
  const noStore = backgroundCase('ok', true);
  const noStoreTaken = await noStore.c.take({ id: 11, url: 'https://files.example/Game.part3.rar' }, 'Game.part3.rar');
  ok(noStoreTaken === false && noStore.calls.cancel === 0, 'if the basket cannot store a part, the browser download stays alive');
})().catch((e) => { ok(false, 'extension download regression test crashed: ' + e.message); });
