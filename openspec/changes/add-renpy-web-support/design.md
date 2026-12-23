# Design

## Context

The platform already supports extracted game directories through `FileSystemDirectorySource` and `FileListSource`. Its `WebRuntime` embeds an HTML5 entry point in an iframe and routes local Fetch/XHR requests through the host. Ren'Py Web exports provide their own JavaScript and WebAssembly runtime plus `game.zip`; desktop distributions do not.

## Goals / Non-Goals

- Run an extracted official Ren'Py Web Application export through the existing HTML5 host.
- Keep large local files as Blob-backed data and serve files lazily.
- Identify desktop Ren'Py folders accurately and show that browser execution is unavailable.
- Do not compile or embed a Ren'Py engine, unpack or translate `.rpa` packages, or claim desktop-game compatibility.

## Decisions

### 1. Detect the Web export as a complete root package

A runnable match requires root `index.html`, root `game.zip`, the `gameZipURL` loader setting in `index.html`, and at least one of `renpy-pre.js`, `renpy.js`, or `renpy.wasm`. This avoids treating an unrelated HTML page or partial runtime asset as Ren'Py.

### 2. Reuse the browser Web runtime

Register a dedicated `renpy` provider over `WebRuntime`. Ren'Py local scripts remain linked to Blob URLs rather than being copied into inline script text. Relative Fetch and XHR requests use Blob URLs supplied by the host. This keeps the generated runtime and game package out of whole-file `Uint8Array` buffers.

### 3. Report desktop directories as unavailable

A root native launcher plus non-empty `game/` and `renpy/` directories is recognized as a desktop Ren'Py distribution. Its match returns `availability: unavailable`, which is persisted by the library and shown to the user rather than passed to the iframe runtime.

### 4. Keep the Web package Blob-backed

Imported Ren'Py files are stored as Blob values in IndexedDB. Reopening a Ren'Py source does not mount `game.zip` through the generic archive layer; it remains available as a file. Ren'Py script, WASM and game-archive requests receive Blob-backed URLs. The iframe creates the URL from the transferred Blob and invokes native Fetch/XHR, so the host never converts the archive into a complete `Uint8Array`.

## Risks / Trade-offs

- The official Web loader is user-supplied and versioned independently from this site. Compatibility is limited to exports that retain the expected root layout and loader setting.
- The sample `D:/online_gal/.test/test-game/renpy` is a desktop distribution and cannot validate Web gameplay. A real browser test with a Ren'Py Web export remains necessary before claiming game-level compatibility.
- This work does not add `.rpa` parsing or claim compatibility with desktop archives.
