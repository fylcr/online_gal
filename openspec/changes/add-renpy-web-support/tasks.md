## 1. Ren'Py provider

- [x] 1.1 Detect complete desktop roots and extracted Web exports, and report incomplete desktop installations as unavailable.
- [x] 1.2 Register the provider and include it in the Alpha allowlist and aggregate package smoke check.
- [x] 1.3 Preserve directory handles or Blob references when reopening a local game. Skip generic ZIP expansion for Ren'Py.

## 2. Ren'Py loading

- [x] 2.1 Verify and stage the pinned Ren'Py Web 8.6.2 runtime, compressed transport and upstream license.
- [x] 2.2 Mount the launcher, Python tree and game files in a sandboxed frame. Do not execute desktop binaries or copy entire RPAs into JS memory.
- [x] 2.3 Test 128 KiB reads, sparse offsets above 4 GiB, cross-page seeks, EOF, 64-page eviction and temporary URL cleanup.
- [x] 2.4 Verify iframe handoff and startup in Edge. Three launches of the synthetic desktop fixture logged `SYNTHETIC RPA EXECUTED: ON DEMAND`; the extracted Web fixture reached its script via `game.zip`.
- [ ] 2.5 Verify provided cache reuse, generated-cache persistence across launches, and invalidation after game updates against a real desktop game.

These checks exercise the loading mechanism, not compatibility with any particular commercial game. The 8 MiB cache bounds only retained file pages. Web exports may still unpack their own `game.zip` in full.

## 3. Alpha release

- [x] 3.1 Set the Alpha site display/version to `v0.0.4alpha` / `0.0.4-alpha`.
- [x] 3.2 Publish and verify the initial manager and diagnostics prerelease `manager-v0.0.4-alpha-r1`. Do not promote it: the uncompressed Python data matches a site setup marker.
- [x] 3.3 Publish `manager-v0.0.4-alpha-r2` and verify its exact release artifacts through the Alpha lock and site build. [Run 51334511901](https://github.com/fylcr/online_gal/actions/runs/51334511901) published both archives from `6ee1168`. The downloaded archives and metadata matched their release hashes. The assembled manager passed three desktop fixture launches in Edge.
- [x] 3.4 Promote the verified lock to `main` and check the production Pages deployment.

`11e8407` reached the [production site](https://onlinegal.de5.net/) on Pages deployment `ed415d9f-0253-4940-8e87-d8312a0cbb3b`. Both [package CI](https://github.com/fylcr/online_gal/actions/runs/51335636498) and [channel CI](https://github.com/fylcr/online_gal/actions/runs/51335636518) passed. The live Alpha registry reported `v0.0.4alpha`. Both official signatures verified against the DNS trust record, and the sizes and SHA-256 digests of all six Ren'Py files matched the lock. In a fresh Edge profile the library fetched no Ren'Py resources before launch; the synthetic desktop fixture then logged `SYNTHETIC RPA EXECUTED: ON DEMAND` via the production service worker.
