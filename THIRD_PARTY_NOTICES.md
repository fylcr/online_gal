# Third-party notices

Project-authored code is declared **GPL-3.0-or-later** (see [`LICENSE`](LICENSE)).
The following records third-party provenance, applicable notices and unresolved
permissions. The root licence does not replace those notices or grant rights to
material whose redistribution permission has not been established.

---

## Kirikiroid2 — TJS2 opcode and bytecode format tables

**Files:** `packages/tjs2-bytecode/src/opcodes.ts`,
`packages/tjs2-bytecode/src/container.ts`

**Upstream:** <https://github.com/zeas2/Kirikiroid2> — `src/core/tjs2/`

The TJS2 VM opcode enumeration, the per-opcode instruction widths, the bytecode
container layout (file/data/objects tags and the constant-array encoding) and
the version tag are **transcribed** from that project's
`tjsInterCodeGen.h`, `tjsInterCodeGen.cpp` and `tjsByteCodeLoader.cpp`.

**Licence:** BSD-style. The upstream notice is reproduced below.

```text
Copyright (c), W.Dee and contributors All rights reserved.
Contributors
 Go Watanabe, Kenjo, Kiyobee, Kouhei Yanagita, mey, MIK, Takenori Imoto, yun
Kirikiri Z Project Contributors
 W.Dee, casper, 有限会社MCF, Biscrat, 青猫, nagai, ニャー, 高籔 雅之, 永劫,
 ぴょんぴょん探偵, ぷりんぷりん（今は魔がぁの星）, AZ-UME, 浜, 秋人,
 Katsumasa Tsuneyoshi, 小池潤, miahmie, ソールギア, メガネ, ゆっくり, yun,
 株式会社, 有限会社エルザ, Takenori Imoto

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

 1. Redistributions of source code must retain the above copyright notice,
    this list of conditions and the following disclaimer.
 2. Redistributions in binary form must reproduce the above copyright notice,
    this list of conditions and the following disclaimer in the documentation
    and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

Because this material is included in a GPL-3.0-or-later work, the combined
distribution is governed by the GPL; the BSD notice above is retained as
required and applies to the transcribed portions in their original form.

---

## Ethornell / BGI — browser runtime

[Ethornell Web](https://github.com/xmoezzz/ethornell-rs/tree/28c5294b80d554e6c7e6d49f6d16d9994b6bc66d)
is used under [MPL-2.0](ports/ethornell/LICENSE). The Alpha build includes its
license, adapts the launcher in [release.mjs](ports/ethornell/release.mjs)
and appends the [host bridge](ports/ethornell/onlinegal-bridge.js) to `main.js`.
The original source is available at the commit linked above.

The Ethornell adapter also ships the [Noto Sans JP variable font](https://github.com/google/fonts/tree/ba5b6e57f9ba58c967fbe54dafb5eaa12fcc77c9/ofl/notosansjp)
under [SIL OFL 1.1](ports/ethornell/NotoSansJP-OFL.txt). Game files and
user-supplied fonts are not redistributed.

## CatSystem2 Web — browser runtime

**Upstream:** <https://github.com/retrom-project/catsystem2-web>, release `v0.11.0`, source commit `e7e02a95a630cb47a3ff76e79060b3304b88a004` (pinned in `ports/catsystem2/release.mjs`). The upstream project declares **Mozilla Public License 2.0**; its [`LICENSE`](https://github.com/retrom-project/catsystem2-web/blob/e7e02a95a630cb47a3ff76e79060b3304b88a004/LICENSE) and [`NOTICE.md`](https://github.com/retrom-project/catsystem2-web/blob/e7e02a95a630cb47a3ff76e79060b3304b88a004/NOTICE.md) are retained in the installed and served distribution. `NOTICE.md` describes CatSystemKit-derived code, GARbro-derived KIF/HG algorithms, BSD-3-Clause motionplayer translations, zlib, FreeType, Open JTalk, fonts, and other separately licensed components; their bundled license/source files remain with the runtime. Review and preserve those component-specific terms rather than treating the complete archive as uniformly MPL.

The upstream runtime is shipped from a pinned release archive, not built from source in this repository. The host adapter in `packages/engine/core/catsystem2-web/` is project code under the root GPL-3.0-or-later declaration and loads the same-origin runtime. The browser runtime reads game files supplied locally by the user; no game content, native CatSystem2 binaries, or proprietary SDK is included. The game library integration is documented in `ports/catsystem2/README.md`.

---

## KRKRSDL3 WebAssembly

**Upstream:** <https://github.com/krkrsdl3/krkrsdl3_build>. The checkout and
its C++ submodule are pinned in [upstream-pins.json](.github/upstream-pins.json).
The WebAssembly distribution carries [the upstream LICENSE](https://github.com/krkrsdl3/krkrsdl3_build/blob/23be2f0b20810824744dbf3ec8f2f1859b52e33f/LICENSE),
including the Kirikiri/W.Dee BSD-style conditions and the additional KRKRSDL3
clause for commercial game ports. The OnlineGal browser and storage changes
are available under [ports/krkr/krkrsdl3](ports/krkr/krkrsdl3/).

---

## Ren'Py Web runtime

**Upstream:** [Ren'Py Web 8.6.2](https://www.renpy.org/dl/8.6.2/renpy-8.6.2-web.zip), pinned by archive size and SHA-256 in [`ports/renpy/release.mjs`](ports/renpy/release.mjs). The Alpha build extracts and serves only the official `index.html`, `renpy-pre.js`, `renpy.data`, `renpy.js` and `renpy.wasm` files under `engines/renpy/`; it does not commit these binaries. The [8.6.2 source archive](https://www.renpy.org/dl/8.6.2/renpy-8.6.2-source.tar.bz2) accompanies this release upstream. The [dependency build sources](https://github.com/renpy/renpy-build) and additional sources are listed in the bundled [LICENSE.txt](ports/renpy/LICENSE.txt), published alongside the runtime.

The upstream [license documentation](https://www.renpy.org/doc/html/license.html) says most Ren'Py is MIT licensed, portions are LGPL licensed, and its binary distributions can include dependencies under several additional licenses, including LGPL, BSD, MIT, Zlib, Apache and other listed terms. The official license page identifies the dependencies, copyright notices and license texts. Retain the applicable third-party notices and provide source access required by the LGPL and other applicable licenses. The included binaries are upstream runtime artifacts; no Ren'Py source is copied into this repository. Build pinning, extraction and the five-file allow-list are documented in [`ports/renpy/README.md`](ports/renpy/README.md).

---

## Kirikiroid2-web — legacy browser port

**Files:** `ports/krkr/kirikiroid2/patch-vlfs-host-source.mjs` and the two
upstream files it patches in place, `platforms/web/vlfs.js` and
`platforms/web/shell.html`

**Upstream:** <https://github.com/fenghengzhi/kirikiroid2-web> (`web` branch, commit
`13dda190` — pinned in `docs/kirikiri-web-plan.md`)

The legacy KiriKiri WebAssembly build uses JSPI and VLFS. Its Windows-specific
[`run-build.sh`](ports/krkr/kirikiroid2/run-build.sh) applies the host-source seam
in the upstream checkout. Distributing the resulting wasm, patched web files or
bundled libraries requires retaining their notices.

**Licence:** the upstream README says "MIT License", but the actual LICENSE is
the Japanese BSD-style Kirikiri/W.Dee text plus individual dependency notices.
Use those applicable texts, not the README label or a blanket MIT assumption.
The Japanese conditions include retaining the copyright/conditions in source and
binary distributions and not using contributor names for endorsement without
permission. The abbreviated English notice above is not a replacement for the
full upstream LICENSE or dependency notices. Preserve them with the actual
source and binary distributions and review each bundled component separately.

---

## vcpkg overlay ports — gettext and libexif

**Files:** `ports/krkr/kirikiroid2/overlay-ports/gettext/**`,
`ports/krkr/kirikiroid2/overlay-ports/libexif/**`

These are committed patch files and `portfile.cmake` overrides that make two
vcpkg ports build under Emscripten / MinGW on this machine, so that the
KiriKiri build is reproducible from a clone. They are not modified upstream
source bundles — each overlay points at the upstream tarball and applies the
patches listed beside it.

| Overlay | Upstream licence (declared in its `vcpkg.json`) | Why it exists |
| --- | --- | --- |
| `gettext` | `GPL-3.0-only` | Upstream's Windows build fails on a real source defect in `gnulib-lib/localtime.c`; the local `fix-mingw-gcc15-localtime-env-loop.patch` is this machine's fix. See the gettext section of [`docs/项目状态与恢复指南.md`](docs/项目状态与恢复指南.md). |
| `libexif` | `LGPL-2.1-or-later` | Under an Emscripten target `vcpkg_configure_make` passes no `--host`, so autoconf treats the build as native and runs conftest binaries it cannot run. The overlay sets `VCPKG_MAKE_BUILD_TRIPLET "--host=wasm32-unknown-emscripten"`. |

The patches themselves are trivial build fixes and are distributed under the
same terms as the ports they modify; the upstream notices remain in the
upstream tarballs that vcpkg downloads.

---

## AetherKiri — architecture and adapter-layer knowledge

**Upstream:** <https://github.com/AetherKiri/AetherKiri> — **GPL-3.0-or-later**

No source files are copied from that project. Its `bridge/` directory informed
the design of `@online-gal/engine-api` (provider registration, the scored probe
and dispatch order, the option key names, and the input-queue and save-storage
semantics), and the interfaces here are deliberate TypeScript counterparts of
its C ABI. The option **key strings** in `engine-api/src/options.ts` are
reproduced verbatim so that per-game tuning notes remain meaningful across both
codebases.

## OnscripterYuri — save-file conventions

**Upstream:** <https://github.com/YuriSizuku/OnscripterYuri> — GPL-2.0-or-later

The ONScripter save-file naming rules in `runtime-ons/src/save-storage.ts` are
transcribed from AetherKiri's `bridge/onscripter_runtime/src/onscripter_save_storage.cpp`.
OnscripterYuri's own `GPL-2.0-or-later` grant is what makes folding that layer
into a GPL-3.0-or-later project permissible.

---

## artemis-compat — the shipping build source (GPL-3.0)

**Upstream:** <https://github.com/Weiss-UltimateSavior/artemis-compat> — **GPL-3.0**
pin `9f622629f595db85e6f76c45c06edde29d7d9961`. It is a literal in
[`build-wasm-artemis-compat.yml`](.github/workflows/build-wasm-artemis-compat.yml)
(`upstream-commit`, no dispatch override) and is re-asserted at run time against
`ARTC_PIN` by [`build-artemis-compat.sh`](.github/scripts/build-artemis-compat.sh); the
same value is the default in [`compat-web/build.sh`](ports/artemis/compat-web/build.sh).

**What the artifacts are made of.** `artemis-compat.js` / `artemis-compat.wasm` are
**compiled from that upstream source**, not from the official SDK. Because GPL-3.0
owes the recipient the corresponding source, `artemis-compat-source.tar.gz` (+ its
`.sha256`) ships beside the artifact: the pinned `git archive`, this repository's
patches (`compat-web/patches/`) and overlays (`compat-web/overlay/`), the build recipe
(`build.sh` and `RUN-BUILD.sh`), `upstream-root.diff`, and a `NOTICE` listing what was
added relative to upstream.

**Licence files, not restatements.** The artifact's `LICENSE` is **upstream's own
GPL-3.0 text**, carried as a file. It is not this repository's licence declaration, it
does not widen or narrow this repository's **GPL-3.0-or-later** grant for
project-authored code, and it grants nothing for the official SDK.

**Local code inside that build.** The upstream pin ships only `src/host/mac_main.mm`
and native CMake targets, so the Web host (`overlay/host/web_main.cpp`), the Web CMake
target (`overlay/cmake/web.cmake`), the audio seam
(`overlay/audio/audio_web.{cpp,h}`, `overlay/audio/audio_validation.h`), the `ReadAt`
patch and the numeric patch (`0001-pf8-readat-host-source.patch`,
`0002-numeric-strto.patch`) are project-authored and GPL-3.0-or-later like the rest of
this repository.

**Third-party code vendored inside the upstream tree.** Lua 5.1 sits at
`third_party/lua-5.1.5/` — `third_party/lua51/` is only the CMake target name and does
not exist upstream — and its MIT `COPYRIGHT` is copied into the bundle as a file.
stb (MIT / public-domain dual) is vendored upstream under `src/third_party/` and its
terms travel with those files. zlib and the other SDK ports come from the Emscripten
SDK and are not in that archive.

**Naming reference, unchanged.** The project's hand-written products under
`ports/artemis/src/` also use this project as a naming and structural reference
(see below); `REWRITE.md` records the intended house style, not proof of conformance.

**Still not granted.** Nothing in this section re-issues a redistribution permission for
official Artemis SDK bytes or for products derived from them. That boundary is recorded
in its own section below and is unresolved.

---

## garbro — NScripter archive format reference

**Files:** `packages/vfs/src/archives/nsa.ts`

**Upstream:** <https://github.com/morkt/garbro> — `ArcFormats/NScripter/ArcNSA.cs`

The NSA / NS2 / SAR header layout, the big-endian integer order, the compression
codes and the record field order were taken from that project's NScripter
handler, which both reads and writes the format. No code is copied; the reader is
an independent TypeScript implementation of the same structure, verified against
a real 1.8 GB archive.

**Licence:** MIT.

```text
Copyright (C) 2014-2015 by morkt

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

---

## VFS archive decoders

- ZIP uses [zip.js](https://github.com/gildas-lormeau/zip.js) 2.25.0 under the BSD-3-Clause license. The manager build copies the installed package notice to `/archive-licenses/zip-LICENSE.txt`.
- RAR4 and RAR5 use [libarchive 3.8.5](https://www.libarchive.org/downloads/libarchive-3.8.5.tar.xz). The decoder configuration, source pin and applicable notices are in [the RAR vendor directory](packages/vfs/vendor/libarchive/README.md).
- 7z uses the same libarchive release with [XZ Utils 5.8.1](https://tukaani.org/xz/). The patch, source pins and licenses for libarchive, liblzma and the shared Emscripten toolchain runtime are in [the 7z vendor directory](packages/vfs/vendor/libarchive-7z/README.md).

- Password-protected 7z invokes 7-Zip 24.09 in its own worker via [7z-wasm 1.2.0](packages/vfs/vendor/protected-7z/licenses/NOTICE.txt). See the linked source, build and modification notes, GNU LGPL 2.1 or later and the unRAR restriction. The worker only invokes the 7z handler.
- Solid RAR4, password-protected RAR and native multipart RAR use the separate [UnRAR 7.3.3](packages/vfs/vendor/unrar/build.sh) extraction utility, subject to its [own license](packages/vfs/vendor/unrar/licenses/license.txt). UnRAR code cannot be used to develop a RAR (WinRAR) compatible archiver.

The decoders are for reading archives only. The manager includes their notices under `/archive-licenses/`.

---

## Test fixtures

`.test/fixtures/aetherkiri-startup.tjs` is copied verbatim from AetherKiri's
bundled KAG3 demo (`demos/aetherkiri-kag3/data/startup.tjs`, GPL-3.0-or-later).
It is a plain TJS source file used to exercise the script-classification path
against a real shipping artefact instead of a hand-written fixture.

---

## Reference-only material (no code included)

| Project | Licence | Use |
| --- | --- | --- |
| [Tyranor-Next](https://github.com/Weiss-UltimateSavior/Tyranor-Next) | **GPL-2.0-or-later** | Engine marker names and file-layout facts only — no code is copied. Its `GPL-2.0-or-later` grant is compatible with this repository's GPL-3.0-or-later, so folding it in is permissible; the engine fingerprint table (`root.pfs`, `startup.tjs`, `nscript.dat`, `tyrano/`, `js/rmmz_core.js` …) is what is actually used, and the scored probe over it is an independent TypeScript implementation. |
| [siglus_rs](https://github.com/xmoezzz/siglus_rs) | MPL-2.0 | Not included. Referenced for the Siglus capability list; MPL-2.0 §3.3 would permit combination if it is ever ported, subject to retaining its notices. |

---

## Artemis Engine SDK — retained reference inputs, redistribution unresolved

**Files:** `ports/artemis/vendor/artemis-sdk/` (9 files, 24 MB)

| File | Bytes |
| --- | --- |
| `Copyright.txt` | 20,717 |
| `WebAssembly/artemis.{html,js,wasm}` | 3,912 / 264,298 / 2,682,787 |
| `WebAssembly/asyncify/artemis.{html,js,wasm}` | 3,912 / 276,695 / 5,998,665 |
| `Android/arm64-v8a/libartemis.so` | 8,149,024 |
| `Android/armeabi-v7a/libartemis.so` | 7,395,052 |

**Upstream:** the official Artemis Engine SDK, by Mikage. The retained
[`Copyright.txt`](ports/artemis/vendor/artemis-sdk/Copyright.txt) begins with:

> Artemis Engine — Copyright (C)2009 Daiju Hanaoka (Mikage) All rights reserved.

The remainder includes bundled-library notices. Those grants are **not a grant to
redistribute Artemis itself**. This file does not establish the earlier claims of
commercial fees or a particular permission procedure; those claims are withdrawn.
No verified Artemis redistribution grant is recorded here. The root GPL declaration
cannot supply that missing permission, and retaining these bytes is not approval to publish them.

**Current use:** the asyncify wasm is the tracked input to
[`build-artemis-bridge.sh`](.github/scripts/build-artemis-bridge.sh), which regenerates
wasm2c source and combines it with handwritten products. That bridge workflow has lost
its `push` / `pull_request` triggers and is **manual-dispatch, diagnostic only** — the
shipping route is the compat build recorded above. Official HTML / minified JS
and Android binaries remain reference or historical diagnostic material, **not the
shipping browser host**. This organization pass preserves their bytes and notices;
it does not remove them, claim authorization, or release an SDK-derived artifact.

Shipping the compat GPL source **does not re-issue** any permission for these SDK bytes
or for products derived from them; the risk recorded in this section is unchanged.

Historical decisions remain in [`artemis-web-port.md`](docs/artemis-web-port.md) §15,
but that history is not evidence of an applicable grant. Before redistribution,
review the SDK input, remaining generated bodies and resulting products together
and establish the necessary rights or replace the affected material. Removing only
the vendor directory does not by itself resolve provenance in already derived outputs.

---

## Artemis Engine — `ports/artemis/src/` (rewritten from the official decompile)

**Files:** [`ports/artemis/src/`](ports/artemis/src/) — the current worktree ledger
maps **340 functions to 340 C++ product files** in `namespace artc`. Four new products
are not yet in the index; this count is not a claim about the committed snapshot.
The rules and ledger are [`REWRITE.md`](ports/artemis/REWRITE.md) and
[`rewrite-names.tsv`](ports/artemis/rewrite-names.tsv).

**Provenance:** the products re-express behaviour checked against the official SDK's
wasm2c output in `.ref/artemis-official/`. They are not a build of the complete
artemis-compat upstream source tree. That project supplies naming and structural
reference; it does not grant rights to the official SDK or settle the provenance
of this rewrite. Existing source-range annotations and historical records are preserved.

The asyncify bridge still contains **unreplaced SDK-generated bodies** alongside
these products. Renaming functions or writing new C++ does not establish that all
resulting code is independently redistributable. Conversely, this notice does not
make a categorical legal finding that every product has identical licensing status:
that boundary requires separate review of the actual material and applicable rights.
The project's GPL declaration cannot substitute for missing third-party permission.

[`REWRITE.md`](ports/artemis/REWRITE.md) records the rewriting policy, not proof of
completed compliance. Generated-like labels, numeric pool references and style debt
remain; the full handwritten cold-game gate and modern-host public session are not
accepted. The earlier claims of a fully replaced goto/address graph, passed full-tree
style gate and complete engine semantics are withdrawn.

Recipes under [`ports/artemis/reverse/`](ports/artemis/reverse/) and historical
[`artemis-web-port.md`](docs/artemis-web-port.md) §16 explain the diagnostic work.
Synthetic or generated-body success does not establish game usability or a
redistribution grant. This organization pass changes navigation and upload checks,
not the engine, third-party copyright text, or authorization status.


---

## Site logo (not GPL)

**File:** `apps/app/src/assets/logo.webp` and its downscaled build copies.

**Origin:** AI-generated by the project author.

**Licence:** Creative Commons Attribution-NonCommercial 4.0 International
(CC BY-NC 4.0), <https://creativecommons.org/licenses/by-nc/4.0/>. The
repository's GPL-3.0-or-later licence does not apply to this image. See
`apps/app/src/assets/LICENSE.md`.
