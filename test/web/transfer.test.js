// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the real panel with a local File, simulated console and explicit XHR events.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { JSDOM } = require('jsdom');

const web = process.env.PANEL_DIR || path.join(__dirname, '../../web');
const read = file => fs.readFileSync(path.join(web, file), 'utf8');
const html = read('index.html').replace('<!--LANG-->', () =>
  '<script>' + read('lang.js') + '\n' + read('shelf.js') + '</script>');
const dests = [{ id: 'usb0', label: 'USB 0', folder: '/mnt/usb0/Lodestar', free: 1e12 }];
const game = { ok: true, title: 'Test Game', title_id: 'CUSA00001', kind: 'game', dests };
const response = data => ({ ok: true, status: 200, json: async () => data });
function panel(check) {
  const uploads = [];
  const { window: w } = new JSDOM(html, {
    url: 'http://ps4:8780/', runScripts: 'dangerously', pretendToBeVisual: true,
    beforeParse(win) {
      win.HTMLDialogElement.prototype.showModal = function () { this.setAttribute('open', ''); };
      win.confirm = () => true;
      win.fetch = async (url, opts) => {
        if (url.startsWith('/api/check?size=')) return check(url, opts);
        if (url === '/api/games') return response({ version: 'test', games: [], drives: [] });
        if (url === '/api/config' || url === '/api/links') return response({});
        // Page-level error handling can swallow a rejected fetch.
        process.exitCode = 1;
        console.error('unexpected network request', url);
        throw Error('unexpected network request ' + url);
      };
      win.XMLHttpRequest = class {
        constructor() { this.upload = {}; }
        open(method, url) { this.url = url; }
        setRequestHeader() {}
        send(body) { this.body = body; uploads.push(this); }
        abort() { this.onabort(); }
      };
    }
  });
  const el = id => w.document.getElementById(id);
  el('sendbtn').click();
  const drop = files => el('drop').ondrop({ preventDefault() {}, dataTransfer: { files } });
  return { w, el, drop, uploads };
}

// Wait for an observable result, including when a FileReader completes on another turn.
function until(w, ready) {
  if (ready()) return Promise.resolve();
  return new Promise(resolve => {
    const observer = new w.MutationObserver(() => {
      if (ready()) { observer.disconnect(); resolve(); }
    });
    observer.observe(w.document.body, { childList: true, subtree: true, attributes: true });
  });
}

function timer() {
  const start = performance.now(), cpu = process.cpuUsage();
  return () => {
    const elapsed = process.cpuUsage(cpu);
    return { ms: +(performance.now() - start).toFixed(3), cpu_ms: (elapsed.user + elapsed.system) / 1000 };
  };
}

async function bench(bytes, size, count) {
  let total = 0, active = 0, peak = 0, checks = 0;
  const { w, el, drop, uploads } = panel(async (url, { body }) => {
    total += body.size;
    checks++;
    peak = Math.max(peak, ++active);
    await Promise.resolve();
    active--;
    return response(game);
  });
  try {
    // Share an immutable backing file across names to exclude fixture allocation from the run.
    const pkg = new w.File([bytes], 'source.pkg');
    const files = Array.from({ length: count }, (_, i) =>
      ({ name: i + '.pkg', size, slice: pkg.slice.bind(pkg) }));
    const end = timer();
    drop(files);
    await until(w, () => checks === count && !el('queue').querySelector('.st-wait'));
    const queue = end();
    assert.equal(el('queue').querySelectorAll('.st-ok').length, count);
    el('send-go').click();
    assert.equal(uploads[0].body, files[0]);
    const original = el('queue').lastElementChild;
    const finish = timer();
    for (let i = 1; i <= 100; ++i)
      uploads[0].upload.onprogress({ loaded: Math.floor(size * i / 100) });
    const progress = finish();
    assert.equal(el('queue').querySelector('progress').value, size);
    const preserved = original === el('queue').lastElementChild;
    const complete = timer();
    for (let i = 0; i < count; ++i) {
      assert.equal(uploads[i].body, files[i]);
      Object.assign(uploads[i], { status: 200, responseText: '{"ok":true}' }).onload();
    }
    const completions = complete();
    assert.equal(uploads.length, count);
    assert.equal(el('queue').querySelectorAll('.st-ok').length, count);
    console.log(JSON.stringify({ count, prefix: total / count, check_bytes: total, peak,
      queue, progress, completions, sibling_preserved: preserved }));
  } finally { await new Promise(setImmediate); w.close(); }
}

