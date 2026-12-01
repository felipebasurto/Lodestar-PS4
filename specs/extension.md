# Browser extension spec

Governs: `extension/` and `test/web/extension.test.js`, `test/web/firefox.test.js`.
Sources: GitHub issue #6 (Firefox validation), the extension's threat model in
`test/web/extension.test.js`, and the transfer contract in `specs/ps4-native.md` (P4N-10).

## Purpose

The desktop browser extension moves browser downloads of packages and archives the user already
chose to Lodestar on their own console. It must work in Chromium browsers and in Firefox without
giving the extension access to sites before the user grants it.

## Rules

### EXT-1: Firefox loads the same Manifest V3 extension
Firefox installs the extension and runs its background logic. Where Firefox lacks
`downloads.onDeterminingFilename`, the `onCreated`/`onChanged` path still intercepts a download whose
final file name is a `.pkg`, `.zip` or `.rar`.
Check: test (external browser boundary). Test: `test/web/firefox.test.js`.
Source: GitHub issue #6.

### EXT-2: an accepted intercepted download leaves no browser copy
With sending enabled and a console destination chosen, an intercepted `.pkg`, `.zip` or `.rar`
download is sent to Lodestar's links API with the panel header. After Lodestar accepts it, the
browser download is cancelled and erased; a refusal or an unreachable console leaves it alive.
Check: test (network boundary and data-loss avoidance). Tests: `test/web/firefox.test.js`,
`test/web/extension.test.js`.
Source: P4N-10; GitHub issue #6.

### EXT-3: relay traffic is confined to this extension and looks like a browser download
When the user enables the relay, the extension claims console blocks, fetches exactly the requested
byte range, and returns the exact bytes to the console's relay port. Network rules that hide the
extension's Origin and present those fetches as document downloads apply only to requests initiated
by this extension outside a tab; they are never browser-wide.
Check: test (network security boundary; real Firefox regression). Test: `test/web/firefox.test.js`.
Source: GitHub issue #6; relay design in `extension/relay.js`.

### EXT-4: host access starts empty and is granted only through the browser's permission model
The extension declares its site access as optional host permissions. A fresh install has no optional
origin access. The console connection and the relay use the browser permissions API, and a grant is
visible to the extension without reloading it.
Check: test (browser permission/security boundary). Test: `test/web/firefox.test.js`.
Source: existing extension threat model (`test/web/extension.test.js`).

### EXT-5: parts of one RAR wait together, then go as one console download
A `name.partN.rar` or `name.rNN` download is not sent piecemeal. Once it is stored in the
extension basket its browser download is cancelled; the popup sends the stored lines together,
with the optional archive password in the panel password header. A basket save failure leaves the
browser download alive.
Check: test (ordering and data-loss avoidance). Tests: `test/web/firefox.test.js`,
`test/web/extension.test.js`.
Source: existing basket design in `extension/background.js`.


## Non-goals

- Intercepting non-HTTP(S) downloads or file types other than pkg, ZIP and RAR.
- Sending anything to a console before the user has typed its address and granted access.

## Open questions

- Whether Firefox's runtime permission prompt can be driven through its public WebDriver interface;
  the automated harness grants the same optional origins through Firefox's extension permission
  service in an isolated profile instead. (2026-12-01)
