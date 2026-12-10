# Updating Lodestar from the panel

Lodestar can update itself from the latest GitHub release, without FTP. Nothing is checked on its
own: the console contacts GitHub only when you press a button.

## Update

1. Open the panel at `http://<console IP>:8780` and go to **Settings**.
2. Press **Check for updates**.
3. If there is a newer release, the panel says **Version X available**. Press **Update**.
   - The new payload (`lodestar-ps4.bin`) is downloaded next to the file the console is running.
   - Its SHA-256 is checked against the release's `SHA256SUMS`. A mismatch, a cut download or a
     short file keeps your current file, and the panel says why.
   - The new file replaces the old one in one step, so there is always a working payload.
4. The panel says **Updated to X. Restart the console (or reload the payload) to use it.** The
   running payload is not replaced while it runs.
5. If the release also has the Lodestar panel app, the panel offers **Install the panel app** as a
   separate step. It asks before anything is downloaded. The app then goes to the console's installer
   queue, like **Send and install**; the log shows its steps.

If the panel cannot find the file the console is running (for example, when the payload is an ELF),
it uses `/data/payloads/lodestar-ps4.bin` and says so.

Full list of what is contacted: [PRIVACY.md](../PRIVACY.md). Rules behind this:
[specs/updates.md](../specs/updates.md).

## Checking a release by hand

Each release has a `SHA256SUMS` file with the SHA-256 of `lodestar-ps4.bin` and `lodestar-panel.pkg`,
written by the release workflow (`.github/workflows/build.yml`) from the same files it uploads:

```sh
sha256sum -c SHA256SUMS      # Linux; on macOS: shasum -a 256 -c SHA256SUMS
```

The panel only offers a release that has both `lodestar-ps4.bin` and `SHA256SUMS`.
