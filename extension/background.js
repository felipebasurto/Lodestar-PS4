/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Downloads of a pkg, a ZIP or a RAR go to the console instead of the computer: the
 * browser's download is cancelled and its address (after redirects, so a link that only
 * works once is not spent twice) sent to Lodestar. The parts of a RAR wait in the basket
 * until the popup sends them together, as one download. Chrome (and Brave, Edge) asks
 * through onDeterminingFilename, before its "Save as" window; Firefox has only onCreated. */
if (typeof importScripts === 'function') importScripts('common.js', 'relay.js');

function notify(text) {
  api.notifications.create({ type: 'basic', iconUrl: 'icons/icon128.png', title: msg('name'), message: text });
}

function badge(basket) {
  api.action.setBadgeText({ text: basket.length ? String(basket.length) : '' });
  api.action.setBadgeBackgroundColor({ color: '#ff6a13' });
}

function cancelDownload(id) {
  api.downloads.cancel(id).then(function () { return api.downloads.erase({ id: id }); }).catch(function (e) {
    console.log('cancel', e);
  });
}

var basketChain = Promise.resolve();

function basketTask(fn) {
  var run = basketChain.then(function () { return settings().then(fn); });
  basketChain = run.then(function () {}, function () {});
  return run;
}

/* Whether the download goes to the console (resolves true when the browser must not keep it).
 * A direct file is cancelled only after Lodestar accepts it: a refusal or an unreachable
 * console must not make the user lose the browser download. Basket parts are cancelled at
 * once because the basket itself is where they wait for the rest. */
function takeOne(item, name, kind, url) {
  return settings().then(function (s) {
    if (!s.on || !s.host || !s.dest) return false;
    console.log('to the console:', name, url);
    var line = lineOf(url, name);
    function finish(kind) {
      if (kind === 'file') {
        return sendLinks(s.host, s.dest, [line], '', s.pin).then(function (j) {
          notify(j.ok ? msg('sent', [name]) : msg('refused', [j.message || '?']));
          if (!j.ok) return false;
          cancelDownload(item.id);
          relayKick();
          return true;
        }, function (e) { notify(msg('unreachable', [s.host, e.message])); return false; });
      }
      return basketTask(function (now) {
        var basket = now.basket.filter(function (b) { return b.line !== line; });
        basket.push({ line: line, name: name, base: baseOf(name) });
        return save({ basket: basket }).then(function () { return basket; });
      }).then(function (basket) {
        /* the basket is the only place the part waits: cancel here only once it is stored */
        cancelDownload(item.id);
        badge(basket);
        notify(msg('kept', [name, String(basket.length)]));
        return true;
      }, function () { return false; });
    }
    /* name.rar is the first volume when its name.r00... are in the basket */
    if (kind === 'file' && /\.rar$/i.test(name))
      return basketTask(function (now) { return now.basket.some(function (b) { return b.base === baseOf(name); }); })
        .then(function (hasParts) { return finish(hasParts ? 'part' : 'file'); });
    return finish(kind);
  });
}

/* Downloads can arrive together. Basket reads and writes are serialized so two RAR
 * parts never overwrite each other, without making one console transfer block the rest. */
function take(item, name) {
  var kind = kindOf(name), url = item.finalUrl || item.url;
  if (!kind || !/^https?:/i.test(url)) return Promise.resolve(false);
  return takeOne(item, name, kind, url);
}

if (api.downloads.onDeterminingFilename) {
  /* the name the browser would give it is known here, before any window asks where */
  api.downloads.onDeterminingFilename.addListener(function (item, suggest) {
    var name = nameOf(item);
    if (!kindOf(name)) {
      suggest();
      return;
    }
    take(item, name).then(function (taken) { if (!taken) suggest(); }, function () { suggest(); });
    return true; /* suggest() comes later */
  });
} else {
  var waiting = {}; /* Firefox: downloads whose name is not known yet */
  api.downloads.onCreated.addListener(function (item) {
    var name = nameOf(item);
    if (kindOf(name) || item.filename) take(item, name);
    else waiting[item.id] = true;
  });
  api.downloads.onChanged.addListener(function (d) {
    if (!waiting[d.id] || !d.filename || !d.filename.current) return;
    delete waiting[d.id];
    api.downloads.search({ id: d.id }).then(function (items) {
      if (items[0]) take(items[0], nameOf(items[0]));
    });
  });
}

api.runtime.onMessage.addListener(function (m) { if (m === 'relay') relayKick(); });

settings().then(function (s) { badge(s.basket); });
