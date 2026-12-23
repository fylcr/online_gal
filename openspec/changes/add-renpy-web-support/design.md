# Design

## Context

A desktop Ren'Py folder is not a Web export. Its Python code expects synchronous seek and read on ordinary files. The official Web loader normally downloads a complete game.zip and unpacks it into memory. The desktop path must avoid that copy and must not require the user to prepare a ZIP or extract an RPA.

## Goals / Non-Goals

- Run compatible folders in a Chromium-based browser. Deliver the pinned browser runtime via the existing lazy Alpha engine channel.
- Keep game files local and separate from manager storage. Keep source files read-only, allow only Ren'Py compiler cache files to change, and limit the paged read cache rather than the game's own heap.
- Do not implement a pickle/RPA decoder, execute native launchers or change other engines' archive readers.

## Decisions

### Detect first, preserve Blob access

A desktop match requires a root launcher, game/ and renpy/. A runnable candidate also needs a Python launcher, renpy/__init__.py, renpy/bootstrap.py and RPA or script content. Incomplete desktop roots are unavailable. Directory handles reopen directly; the file-input fallback persists Blobs in IndexedDB and may consume disk quota. Both paths bypass generic archive expansion for Ren'Py.

### Mount local files before Python starts

The Alpha manager verifies the official Web 8.6.2 assets. Only the game/ and renpy/ trees and selected Python entrypoint are handed to the desktop frame. Skip native libraries, saves and unrelated cache files; include only Ren'Py bytecode, screen-analysis and Python-analysis cache files. Mount the launcher as /main.py and create a 22-byte empty ZIP for the upstream startup check. Supply a transparent tile when omitted by desktop packaging. The engine itself interprets archive indexes, scripts and assets.

The opaque game frame cannot use the manager origin's IndexedDB, so the parent stores compiled cache Blobs in a dedicated database and transfers only those cache files at launch. Cache identity includes the game name, Ren'Py Web runtime version, and source cache-sensitive filenames, sizes and available modification times. Supplied cache files take precedence over persisted entries. Browser storage is best effort.

Read-only Emscripten FS nodes retain file sizes and normal seek behavior; compiler cache files use writable MEMFS nodes. Each source read copies only the requested span from 128 KiB pages. A shared 64-page LRU limits retained page data to 8 MiB. Python requires synchronous reads: use a frame-local synchronous XHR to a short-lived Blob URL, not a synchronous network request. A sentinel preserves BOM-like bytes. Revoke the URL even on failure. This trade-off avoids a second copy of the installation but may cause latency during many small reads.

### Transport the pinned engine

Keep the exact raw DEFLATE streams for renpy.data and renpy.wasm from the pinned Web ZIP. The installer verifies compressed and original hashes. This reduces lazy engine transfer from 37.9 MB to 11.7 MB and avoids shipping Python's _Printer.__setup symbol as plain bytes, which would conflict with the site-setup S6 marker check. No relaxation of the site scan. The desktop adapter inflates the two streams into engine Blobs, not the game's RPAs. Extracted Web exports still supply their own original asset names.

### Isolate the game

The sandbox omits allow-same-origin. The parent verifies the source window and channel, and sends the payload once. Blob URLs are created in the frame, whose resource policy disallows remote fetches. Saves use session memory, not the manager origin's IndexedDB; export before leaving. Users should open trusted games only.

### Extracted Web exports

Require the four runtime assets, index.html with gameZipURL and game.zip. Use the supplied loader and Blob URLs. Its internal ZIP may still be fully extracted. This is distinct from the desktop paging guarantee.

## Risks / Trade-offs

Python and Web engine version mismatches, native dependencies, codecs, large decoded assets, browser quota and synchronous local I/O can limit compatibility. A synthetic launch verifies the integration, not any real game's playability. The previous signed Alpha deployment is the rollback target.