// PANEL-18. Include a large unrelated entry and an unaligned SFO length.
async function prefixes() {
  const requests = [];
  const { w, el, drop } = panel((url, opts) => {
    requests.push({ url, ...opts });
    return response(game);
  });
  const input = Buffer.alloc(5 << 20);
  input.writeUInt32BE(0x7f434e54);
  input.writeUInt32BE(3, 0x10);
  input.writeUInt32BE(10880, 0x18);
  for (const [i, id, offset, size] of [[0, 0x10, 8192, 2048], [1, 0x1000, 14672, 1076], [2, 0x1200, 65536, 1 << 20]]) {
    const p = 10880 + i * 32;
    input.writeUInt32BE(id, p);
    input.writeUInt32BE(offset, p + 16);
    input.writeUInt32BE(size, p + 20);
  }
  try {
    async function check(name, length, size = input.length) {
      const blob = new w.File([input.subarray(0, size)], name + '.pkg');
      const file = { name: blob.name, size, slice: blob.slice.bind(blob) };
      drop([file]);
      await until(w, () => !el('queue').querySelector('.st-wait'));
      const r = requests.pop();
      assert.equal(r.url, '/api/check?size=' + size);
      assert.equal(r.headers['X-Lodestar'], '1');
      assert.equal(r.body.size, length, name);
      const data = await new Promise((resolve, reject) => {
        const reader = new w.FileReader();
        reader.onload = () => resolve(Buffer.from(reader.result));
        reader.onerror = reject;
        reader.readAsArrayBuffer(r.body);
      });
      assert.deepEqual(data, input.subarray(0, length));
    }
    await check('compact layout', 15760);
    await check('large package', 15760, 30 * 2 ** 30);
    input.writeUInt32BE(123456, 10880 + 32 + 16);
    await check('later SFO', 123456 + 1088);
    await check('short file', 20000, 20000);
    input.writeUInt32BE(0xfffffff0, 10880 + 32 + 16);
    await check('large offset', 4 << 20);
    input.writeUInt32BE(1076, 10880 + 32 + 20);
    input.writeUInt32BE(14672, 10880 + 32 + 16);
    input.writeUInt32BE(32100, 10880 + 16);
    await check('keys after SFO', 34148);
    input.writeUInt32BE(0xfffffff0, 0x18);
    await check('unreadable table', 4 << 20);
    assert.equal(requests.length, 0);
  } finally { await new Promise(setImmediate); w.close(); }
}

async function batch() {
  const pending = [], started = [], signals = Array.from({ length: 4 }, () => Promise.withResolvers());
  const { w, el, drop, uploads } = panel((url, opts) => {
    const { promise, resolve } = Promise.withResolvers();
    pending.push(resolve);
    started.push(opts.body.size);
    signals[started.length - 1].resolve();
    return promise;
  });
  try {
    const files = [1, 2, 3, 4].map(n => new w.File([new Uint8Array(n)], n + '.pkg'));
    drop(files);
    await signals[1].promise;
    assert.deepEqual(started, [1, 2], 'only two workers');
    pending[0](response({ ...game, kind: 'update' }));
    await signals[2].promise;
    assert.ok(el('send-go').disabled, 'an early update must wait for its game');
    pending[1](response(game));
    await signals[3].promise;
    el('queue').children[2].querySelector('[data-rm]').click();
    pending[2](response({ ...game, dests: [] }));
    pending[3](response({ ok: false, error: 'refused' }));
    await until(w, () => !el('queue').querySelector('.st-wait'));
    assert.equal(el('dest').value, 'usb0');
    assert.equal(el('queue').children.length, 3);
    assert.match(el('queue').lastElementChild.textContent, /refused/);
    el('send-go').click();
    const [x] = uploads, sibling = el('queue').firstElementChild;
    assert.equal(x.body, files[1]);
    x.upload.onprogress({ loaded: 1 });
    assert.equal(el('queue').querySelector('progress').value, 1);
    assert.match(el('queue').textContent, /50%/);
    assert.equal(el('queue').firstElementChild, sibling);
    el('dest').dispatchEvent(new w.Event('change'));
    x.upload.onprogress({ loaded: 2 });
    assert.equal(el('queue').querySelector('progress').value, 2);
    assert.match(el('queue').textContent, /100%/);
    el('send-cancel').click();
    el('send-go').click();
    assert.equal(uploads[1].body, files[0]);
    x.upload.onprogress({ loaded: 2 });
    assert.equal(el('queue').querySelector('progress').value, 0);
    Object.assign(uploads[1], { status: 200, responseText: '{"ok":true}' }).onload();
    assert.equal(uploads.length, 2, 'never upload a failed check');
  } finally { await new Promise(setImmediate); w.close(); }
}

async function batchBoundary() {
  const { w, el, drop, uploads } = panel(() => response(game));
  try {
    const file = n => new w.File(['pkg'], n + '.pkg');
    drop([file(1), file(2)]);
    await until(w, () => !el('send-go').disabled);
    el('send-go').click();
    drop([file(3)]);
    await until(w, () => !el('queue').querySelector('.st-wait'));
    const last = el('queue').lastElementChild;
    for (let i = 0; i < 2; ++i)
      Object.assign(uploads[i], { status: 200, responseText: '{"ok":true}' }).onload();
    assert.equal(uploads.length, 2, 'new drops need their own Send');
    assert.equal(el('queue').lastElementChild, last);
    assert.ok(!el('send-go').disabled);
  } finally { await new Promise(setImmediate); w.close(); }
}

async function main() {
  if (process.argv[2] !== '--bench') {
    await prefixes();
    await batch();
    await batchBoundary();
    console.log('PANEL-18 package prefixes, scheduling, ordering, cancellation and progress hold');
    return;
  }
  const fd = fs.openSync(process.argv[3], 'r');
  const size = fs.fstatSync(fd).size;
  const bytes = Buffer.alloc(Math.min(size, 4 << 20));
  assert.equal(fs.readSync(fd, bytes), bytes.length);
  fs.closeSync(fd);
  for (const n of [21, 89])
    for (let i = 0; i < 3; i++) await bench(bytes, size, n);
}
main().catch(e => { console.error(e); process.exitCode = 1; });
