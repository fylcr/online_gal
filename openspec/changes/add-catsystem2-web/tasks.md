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
   - [ ] Push the final candidate and verify the production Pages build/deployment, channel label `v0.0.2alpha`, and deployed CatSystem2 file hashes.
4. Verification and acceptance
   - [x] Run typecheck, relevant adapter/provider/save/static-asset tests, and the official manager/site build checks.
   - [x] Exercise synthetic browser lifecycle, checkpoint roundtrip, cancellation and teardown. Keep user-requested local read-only smoke checks separate from personal acceptance; never copy game contents into a release or send them over the network.
   - [ ] User performs the real-game launch in `.test` via the deployed Alpha library: discard one warm-up, then complete two consistent launches to a recognizable screen. Record only the result, not game contents; leave this open until the user supplies evidence.

Preflight: strict OpenSpec validation and npm run check passed; portable tests: 705 passed, 2 skipped, 0 failed with the pinned Artemis source and native zlib. Edge loaded the synthetic game, rejected an invalid save, restored a valid checkpoint, resumed and disposed cleanly. The user-requested local read-only game smoke detected CatSystem2 and advanced to frame 386 (397 after resuming) at 1024×576. This is not a visual compatibility verdict. Browser requests were restricted to the local test server.

Release: GitHub Actions preflight `50860780373` and publish `50860994219` succeeded for `5e60cf212b705d904fa6545e8725029909aaee60`. Both release archives, manifests and source metadata were checked against the tag. The locked Pages build passed its channel checks, including all 573 CatSystem2 files. Edge opened the packaged game library, imported the synthetic directory, and reached `/play` with frames advancing.

The existing `.test/test-game/` and `.test/test-games/` are user-owned and MUST remain untouched. Any task-local logs/screenshots/downloads are confined to a separate `.test/` task directory and cleaned individually after their evidence is recorded; do not use broad cleanup.
