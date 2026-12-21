# Design: CatSystem2 Web Alpha Runtime

## Scope and release boundary

The adapter is an opt-in `@online-gal/engine-core-catsystem2-web` provider. Its runtime ID is `catsystem2`. The standalone provider can identify games without its assets, but the app only registers it in the verified Alpha build. The Alpha site bundles the pinned CatSystem2 Web v0.11.0 release under `/engines/catsystem2/v0.11.0/`; only the Alpha compile-time provider allowlist includes it. Beta's allowlist remains exactly the existing ONS/KiriKiri subset.

The site label is `v0.0.2alpha`. The semver-constrained site version field is `0.0.2-alpha`; this does not change the independently versioned app package, diagnostics protocol, or runtime version numbers. The aggregate separately adds a package in 0.1.16.

## Runtime adapter

- Keep the upstream standalone module tree intact and load its runtime from the same-origin verified mount; do not embed its standalone page or a second application loop.
- Adapt the existing `GameSource` to upstream's asynchronous file map. Provide read-only metadata and offset/count reads; never copy the user's game directory to a server.
- Adapt the host's synchronous session/frame contract to the upstream asynchronous open/tick/close lifecycle. Frames must serialize, reject stale async completions after close, and surface startup or frame failures through the existing session path.
- Forward host keyboard/pointer input through the existing input contract. Preserve teardown ownership and close the upstream runtime when the host session ends.
- Map upstream checkpoint bytes through the host save store. Keep the upstream save format opaque, scoped to the host's game record, and avoid writing upstream IndexedDB state as a second host persistence system.
- Give each mount a SHA-256 identity over sorted relative file paths, exact file sizes, and up to the first 256 bytes of each file whose source explicitly confirms a bounded range read. Do not infer bounded reads from a global random-access flag: archive entries and save-overlay overrides may materialize a whole file. For other files, reuse bytes already loaded by ordinary game-file reads and never load a whole file solely for identity. A body replacement with unchanged path, size, and first 256 bytes can retain the identity; it is a lightweight save restore guard, not a whole-directory integrity digest.
- New saves use adapter format version 2 with the mount identity. Upstream IndexedDB storage uses the stable host game-record ID rather than the mount identity. A legacy version 1 checkpoint is accepted only on explicit restore: compute the upstream full-content identity then, once per session, compare it to the saved identity, migrate matching native save records and settings to the stable host namespace without overwriting newer target records, and rebind the checkpoint in memory. Never eagerly scan an old game's entire content to initialize a session.
- Detection is not a compatibility guarantee. The runtime must report unsupported profiles/media or missing runtime assets as unavailable rather than claiming every CatSystem2 title can start.

## Pinned assets and legal provenance

`ports/catsystem2/release.mjs` pins the GitHub release archive size/hash, source commit, and per-file manifest. `ports/catsystem2/install.mjs` verifies the archive before extracting into the port's own output directory and validates the installed tree. Alpha asset staging and the manager artifact lock must use the exact same release file list and SHA-256 values; missing, changed, or extra runtime files fail closed. Upstream `LICENSE`, `NOTICE.md`, component notices, and source bundles remain in the served distribution. Do not commit or serve `.test` game fixtures.

The upstream project declares MPL-2.0; its NOTICE describes CatSystemKit/GARbro-derived code and other separately licensed components. Preserve these upstream notices and assess any component notices separately; the repository's GPL declaration is not a replacement for them.

## Build, tests, and publication

- `npm run build:alpha` first installs/verifies the pinned CatSystem2 release, fetches other Alpha engines, then builds the app with the Alpha allowlist.
- `alphaInputs` supplies the complete CatSystem2 asset inventory to both staging and manager packaging; duplicate IDs are rejected/avoided.
- The official manager workflow builds and publishes the immutable `manager-v0.0.2-alpha-r3` prerelease from its exact source tag. The Alpha channel lock is updated only from that workflow's verified metadata and assets; the normal Pages build verifies and assembles that exact lock.
- CI covers the pinned asset inventory, provider gating, manager artifact integrity, and site registry label. Local/browser smoke tests may use synthetic fixtures. The real game in `.test` is not an automated release gate: user must perform repeated real-game acceptance before claiming compatibility.

## Risks and mitigations

| Risk                                                                                 | Mitigation                                                                                                                                |
| ------------------------------------------------------------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------------- |
| Upstream async runtime outlives host session                                         | Serialize frame operations, cancel/ignore stale completions, and exercise disposal tests.                                                 |
| A source can advertise random access while one file's range path still materializes the whole entry | Require a per-path bounded-read capability before prefetching headers; otherwise reuse the ordinary game read.                         |
| Header identity can collide when payload changes preserve file path, size and prefix | Do not treat it as a content integrity proof; use it only for host checkpoint matching. |
| Large distribution or upstream asset drift                                           | Pin archive + file hashes, build only from verified release, and assert exact staged/package inventory.                                   |
| Game compatibility varies                                                            | Report unsupported profiles/media; describe runtime support without claiming universal compatibility; user tests real game.               |
| Beta accidentally advertises CatSystem2                                              | Keep its existing allowlist/spec and test Beta output has no CatSystem2 mount or launch action.                                           |
| Upstream license obligations omitted                                                 | Retain the upstream release's notices/source bundle and list provenance in `THIRD_PARTY_NOTICES.md`.                                      |
