# Ren'Py Web runtime

The Alpha build stages the official Ren'Py Web runtime `8.6.2` for the lazy `renpy` engine. It accepts the pinned Web zip from [renpy.org](https://www.renpy.org/dl/8.6.2/renpy-8.6.2-web.zip), verifies the archive SHA-256 and each selected file, then installs `index.html`, `renpy-pre.js`, `renpy.js`, `renpy.data.deflate`, `renpy.wasm.deflate` and the license under `ports/renpy/out/8.6.2-web/`.

The two large binaries retain the upstream ZIP's raw DEFLATE streams. This reduces their combined transfer from 37.9 MB to 11.7 MB. The installer checks both compressed and decoded sizes and SHA-256 digests. Only the desktop adapter inflates these engine assets with `DecompressionStream('deflate-raw')`; local game files are paged separately.

Run the reproducible installer or Alpha build from the repository root:

```sh
node ports/renpy/install.mjs
npm run build:alpha
```

A verified local copy of the official zip can be passed to the installer for offline builds:

```sh
node ports/renpy/install.mjs path/to/renpy-8.6.2-web.zip
```

The runtime files are not committed. The Alpha staging script copies the verified install into `dist/alpha-engines/renpy/`; the manager and site inventories check the pinned sizes and SHA-256 values without network access.

## Licence and source

The Ren'Py license documentation states that most Ren'Py code is MIT licensed, portions are LGPL licensed, and the binary distribution includes dependencies under additional licenses. See the upstream [license and dependency notices](https://www.renpy.org/doc/html/license.html). Ren'Py source for this release is available at the [official 8.6.2 source archive](https://www.renpy.org/dl/8.6.2/renpy-8.6.2-source.tar.bz2); the official license page identifies the dependency projects and their applicable notices. This repository records the same provenance in [THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md). Preserve the LGPL source access and other applicable license terms when redistributing the runtime.

The installer also stages [LICENSE.txt](LICENSE.txt), including the upstream notices and source locations for [Ren'Py Build](https://github.com/renpy/renpy-build) and its dependencies. A damaged install fails closed: move the versioned output directory aside and run the installer again.

The browser adapter in `packages/engine/core/web-html5/src/renpy.ts` mounts the selected desktop Python tree and game data read-only. Ren'Py, not this installer, interprets the game's RPA indexes. No user game data is part of the release.
