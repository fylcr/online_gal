# CatSystem2 Web Alpha Runtime

## Purpose

Allow the browser app's `v0.0.2alpha` build to recognize and run supported CatSystem2 Web games using the pinned upstream standalone runtime, without expanding the public Beta engine scope.

## Changes

- Add a host adapter for `retrom-project/catsystem2-web` v0.11.0, pinned to commit `e7e02a95a630cb47a3ff76e79060b3304b88a004` and its verified standalone release assets.
- Bridge game-directory access, async runtime lifecycle/frame pacing, host input, and checkpoint saves through the existing engine/provider/session contracts.
- Include CatSystem2 only in the Alpha provider/asset allowlist. Keep the Beta provider list and its unavailable-engine behavior unchanged.
- Advance the Alpha site display to `v0.0.2alpha` (SemVer `0.0.2-alpha`) and publish the corresponding immutable manager artifact and lock.
- Preserve upstream notices and provide the runtime only; do not bundle or redistribute game data.

## Non-goals

- CatSystem2 support in Beta or a change to the approved Beta engine set.
- Compatibility claims for every CatSystem2 title. Real-game acceptance remains a user-run check.
- Server upload, remote game hosting, or bundling proprietary game content.
