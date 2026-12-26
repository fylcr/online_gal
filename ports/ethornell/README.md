# Ethornell / BGI

Browser support is provided by the upstream WebAssembly release of
[`xmoezzz/ethornell-rs`](https://github.com/xmoezzz/ethornell-rs). The release
is pinned to the `pre-release` asset built from commit
`28c5294b80d554e6c7e6d49f6d16d9994b6bc66d`. Its ZIP digest is checked before
installation; each installed file is checked again before staging the Alpha build.
The rolling release removed the original asset. A fresh install uses authenticated
`gh` to download the [original release job's artifact](https://github.com/xmoezzz/ethornell-rs/actions/runs/50940086756/artifacts/17498185318)
and verifies both the wrapper and the pinned ZIP. If the artifact has expired,
use `node ports/ethornell/install.mjs /path/to/ethornell-web.zip` with that same
pinned ZIP, not the latest rolling release.

## Install and run

`npm run build:alpha` runs the pinned installer automatically. To
install only the engine assets, run from the repository root:

```sh
npm run fetch:ethornell
```

The ignored directory `ports/ethornell/out/pre-release/` holds the installed
WebAssembly package. The app publishes it at
`/engines/ethornell/pre-release/`. When the release has not been installed, the
provider reports the engine as unavailable instead of claiming a page that
returns 404.

The library provider recognizes a root `system.arc` whose header is
`BURIKO ARC20`. The engine runs in the upstream worker page inside a same-origin
iframe. The host passes the original browser `Blob` references, so large `.arc`
files are read by range in the worker and are not copied wholesale into the
runtime. Directory imports keep their browser file handles; file imports use
Blob values stored in IndexedDB.

The Ethornell engine stores its in-game user files in its own `ethornell`
IndexedDB database; platform save-slot checkpoints are not available for this
runtime.

## Manual patches

Use **补丁** on an Ethornell card (or **管理补丁** in its context menu) to
select local BURIKO ARC20 or PackFile `.arc` files. Save to apply them on
the next launch. Files and the optional GBK setting are stored in IndexedDB
per library ID. Cancel leaves the old selection intact. Remove all selected
files and save to restore the original game view. Importing a game does not
trigger patch discovery.

- A patch named like a root archive updates only that archive, retaining
  untouched members. In particular, `system.arc` and `autoload.arc` may
  contain *different* `ipl._bp` scripts. For a standalone patch already
  present in the game directory, explicitly select **同名时也跨包覆盖** for
  that file to apply its overrides to other archives too.
- A separately named patch overrides matching resources across root archives
  and exposes new entries under its own archive name. Last selected wins;
  use **移到最后** to raise priority. The adapter reads only bounded indexes,
  building virtual ARC20 files from Blob slices without editing the source.
- GBK is a fallback for scenario strings, not a translation or a replacement
  for system font support. Windows launchers, DLLs and proprietary CPK
  packages are not native BGI archives and cannot be loaded by this adapter.

See the [Windows patch compatibility analysis](../../docs/ethornell-windows-patch-compatibility.md)
for the distinction between native dependencies, data overlays, and font coverage.

## Upstream host bridge

The release page's `main.js` is extended at build time with
[`onlinegal-bridge.js`](onlinegal-bridge.js). The standalone launcher stays
hidden from first paint. After a same-origin `ready` handshake the host sends
the existing library ID, game files and settings once. The bridge invokes
`start(gameId, entries, font)` without changing the worker ABI. Errors and
game close events go back to the host instead of reopening the launcher.
Only the library handles recovery of expired directory permissions.

Font selection prefers a previously saved font, then a font in the game's
root directory, then the bundled Noto Sans JP. It does not prompt for local
font access. The installer verifies and caches the fallback font separately
in `ports/ethornell/out/`; the Alpha manifest includes `NotoSansJP-Variable.ttf`,
its [OFL license](NotoSansJP-OFL.txt), and the upstream [MPL license](LICENSE).
See [third-party notices](../../THIRD_PARTY_NOTICES.md) for pinned sources.

## Test fixture

The local fixture is `.test/test-game/bgi`. It contains a real BGI game with
`system.arc`, `data*.arc`, `sysgrp.arc`, and `sysprg.arc`; the full folder is
about 4.8 GiB. Game data is not part of this repository's engine package or
static output.
