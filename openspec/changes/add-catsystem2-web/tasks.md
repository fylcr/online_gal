# Tasks

1. Source and notices
   - [x] Pin upstream `catsystem2-web` v0.11.0, source commit `e7e02a95a630cb47a3ff76e79060b3304b88a004`, archive SHA-256, build metadata and per-file SHA-256 manifest.
   - [x] Add a verified installer confined to `ports/catsystem2/out/`; preserve upstream LICENSE, NOTICE, component licenses and source bundles in the served release.
   - [x] Document CatSystem2 provenance in `THIRD_PARTY_NOTICES.md`.
2. Host adapter
   - [x] Add `catsystem2` provider/runtime using the existing `GameSource`, session, input and host save interfaces.
   - [x] Keep the browser tab title independent of GBK scene detection when the initial game title and selected startup XML agree. Forward translated titles and preserve upstream world checks. Edge reproduced the mixed-encoding issue on Alpha r4; a local read-only Edge run verified `グリザイアの果実` on initial load and native title refresh with GBK dialogue and a 1024×576 canvas. All 10 adapter tests passed.
   - [x] Derive the mount SHA-256 from sorted paths, sizes, and up to 256 header bytes where each source path confirms bounded reads. Do not infer safe range access from global random access; for other paths, reuse ordinary loaded bytes and never read a whole file solely for identity.
   - [x] Write version 2 checkpoints with mount identity and lazily verify legacy version 1 checkpoints only during explicit restore. Keep upstream IndexedDB saves and settings under the stable host game-record ID; after verifying a legacy full-content fingerprint, migrate old save/native/platform records and settings without overwriting newer target records.
3. Alpha-only release wiring
   - [x] Add CatSystem2 to the Alpha engine/asset inventory and keep the Beta engine allowlist unchanged.
   - [x] Ensure `build:alpha` installs the pinned core before staging and deduplicate the compile-time provider allowlist.
   - [x] Build and verify the initial official manager prerelease `manager-v0.0.2-alpha-r1` from the exact tagged commit; update the initial channel lock from verified release metadata.
   - [x] Push the initial candidate and verify the production Pages build/deployment, channel label `v0.0.2alpha`, and deployed CatSystem2 file hashes.
   - [x] Build and verify `manager-v0.0.2-alpha-r3` from the exact tagged commit; update `alpha-channel.lock.json` from verified workflow metadata and release asset digests.
   - [x] Confirm the production Pages deployment uses the updated artifact and CatSystem2 runtime files.
4. Verification and acceptance
   - [x] Run typecheck and the focused CatSystem2 adapter suite (9 tests), including a fixed mount digest with an unopened loose-file header, the pinned upstream v1 fingerprint fixture, sequential-read capture, archive fallback, legacy native-save migration, frame cancellation, and dispose-during-restore. `npm run check` passes after the implementation changes.
   - [x] Exercise synthetic browser lifecycle, checkpoint roundtrip, cancellation and teardown. Keep user-requested local read-only smoke checks separate from personal acceptance; never copy game contents into a release or send them over the network.
   - [ ] User performs the real-game launch in `.test` via the deployed Alpha library: discard one warm-up, then complete two consistent launches to a recognizable screen. Record only the result, not game contents; leave this open until the user supplies evidence.

5. Follow-up TODO — 将轻量挂载指纹推广到其他引擎（仅规划，本轮不改其他引擎）
   - [ ] 提取 CatSystem2 的挂载 SHA-256 规则供其他引擎复用：按相对路径稳定排序，纳入路径、精确文件大小和每文件至多 256 字节文件头。只对逐文件确认支持有界读取的路径主动读头；顺序源、归档成员和覆层复用正常加载时取得的字节，不为指纹额外整读、整包解压或重复请求。文件系统继续独立负责挂载与存档隔离，不以此替代完整性校验。
   - [ ] 先评估并接入 ONScripter 与 KiriKiri 的 WASM 和解释器路径；暂停维护的引擎待恢复后逐项评估。保持现有游戏 ID、存档命名空间与旧档兼容；覆盖固定摘要、枚举顺序、大小或文件头变化、读取预算和旧档恢复，确认不会引入启动时全量扫描。

Preflight: OpenSpec strict validation, `npm run check`, all 9 CatSystem2 adapter tests, `npm run build:alpha`, the official `manager-v0.0.2-alpha-r3` workflow, and the channel workflow passed. Production Alpha serves manifest `f5fc906164ee11c040b1d4be80bca732ec97f9e9aa6b4aec3a6e9564895f5256`; the live 759-file manager manifest matches the deployed CatSystem2 `build.json`, engine, files and native-storage hashes. Beta remains absent. Real-game visual acceptance is still open.

Header/open read probe: through the upstream v0.11.0 `GameFiles.open()` against the existing user-owned `.test/test-game/.testgame/`, the adapter mounted 124 files totaling 6,885,889,557 bytes. It read 31,744 bytes total for per-file headers (up to 256 bytes each); upstream game-file resolution then read 9,365,710 additional bytes (8.93 MiB). Detected title: `グリザイアの果実`. This verified actual source read behavior and CatSystem2 file parsing; it did not instantiate the browser runtime or claim visual game acceptance. No game files were copied or changed.

Release: GitHub Actions preflight `50860780373` and publish `50860994219` succeeded for `5e60cf212b705d904fa6545e8725029909aaee60`. Both release archives, manifests and source metadata were checked against the tag. The locked Pages build passed its channel checks, including all 573 CatSystem2 files. Edge opened the packaged game library, imported the synthetic directory, and reached `/play` with frames advancing.

Deployment: `75b353fd4330c405393be5b7ce568ec33699be59` reached production Pages deployment `ca3fd4b0-ed9d-4d2a-bcdc-eec2b554faa2`. Package CI `50861977640` and channel CI `50861977685` passed. The separate Artemis compat job `50861977697` failed at configure; that runtime is not part of this Alpha. On https://onlinegal.de5.net/ a fresh Edge session verified the deployment commit, channel, locked manifest digest, 573 runtime inventory entries and sampled file hashes (build metadata, engine, WASM, license and notice). The service worker activated, the empty game library displayed `v0.0.2alpha`, and the same-origin CatSystem2 module loaded successfully.

Local packaged UI: prior to the v2 identity update, Edge imported the user-owned directory, identified CatSystem2, opened a visible 1024×576 player canvas without an error, and returned to the game library. The follow-up v2 probe read only 31,744 bytes for identity plus 8.93 MiB while the upstream game file parser opened the same 6.89 GB directory. It verified parsing/read volume without starting the browser runtime. No claim about visual fidelity or playthrough.

Cleanup scope: remove only this task's `.test/cs2-alpha/` downloads, generated fixtures, build copies, logs and harnesses and the portable test outputs in `.test/task-catsystem2-alpha/.test/`. Keep `.test/task-catsystem2-alpha/` with its pinned build inputs for reproducibility: the primary checkout has unrelated uncommitted edits and is behind the release. The existing `.test/test-game/` and `.test/test-games/` are user-owned and MUST remain untouched.
