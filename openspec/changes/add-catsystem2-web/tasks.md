# Tasks

1. Source and notices
   - [x] Pin upstream `catsystem2-web` v0.11.0, source commit `e7e02a95a630cb47a3ff76e79060b3304b88a004`, archive SHA-256, build metadata and per-file SHA-256 manifest.
   - [x] Add a verified installer confined to `ports/catsystem2/out/`; preserve upstream LICENSE, NOTICE, component licenses and source bundles in the served release.
   - [x] Document CatSystem2 provenance in `THIRD_PARTY_NOTICES.md`.
2. Host adapter
   - [x] Add `catsystem2` provider/runtime using the existing `GameSource`, session, input and host save interfaces.
   - [x] Bridge upstream asynchronous startup/frame/close lifecycle safely and use host save slots for opaque upstream checkpoints.
   - [x] Add the local-directory launch action and fail closed for unavailable assets/unsupported content.
3. Alpha-only release wiring
   - [x] Add CatSystem2 to the Alpha engine/asset inventory and keep the Beta engine allowlist unchanged.
   - [x] Ensure `build:alpha` installs the pinned core before staging and deduplicate the compile-time provider allowlist.
   - [x] Build and verify official manager prerelease `manager-v0.0.2-alpha-r1` from the exact tagged commit; update `alpha-channel.lock.json` only from verified release metadata.
   - [x] Push the final candidate and verify the production Pages build/deployment, channel label `v0.0.2alpha`, and deployed CatSystem2 file hashes.
4. Verification and acceptance
   - [x] Run typecheck, relevant adapter/provider/save/static-asset tests, and the official manager/site build checks.
   - [x] Exercise synthetic browser lifecycle, checkpoint roundtrip, cancellation and teardown. Keep user-requested local read-only smoke checks separate from personal acceptance; never copy game contents into a release or send them over the network.
   - [ ] User performs the real-game launch in `.test` via the deployed Alpha library: discard one warm-up, then complete two consistent launches to a recognizable screen. Record only the result, not game contents; leave this open until the user supplies evidence.

Preflight: strict OpenSpec validation and npm run check passed; portable tests: 705 passed, 2 skipped, 0 failed with the pinned Artemis source and native zlib. Edge loaded the synthetic game, rejected an invalid save, restored a valid checkpoint, resumed and disposed cleanly. The user-requested local read-only game smoke detected CatSystem2 and advanced to frame 386 (397 after resuming) at 1024×576. This is not a visual compatibility verdict. Browser requests were restricted to the local test server.

Release: GitHub Actions preflight `50860780373` and publish `50860994219` succeeded for `5e60cf212b705d904fa6545e8725029909aaee60`. Both release archives, manifests and source metadata were checked against the tag. The locked Pages build passed its channel checks, including all 573 CatSystem2 files. Edge opened the packaged game library, imported the synthetic directory, and reached `/play` with frames advancing.

Deployment: `75b353fd4330c405393be5b7ce568ec33699be59` reached production Pages deployment `ca3fd4b0-ed9d-4d2a-bcdc-eec2b554faa2`. Package CI `50861977640` and channel CI `50861977685` passed. The separate Artemis compat job `50861977697` failed at configure; that runtime is not part of this Alpha. On https://onlinegal.de5.net/ a fresh Edge session verified the deployment commit, channel, locked manifest digest, 573 runtime inventory entries and sampled file hashes (build metadata, engine, WASM, license and notice). The service worker activated, the empty game library displayed `v0.0.2alpha`, and the same-origin CatSystem2 module loaded successfully.

Local packaged UI: Edge imported a read-only directory handle, identified CatSystem2, opened a visible 1024×576 player canvas without an error, and returned to the game library. An initial 45 s timeout was too short: during the instrumented run the upstream game fingerprint read roughly 6.4 GiB and the canvas was visible at the 46 s sample. The test used the locked manager on loopback, not a remote game upload. No claim about visual fidelity or playthrough.

Cleanup scope: remove only this task's `.test/cs2-alpha/` downloads, generated fixtures, build copies, logs and harnesses and the portable test outputs in `.test/task-catsystem2-alpha/.test/`. Keep `.test/task-catsystem2-alpha/` with its pinned build inputs for reproducibility: the primary checkout has unrelated uncommitted edits and is behind the release. The existing `.test/test-game/` and `.test/test-games/` are user-owned and MUST remain untouched.
