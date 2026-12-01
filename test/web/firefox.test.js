// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 gasb07
// EXT-1..EXT-5: the real extension in real Firefox, with a scripted local Lodestar-compatible API.
// Run with: npm run test:firefox. The browser and geckodriver are pinned local copies under
// test/web/.browser-cache; the browser profile is geckodriver's temporary one and is discarded.
const fs = require('fs');
const http = require('http');
const path = require('path');
const { spawn } = require('child_process');
const { ensureBrowser, run } = require('./firefox-browser');

const ROOT = path.join(__dirname, '..', '..');
const EXTENSION = path.join(ROOT, 'extension');
const CACHE = path.join(__dirname, '.browser-cache');
const ADDON_ID = 'lodestar-send@felipebasurto.github.io';
const CONSOLE_HOST = '127.0.0.1';
const CONSOLE_PORT = 8780;
const DEADLINE_MS = 15000;

const results = [];
function ok(condition, message) {
  results.push({ condition, message });
  console.log((condition ? 'ok   ' : 'FAIL ') + message);
  if (!condition) process.exitCode = 1;
}
function signal() {
  let resolve, reject;
  const promise = new Promise((res, rej) => { resolve = res; reject = rej; });
  return { promise, resolve, reject };
}
function deadline(promise, label) {
  let timer;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error(`timed out waiting for ${label}`)), DEADLINE_MS);
  });
  return Promise.race([promise, timeout]).finally(() => clearTimeout(timer));
}
function bodyOf(req) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    req.on('data', (chunk) => chunks.push(chunk));
    req.on('end', () => resolve(Buffer.concat(chunks)));
    req.on('error', reject);
  });
}
function listen(server, port) {
  return new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(port, CONSOLE_HOST, () => resolve(server.address().port));
  });
}
function closeServer(server) {
  if (server.closeAllConnections) server.closeAllConnections();
  server.close();
}

