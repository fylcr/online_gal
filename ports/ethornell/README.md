# Ethornell / BGI

Browser support is provided by the upstream WebAssembly release of
[`xmoezzz/ethornell-rs`](https://github.com/xmoezzz/ethornell-rs). The release
is pinned to the `pre-release` asset built from commit
`28c5294b80d554e6c7e6d49f6d16d9994b6bc66d`. Its ZIP digest is checked before
installation; each installed file is checked again before staging the Alpha build.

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

## Upstream host bridge

The release page's `main.js` is extended at build time with
[`onlinegal-bridge.js`](onlinegal-bridge.js). The bridge calls the upstream
`start(gameId, entries, font)` and forwards start, title, error, close, and pause
messages between the host and the worker. It preserves the upstream worker
ABI. When no game or system font can be selected automatically, the upstream
font button remains available in the frame.

The upstream release ZIP does not contain its license file. The pinned MPL-2.0
license is kept here as [`LICENSE`](LICENSE) and included beside the installed
WebAssembly assets. The upstream repository at the pinned commit provides the
source corresponding to the release; the bridge source remains in this
repository.

## Test fixture

The local fixture is `.test/test-game/bgi`. It contains a real BGI game with
`system.arc`, `data*.arc`, `sysgrp.arc`, and `sysprg.arc`; the full folder is
about 4.8 GiB. Game data is not part of this repository's engine package or
static output.
