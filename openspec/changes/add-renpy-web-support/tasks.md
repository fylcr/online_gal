## 1. Ren'Py provider

- [x] 1.1 Probe complete extracted Ren'Py Web export roots and provide runtime evidence.
- [x] 1.2 Detect desktop Ren'Py roots and persist unavailable runtime status.
- [x] 1.3 Register the Web provider in normal builds and the Alpha allowlist.
- [x] 1.4 Keep imported Ren'Py files as Blob values in IndexedDB.

## 2. Ren'Py loading behavior

- [x] 2.1 Keep `game.zip` as a file when reopening Ren'Py sources; skip generic archive mounting so its contents are not eagerly enumerated before the official loader starts.
- [x] 2.2 Pass `game.zip` and large runtime assets to the iframe as Blob values. The iframe creates Blob URLs and routes Fetch/XHR through native browser APIs without converting the whole file to a JavaScript byte array.
- [x] 2.3 Keep the Ren'Py iframe on an opaque origin and validate parent messages by `event.source`.
- [x] 2.4 Validate the official Ren'Py Web export in a real browser and record game startup evidence. `.test/verify/web.log` reports `WEB_EXPORT_STARTED`, `title: 'Synthetic'`, `gameZip: true`, `Loading script...` and `SYNTHETIC RPA EXECUTED: ON DEMAND`.
- [x] 2.5 Validate the supplied desktop Ren'Py folder reports unavailable without starting it.

## 3. Alpha release

- [x] 3.1 Set the Alpha site display/version to `v0.0.4alpha` / `0.0.4-alpha` and include Ren'Py in its provider allowlist.
- [ ] 3.2 Publish immutable manager and diagnostics artifacts for `manager-v0.0.4-alpha-r1`.
- [ ] 3.3 Lock and verify the exact release artifacts in the Alpha channel.
- [ ] 3.4 Promote the reviewed lock commit to `main` and verify the production Pages deployment.

## Compatibility boundary

- The supplied `.test/test-game/renpy` layout is a desktop distribution; the browser cannot execute its native launcher or `.rpa` files.
- Runnable support in this release is limited to extracted official Ren'Py Web Application exports generated with Ren'Py's Build Web Application flow.
- Blob-backed native Fetch/XHR avoids a host-side whole-file copy. A real Edge browser run of an extracted Web export reached the game script and logged `SYNTHETIC RPA EXECUTED: ON DEMAND`; this validates the loading path and supplied fixture, not compatibility with every Ren'Py game or total decoded asset memory.