function harness() {
  const events = {
    dests: signal(), links: signal(), claim: signal(), put: signal(),
    linksAdd: [], erased: [], file: []
  };
  const state = { filePort: 0, claimGiven: false, hangingDownloads: new Set(), fileLog: [], unexpectedLinksAdd: [] };

  function waitLinkAdd() {
    const s = signal(); events.linksAdd.push(s); return s.promise;
  }
  function waitErased() {
    const s = signal(); events.erased.push(s); return s.promise;
  }
  function waitFile(path) {
    const s = signal(); s.path = path; events.file.push(s); return s.promise;
  }
  function record(waiters, value) {
    for (const waiter of waiters.splice(0)) waiter.resolve(value);
  }

  const consoleServer = http.createServer(async (req, res) => {
    const url = new URL(req.url, `http://${CONSOLE_HOST}`);
    const body = await bodyOf(req);
    const rec = {
      method: req.method, path: url.pathname, query: Object.fromEntries(url.searchParams),
      headers: req.headers, body
    };
    if (req.method === 'GET' && url.pathname === '/api/dests') {
      events.dests.resolve(rec);
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ dests: [{ id: 'usb0', label: 'USB 0', folder: 'Lodestar', free: 1000 }] }));
    } else if (req.method === 'GET' && url.pathname === '/api/links') {
      events.links.resolve(rec);
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ relay_port: state.relayPort, jobs: [] }));
    } else if (req.method === 'POST' && url.pathname === '/api/links/add') {
      rec.respond = () => {
        res.writeHead(200, { 'content-type': 'application/json' });
        res.end(JSON.stringify({ ok: true, message: 'queued' }));
      };
      if (events.linksAdd.length) {
        record(events.linksAdd, rec);
      } else {
        state.unexpectedLinksAdd.push(rec);
        rec.respond();
      }
    } else if (req.method === 'GET' && url.pathname === '/harness/erased') {
      record(events.erased, rec);
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end('{}');
    } else {
      res.writeHead(404, { 'content-type': 'application/json' });
      res.end('{}');
    }
  });

  const relayServer = http.createServer(async (req, res) => {
    const url = new URL(req.url, `http://${CONSOLE_HOST}`);
    const body = await bodyOf(req);
    const rec = {
      method: req.method, path: url.pathname, query: Object.fromEntries(url.searchParams),
      headers: req.headers, body
    };
    if (req.method === 'POST' && url.pathname === '/claim') {
      events.claim.resolve(rec);
      res.writeHead(200, { 'content-type': 'application/json' });
      if (!state.claimGiven) {
        state.claimGiven = true;
        res.end(JSON.stringify({
          job: 7, vol: 1, block: 0,
          url: `http://${CONSOLE_HOST}:${state.filePort}/block.bin`, from: 4, to: 12
        }));
      } else {
        res.end(JSON.stringify({ idle: true }));
      }
    } else if (req.method === 'POST' && url.pathname === '/put') {
      events.put.resolve(rec);
      res.writeHead(200).end('');
    } else if (req.method === 'POST' && url.pathname === '/drop') {
      res.writeHead(200).end('');
    } else {
      res.writeHead(404).end('');
    }
  });

  const payloads = {
    'game.pkg': Buffer.from('PKG-TEST-DATA-0123456789'),
    'game.zip': Buffer.from('ZIP-TEST-DATA-0123456789'),
    'game.rar': Buffer.from('RAR-TEST-DATA-0123456789'),
    'Game.part1.rar': Buffer.from('RAR-PART-1-0123456789'),
    'Game.part2.rar': Buffer.from('RAR-PART-2-0123456789')
  };
  const fileServer = http.createServer((req, res) => {
    const url = new URL(req.url, `http://${CONSOLE_HOST}`);
    const seen = { method: req.method, path: url.pathname, headers: req.headers };
    state.fileLog.push(seen);
    for (let i = events.file.length - 1; i >= 0; i--) {
      if (events.file[i].path === url.pathname) events.file.splice(i, 1)[0].resolve(seen);
    }
    if (url.pathname === '/') {
      res.writeHead(200, { 'content-type': 'text/html' });
      res.end('<!doctype html><a id="pkg" href="/get?id=pkg">pkg</a><a id="zip" href="/game.zip">zip</a><a id="rar" href="/game.rar">rar</a><a id="part1" href="/Game.part1.rar">part1</a><a id="part2" href="/Game.part2.rar">part2</a>');
      return;
    }
    if (url.pathname === '/block.bin') {
      const all = Buffer.from('abcdefghijklmnopqrstuvwxyz');
      const match = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range || '');
      if (!match) { res.writeHead(400).end('missing range'); return; }
      const from = Number(match[1]);
      const to = Number(match[2]) + 1;
      res.writeHead(206, {
        'content-type': 'application/octet-stream',
        'content-range': `bytes ${from}-${to - 1}/${all.length}`
      });
      res.end(all.subarray(from, to));
      return;
    }
    const name = url.pathname === '/get' && url.searchParams.get('id') === 'pkg' ? 'game.pkg' : url.pathname.slice(1);
    if (!payloads[name]) { res.writeHead(404).end('not found'); return; }
    res.writeHead(200, {
      'content-type': 'application/octet-stream',
      'content-disposition': `attachment; filename="${name}"`,
      'content-length': payloads[name].length
    });
    /* a pkg is large: hold the transfer open so acceptance, cancellation and erasure are ordered */
    state.hangingDownloads.add(res);
    res.on('close', () => state.hangingDownloads.delete(res));
    res.write(payloads[name].subarray(0, 1));
  });

  return { events, state, consoleServer, relayServer, fileServer, waitLinkAdd, waitErased, waitFile };
}

async function startGeckodriver(geckodriver) {
  const child = spawn(geckodriver, ['--port', '0', '--allow-system-access'], { stdio: ['ignore', 'pipe', 'pipe'] });
  const ready = signal();
  let output = '';
  child.stdout.on('data', (chunk) => {
    output += chunk;
    const match = /Listening on 127\.0\.0\.1:(\d+)/.exec(output);
    if (match) ready.resolve(Number(match[1]));
  });
  child.stderr.on('data', (chunk) => { output += chunk; });
  child.once('error', ready.reject);
  child.once('exit', (code) => { if (code) ready.reject(new Error(`geckodriver exited ${code}: ${output}`)); });
  const port = await deadline(ready.promise, 'geckodriver startup');
  return { child, port };
}

