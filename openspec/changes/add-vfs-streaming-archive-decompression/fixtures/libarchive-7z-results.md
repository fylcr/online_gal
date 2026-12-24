# libarchive 7z WASM feasibility

Chromium 156.0.8078.4 passed 20 cases using libarchive 3.8.5 and static liblzma 5.8.1. Both input sources enumerated the three members and produced matching SHA-256 digests for full and cancelled-prefix reads of the middle and last members. The HTTP server logs matched every WASM read callback. A separate case returned HTTP 200 and withheld the body. The worker rejected the response from its headers.

## Read and memory results

7-Zip 21.07 generated three 16 MiB members using LZMA2 with a 4 MiB dictionary. The non-solid archive has three blocks and is 7,511,894 bytes. The solid archive has one block and is 6,725,675 bytes. Blob slices and HTTP Range yielded the same read counts and byte totals. The Blob was a slice starting at a nonzero offset in a larger Blob. The HTTP path used cross-origin Fetch with `206`, `Content-Range` and matching `ETag`, without cross-origin isolation.

| Archive | Case | Reads | Bytes read |
| --- | --- | ---: | ---: |
| Non-solid | Index | 3 | 65,729 |
| Non-solid | Middle full | 42 | 2,621,633 |
| Non-solid | Late full | 42 | 2,569,769 |
| Non-solid | Middle or late cancelled | 9 | 458,945 |
| Solid | Index | 3 | 65,727 |
| Solid | Middle full | 74 | 4,718,783 |
| Solid | Late full | 106 | 6,791,370 |
| Solid | Middle cancelled | 44 | 2,752,703 |
| Solid | Late cancelled | 76 | 4,849,855 |

Non-solid extraction sought directly to the target packed offsets (2,503,934 and 5,007,854). Both solid extractions started the data phase at byte 32 and decoded the earlier members' data within the same packed stream. Full extraction of the last solid member fetched the entire packed stream. The 65,727-byte open and index overhead includes a 64 KiB initial read that overlaps the packed data.

Each full read passed 256 blocks of 65,536 bytes to the stream consumer. Each cancellation occurred after hashing exactly 1,048,699 bytes, with 17 blocks (1,114,112 bytes) transferred and no further source reads during cleanup. Only a full read drives libarchive through the member's final CRC check and EOF.

WASM linear memory stayed at 8 MiB. Sampled `mallinfo().uordblks` reached 4,382,432 bytes (non-solid) or 4,382,000 bytes (solid) during extraction and returned to zero on `archive_read_free`. Index-only peaks were 192,040 and 191,608 bytes. The maximum read callback was 64 KiB. Probe-owned JS input scratch was at most 64 KiB for Blob or 64 KiB plus one byte for HTTP BYOB. The browser consumer pulls one transferable block at a time with a zero-high-water-mark stream. These are WASM and explicit buffer measurements. They exclude browser RSS, internal network buffers, and the preexisting Blob backing store. `mallinfo` samples are taken between decoder calls.

## Build and run

From `D:/online_gal/.test/task212-vfs`, with the existing Task 212 tools and Playwright Chromium:

```bash
probe=openspec/changes/add-vfs-streaming-archive-decompression/fixtures
wsl --exec bash "./$probe/libarchive-7z-build.sh"
ARCHIVE_PROBE_FULL_TRACE=1 node "$probe/libarchive-7z-run.mjs" \
  > ../task212-tools/libarchive-7z/results.jsonl
```

The build script contains the full `emcmake`, `emconfigure`, `emmake` and `emcc` commands and verifies both source tarballs. It first checks the SDK in `task212-tools/rar-probe/emsdk-4.0.23` and then uses the installed Linux SDK at `$HOME/task212-rar/emsdk-4.0.23` on this machine. `LIBARCHIVE_7Z_EMSDK` can override that location from WSL. `CHROMIUM_PATH` can override the installed Playwright headless shell from Windows. The Node harness uses the existing `7zip-bin`, `esbuild`, `playwright` and `@noble/hashes` packages in `task212-tools`.

Link outputs live in `D:/online_gal/.test/task212-tools/libarchive-7z/`. The `.wasm` is 177,367 bytes and the Emscripten `.mjs` is 18,500 bytes. The link map shows `archive_read_support_format_7zip`, `archive_read_support_filter_none` and `lzma_raw_decoder`. The probe uses read, seek and skip callbacks with `archive_read_data_block`, Asyncify for async input and a 128 MiB WASM memory ceiling.

`libarchive-7z-browser.mjs` exports `withProbe(input, consume)`. With `target` set, `consume(stream, entry)` receives the browser `ReadableStream<Uint8Array>` and can read to EOF or cancel. Omit `target` for the index. The input is `{ blob, size, target }` or `{ url, size, etag, target }`. Serve the bundled consumer, the module worker, the Emscripten `.mjs` and its `.wasm` as the harness does. Each invocation opens a fresh decoder and worker.

## Limits and licensing

Output is bounded for the tested dictionary and consuming pattern. Larger dictionaries and archive metadata can increase decoder allocations, and the build caps WASM growth at 128 MiB. Libarchive's 7z reader has no decoded-entry seek callback. Solid members therefore pay the replay cost on each fresh open, including prefix-only requests. The HTTP probe uses sequential 64 KiB requests. WAN latency, other browsers, larger dictionaries, alternate 7z methods and encrypted archives are outside this run.

Libarchive 3.8.5 uses BSD-2-Clause for the core. Its `COPYING` summarizes exceptions, and file-specific notices govern the linked sources. Preserve applicable notices with binary distribution. XZ Utils 5.8.1 lists liblzma under 0BSD in `COPYING` and `COPYING.0BSD`. The WASM links liblzma from this package. The `7za` generator is a separate fixture-generation tool. Emscripten is MIT-licensed, with separate notices for bundled runtime sources.
