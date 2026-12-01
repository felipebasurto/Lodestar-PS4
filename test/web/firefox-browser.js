// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 gasb07
// Local, pinned Firefox/geckodriver artifacts for firefox.test.js. They are unpacked in
// test/web/.browser-cache and never touch the person's browser or profile.
const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { execFile } = require('child_process');

const FIREFOX_VERSION = '161.0';
const GECKODRIVER_VERSION = '0.37.1';
const MAC_FIREFOX_SHA256 = '18f398ada9ba9faa5458dc01c2a68fc7df35517283be2e7a421a0867c5f47f83';
const MAC_GECKODRIVER_SHA256 = 'd02b3f7003f999caf90974a2ef5da0286c05d01cee19112c86846d759fdba4f5';

function run(file, args, opts) {
  return new Promise((resolve, reject) => {
    execFile(file, args, opts || {}, (error, stdout, stderr) => {
      if (error) reject(new Error(`${file} ${args.join(' ')}: ${stderr || error.message}`));
      else resolve(stdout);
    });
  });
}

function sha256(file) {
  return crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');
}

async function download(url, dest, expected) {
  const tmp = dest + '.download';
  if (fs.existsSync(dest) && sha256(dest) === expected) return;
  const response = await fetch(url);
  if (!response.ok) throw new Error(`download failed ${response.status}: ${url}`);
  fs.writeFileSync(tmp, Buffer.from(await response.arrayBuffer()));
  const actual = sha256(tmp);
  if (actual !== expected) {
    fs.unlinkSync(tmp);
    throw new Error(`sha256 mismatch for ${url}: got ${actual}`);
  }
  fs.renameSync(tmp, dest);
}

function launcherScript() {
  return `#!/bin/bash
APP="$(cd "$(dirname "$0")" && pwd)/Firefox.app"
if [ "$1" = "--version" ]; then
  exec "$APP/Contents/MacOS/firefox" --version
fi
envargs=()
while IFS='=' read -r name value; do
  case "$name" in
    MOZ_*|MARIONETTE_*|XPCOM_*|NSPR_*) envargs+=(--env "$name=$value") ;;
  esac
done < <(env)
exec open -W -n -a "$APP" "\${envargs[@]}" --args "$@"
`;
}

async function ensureMac(cache) {
  fs.mkdirSync(cache, { recursive: true });
  const dmg = path.join(cache, `Firefox ${FIREFOX_VERSION}.dmg`);
  const geckoTgz = path.join(cache, `geckodriver-v${GECKODRIVER_VERSION}-macos.tar.gz`);
  const app = path.join(cache, 'Firefox.app');
  const geckodriver = path.join(cache, 'geckodriver');
  const launcher = path.join(cache, 'firefox-ls');

  await download(`https://download-installer.cdn.mozilla.net/pub/firefox/releases/${FIREFOX_VERSION}/mac/en-US/Firefox%20${FIREFOX_VERSION}.dmg`, dmg, MAC_FIREFOX_SHA256);
  await download(`https://github.com/mozilla/geckodriver/releases/download/v${GECKODRIVER_VERSION}/geckodriver-v${GECKODRIVER_VERSION}-macos.tar.gz`, geckoTgz, MAC_GECKODRIVER_SHA256);

  if (!fs.existsSync(geckodriver)) await run('tar', ['-xzf', geckoTgz, '-C', cache]);
  fs.chmodSync(geckodriver, 0o755);

  if (!fs.existsSync(app)) {
    const mount = path.join(cache, 'dmg-mount');
    fs.mkdirSync(mount, { recursive: true });
    let attached = false;
    try {
      await run('hdiutil', ['attach', '-nobrowse', '-readonly', '-mountpoint', mount, dmg]);
      attached = true;
      await run('cp', ['-R', path.join(mount, 'Firefox.app'), cache]);
    } finally {
      if (attached) await run('hdiutil', ['detach', mount]);
    }
  }

  fs.writeFileSync(launcher, launcherScript(), { mode: 0o755 });
  return { firefoxBinary: launcher, geckodriver, version: FIREFOX_VERSION, method: `pinned macOS DMG copy, geckodriver ${GECKODRIVER_VERSION}` };
}

async function ensureBrowser(root) {
  if (process.env.LODESTAR_FIREFOX && process.env.LODESTAR_GECKODRIVER) {
    return {
      firefoxBinary: process.env.LODESTAR_FIREFOX,
      geckodriver: process.env.LODESTAR_GECKODRIVER,
      version: 'external',
      method: 'LODESTAR_FIREFOX/LODESTAR_GECKODRIVER binaries'
    };
  }
  if (os.platform() !== 'darwin') {
    throw new Error('automatic Firefox download is currently implemented for macOS; set LODESTAR_FIREFOX and LODESTAR_GECKODRIVER to isolated test binaries');
  }
  return ensureMac(root);
}

module.exports = { ensureBrowser, run };