async function main() {
  const browser = await ensureBrowser(CACHE);
  console.log(`firefox artifact: ${browser.method}, Firefox ${browser.version}`);

  const zipPath = path.join(CACHE, 'lodestar-extension.zip');
  fs.mkdirSync(CACHE, { recursive: true });
  fs.rmSync(zipPath, { force: true });
  await run('zip', ['-qr', zipPath, '.'], { cwd: EXTENSION });

  const h = harness();
  const downloadDir = path.join(CACHE, 'downloads');
  fs.rmSync(downloadDir, { recursive: true, force: true });
  fs.mkdirSync(downloadDir, { recursive: true });

  await listen(h.consoleServer, CONSOLE_PORT);
  h.state.relayPort = await listen(h.relayServer, 0);
  h.state.filePort = await listen(h.fileServer, 0);

  const driver = await startGeckodriver(browser.geckodriver);
  let sessionId = null;
  let firefoxPid = 0;

  async function command(method, endpoint, body) {
    const response = await fetch(`http://127.0.0.1:${driver.port}${endpoint}`, {
      method, headers: { 'content-type': 'application/json' }, body: body ? JSON.stringify(body) : undefined
    });
    const text = await response.text();
    let json;
    try { json = JSON.parse(text); } catch { json = { raw: text }; }
    if (!response.ok) throw new Error(`${method} ${endpoint}: ${response.status} ${JSON.stringify(json)}`);
    return json.value;
  }
  const wd = (method, suffix, body) => command(method, `/session/${sessionId}${suffix}`, body);
  const execute = (script, async = false) => wd('POST', `/execute/${async ? 'async' : 'sync'}`, { script, args: [] });
  const context = (name) => wd('POST', '/moz/context', { context: name });
  async function element(css) {
    const found = await wd('POST', '/elements', { using: 'css selector', value: css });
    if (!found.length) throw new Error(`element not found: ${css}`);
    return found[0][Object.keys(found[0])[0]];
  }
  async function click(css) { await wd('POST', `/element/${await element(css)}/click`, {}); }
  async function type(css, text) { await wd('POST', `/element/${await element(css)}/value`, { text, value: [...text] }); }
  async function waitBasket(count) {
    const text = await deadline(execute(`const done=arguments[arguments.length-1]; let finished=false; function read(){ browser.storage.local.get({basket:[]}).then(s=>{ if(!finished && s.basket.length===${count}){ finished=true; done(JSON.stringify(s.basket)); } }); } browser.storage.onChanged.addListener((changes,area)=>{ if(area==='local' && changes.basket) read(); }); read();`, true), `basket of ${count} RAR parts`);
    return JSON.parse(text);
  }

  try {
    const session = await command('POST', '/session', { capabilities: { alwaysMatch: { browserName: 'firefox', 'moz:firefoxOptions': {
      binary: browser.firefoxBinary,
      args: ['-headless'],
      prefs: {
        'browser.download.folderList': 2,
        'browser.download.dir': downloadDir,
        'browser.download.useDownloadDir': true,
        'browser.download.alwaysOpenPanel': false,
        'browser.download.manager.showWhenStarting': false,
        'browser.shell.checkDefaultBrowser': false,
        'datareporting.healthreport.uploadEnabled': false,
        'toolkit.telemetry.enabled': false,
        'xpinstall.signatures.required': false
      }
    } } } });
    sessionId = session.sessionId;
    firefoxPid = session.capabilities['moz:processID'];
    ok(session.capabilities.browserVersion === '161.0', `EXT-1: real Firefox ${session.capabilities.browserVersion}, geckodriver ${session.capabilities['moz:geckodriverVersion']}`);

    const installed = await wd('POST', '/moz/addon/install', { path: zipPath, temporary: true });
    ok(installed === ADDON_ID, 'EXT-1: the unmodified extension installs in Firefox');

    await context('chrome');
    const uuidMap = await execute(`return Services.prefs.getStringPref('extensions.webextensions.uuids','{}')`);
    await context('content');
    const uuid = JSON.parse(uuidMap)[ADDON_ID];
    ok(!!uuid, 'EXT-1: Firefox gives the extension a moz-extension origin');
    const popupUrl = `moz-extension://${uuid}/popup.html`;

    await wd('POST', '/url', { url: popupUrl });
    const apiSurface = await execute(`return ['onCreated','onChanged','onErased','cancel','erase','search'].map(k=>k+':'+(browser.downloads&&browser.downloads[k]?typeof browser.downloads[k]:'missing')).join(',') + '|onDeterminingFilename:' + (browser.downloads&&browser.downloads.onDeterminingFilename?'present':'missing') + '|permissions:' + (browser.permissions?typeof browser.permissions.request:'missing') + '|dnr:' + (browser.declarativeNetRequest?typeof browser.declarativeNetRequest.updateSessionRules:'missing')`);
    ok(apiSurface.includes('onCreated:object') && apiSurface.includes('onChanged:object') && apiSurface.includes('onErased:object') &&
      apiSurface.includes('permissions:function') && apiSurface.includes('dnr:function'),
      'EXT-1: Firefox downloads, permissions and declarativeNetRequest APIs are available');
    ok(apiSurface.includes('onDeterminingFilename:missing'), 'EXT-1: Firefox uses the onCreated/onChanged fallback (no onDeterminingFilename)');

    const initialPermissions = JSON.parse(await execute(`const done=arguments[arguments.length-1]; browser.permissions.getAll().then(x=>done(JSON.stringify(x)))`, true));
    ok(Array.isArray(initialPermissions.origins) && initialPermissions.origins.length === 0, 'EXT-4: a fresh install has no optional host access');

    await context('chrome');
    const granted = JSON.parse(await execute(`const {ExtensionPermissions}=ChromeUtils.importESModule('resource://gre/modules/ExtensionPermissions.sys.mjs'); const {ExtensionParent}=ChromeUtils.importESModule('resource://gre/modules/ExtensionParent.sys.mjs'); const ext=ExtensionParent.GlobalManager.extensionMap.get('${ADDON_ID}'); const done=arguments[arguments.length-1]; ExtensionPermissions.add('${ADDON_ID}',{origins:['http://*/*','https://*/*'],permissions:[],data_collection:[]},ext).then(()=>ExtensionPermissions.get('${ADDON_ID}')).then(x=>done(JSON.stringify(x)))`, true));
    await context('content');
    ok(granted.origins.includes('http://*/*') && granted.origins.includes('https://*/*'), 'EXT-4: optional host origins can be granted in Firefox');

    const seenPermissions = JSON.parse(await execute(`const done=arguments[arguments.length-1]; browser.permissions.getAll().then(x=>done(JSON.stringify(x)))`, true));
    ok(seenPermissions.origins.includes('http://*/*') && seenPermissions.origins.includes('https://*/*'), 'EXT-4: the permission grant is visible without reloading the extension');

    await type('#host', CONSOLE_HOST);
    await click('#test');
    await deadline(h.events.dests.promise, 'console destination request');
    const connectStatus = await deadline(execute(`const done=arguments[arguments.length-1]; const el=document.getElementById('hstatus'); if (el.textContent === 'Connected to Lodestar') done(el.textContent); new MutationObserver(()=>{ if (el.textContent === 'Connected to Lodestar') done(el.textContent); }).observe(el,{childList:true,characterData:true,subtree:true});`, true), 'popup connection status');
    ok(connectStatus === 'Connected to Lodestar', 'EXT-4: popup connects to a no-CORS local console API after the grant');

    await click('#relay');
    const claim = await deadline(h.events.claim.promise, 'relay claim');
    ok(claim.headers['x-lodestar'] === '1', 'EXT-3: relay claim carries the Lodestar relay header');
    const put = await deadline(h.events.put.promise, 'relay block upload');
    ok(put.query.job === '7' && put.query.vol === '1' && put.query.block === '0' && put.body.equals(Buffer.from('efghijkl')),
      'EXT-3: the browser returns the exact relay block bytes to the console');
    const blockRequest = h.state.fileLog.find((entry) => entry.path === '/block.bin');
    ok(blockRequest && blockRequest.headers.range === 'bytes=4-11', 'EXT-3: the browser requests exactly the claimed byte range');

    const dnrRules = JSON.parse(await execute(`const done=arguments[arguments.length-1]; browser.declarativeNetRequest.getSessionRules().then(x=>done(JSON.stringify(x)))`, true));
    ok(dnrRules.length === 2, 'EXT-3: both relay network-header rules are accepted by Firefox');
    ok(blockRequest && blockRequest.headers['sec-fetch-dest'] === 'document' && !blockRequest.headers.origin,
      'EXT-3: the relay block fetch carries browser-download headers, not extension Origin');
    ok(dnrRules.every((rule) => rule.condition.tabIds && rule.condition.tabIds.includes(-1) && rule.condition.initiatorDomains && rule.condition.initiatorDomains.length === 1),
      'EXT-3: the header rules stay confined to this extension outside tabs');

    const expectations = {
      pkg: `http://${CONSOLE_HOST}:${h.state.filePort}/get?id=pkg | game.pkg`,
      zip: `http://${CONSOLE_HOST}:${h.state.filePort}/game.zip`,
      rar: `http://${CONSOLE_HOST}:${h.state.filePort}/game.rar`
    };
    for (const kind of ['pkg', 'zip', 'rar']) {
      await wd('POST', '/url', { url: `http://${CONSOLE_HOST}:${h.state.filePort}/` });
      const addWait = h.waitLinkAdd();
      await click('#' + kind);
      const add = await deadline(addWait, `${kind} interception`);
      ok(add.method === 'POST' && add.query.dest === 'usb0' && add.headers['x-lodestar'] === '1' && add.body.toString() === expectations[kind],
        `EXT-2: a ${kind.toUpperCase()} download is intercepted and sent to the console`);

      await wd('POST', '/url', { url: popupUrl });
      const erasedWait = h.waitErased();
      await execute(`window.erasedIds=[]; browser.downloads.onErased.addListener(id=>fetch('http://${CONSOLE_HOST}:${CONSOLE_PORT}/harness/erased?id='+encodeURIComponent(id)+'&tag=${kind}')); return 'ready'`);
      add.respond();
      const erased = await deadline(erasedWait, `${kind} browser download erasure`);
      ok(erased.query.tag === kind && !!erased.query.id, `EXT-2: the accepted ${kind.toUpperCase()} download is erased from Firefox`);
    }
    const partLines = [
      `http://${CONSOLE_HOST}:${h.state.filePort}/Game.part1.rar`,
      `http://${CONSOLE_HOST}:${h.state.filePort}/Game.part2.rar`
    ];
    for (const n of [1, 2]) {
      await wd('POST', '/url', { url: `http://${CONSOLE_HOST}:${h.state.filePort}/` });
      const fileWait = h.waitFile(`/Game.part${n}.rar`);
      await click('#part' + n);
      await deadline(fileWait, `Game.part${n}.rar download request`);
      await wd('POST', '/url', { url: popupUrl });
      const basket = await waitBasket(n);
      ok(basket.length === n && basket.every((entry, i) => entry.name === `Game.part${i + 1}.rar` && entry.line === partLines[i] && entry.base === 'game'),
        `EXT-5: RAR part ${n} waits in the extension basket with its original link`);
    }
    ok(h.state.unexpectedLinksAdd.length === 0, 'EXT-5: RAR parts are not sent to the console piecemeal');

    await type('#pw', 'a b&cñ');
    const basketSend = h.waitLinkAdd();
    await click('#send');
    const basketAdd = await deadline(basketSend, 'basket console send');
    ok(basketAdd.method === 'POST' && basketAdd.query.dest === 'usb0' && basketAdd.headers['x-lodestar'] === '1' &&
      basketAdd.headers['x-lodestar-password'] === 'a%20b%26c%C3%B1' && basketAdd.body.toString() === partLines.join('\n'),
      'EXT-5: the basket sends both RAR parts together with the password header');
    basketAdd.respond();
    const clearedBasket = await waitBasket(0);
    ok(clearedBasket.length === 0, 'EXT-5: an accepted basket is cleared');

    ok(fs.readdirSync(downloadDir).length === 0, 'EXT-2: no intercepted browser copy remains in the Firefox download folder');
  } finally {
    if (sessionId) {
      try { await wd('DELETE', ''); } catch (e) { /* cleanup continues */ }
    }
    if (firefoxPid) {
      try { process.kill(firefoxPid, 0); process.kill(firefoxPid, 'SIGTERM'); } catch (e) { /* already gone */ }
    }
    driver.child.kill();
    for (const response of h.state.hangingDownloads) response.destroy();
    closeServer(h.consoleServer);
    closeServer(h.relayServer);
    closeServer(h.fileServer);
  }
}

main().then(() => {
  if (!results.length) ok(false, 'firefox validation ran no assertions');
  if (process.exitCode) process.exit(process.exitCode);
}).catch((error) => {
  ok(false, `firefox validation crashed: ${error.message}`);
  process.exit(1);
});
