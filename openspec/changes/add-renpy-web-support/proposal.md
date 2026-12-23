# Ren'Py directory support for v0.0.4alpha

## Why

An extracted desktop installation contains scripts, a Python runtime tree and often several gigabytes of RPA data. It cannot be opened as a generic HTML game. Requiring a Web export, repacking that installation as a ZIP or copying every RPA into WebAssembly memory would defeat local directory loading.

## What Changes

- Detect the selected Ren'Py root, including its matching Python launcher, without loading the archives.
- Run compatible desktop distributions with the pinned upstream Web 8.6.2 runtime in an opaque-origin frame. Expose local game content to Ren'Py as read-only, seekable, paged files.
- Also accept complete extracted Web exports with their own runtime. Keep their internal game.zip separate from generic archive handling.
- Include the verified runtime and license in the Alpha manager, then publish and promote the verified channel lock.

## Capabilities

### New Capabilities

- `renpy-web-runtime`: local Ren'Py directory detection, launch and paged file access.

## Impact

Only Ren'Py import, provider, launch, engine staging and the associated Alpha release are in scope. No generic VFS archive work, new server, native launcher execution, game redistribution or Beta change. Compatibility with a specific game requires user testing.
