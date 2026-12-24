# Design

## Goals

- Preserve pristine upstream inputs and source provenance.
- Keep each patch narrow, independently enabled, and independently removable.
- Prefer supported extension points and configuration; use semantic source/artifact transforms only when needed.
- Make upstream drift visible at build time instead of silently shipping an unapplied or misapplied patch.

## Patch classes

### A. Engine-wide static build patches

Use for an engine behavior defect that is common to all supported games in that engine scope. Implement it in the engine host/port source and package the resulting behavior during the normal build. If upstream source or a generated artifact must be transformed, apply it to an isolated staging copy and retain the pristine input. The shipped runtime does not search for or rewrite source at game launch.

### B. Conditional engine hooks for a game class

Use when an optimization benefits only a recognizable class of games or when benefit depends on the selected game's contents or runtime state. The hook is authored and packaged during the build, but the host activates it only after the game's eligibility predicate matches and the optimization is justified for that class. Recognizing the engine alone is never sufficient. The hook must not edit imported game files and must state its eligibility evidence, storage and isolation boundaries, fallback behavior, and invalidation rule.

Both classes are scoped to an engine. Class A is common across that engine's supported games; class B is conditional for a defined subset. A class B hook must not be enabled unconditionally for every game using that engine.

## Patch manifest and application

Each patch has a stable ID, class (A or B), target engine and version range, rationale, preconditions, and validation instructions. Static patches also declare input digest/provenance, target symbol or semantic anchor, expected match count, and output checks. The patch runner applies patches to a temporary staging tree and records a deterministic manifest of upstream digest, patch IDs, and resulting artifact digests.

Patch application is atomic. An unmet precondition, ambiguous/missing anchor, unexpected match count, or failed postcondition stops the build. Patches never target line numbers and never replace whole upstream files to change a local behavior. If upstream has fixed the issue or changed the relevant semantics, maintainers review and remove/adapt the patch explicitly.

## Ren'Py application

Ren'Py desktop startup compiles Python snippets and Ren'Py's bytecode cache validates individual entries against source-derived keys. Treat the cache optimization as an engine-wide class A fix: all desktop Ren'Py games use the same supported Web runtime/cache format, while stale entries are rejected by Ren'Py. The host transfers only `game/cache/bytecode-312.rpyb` through the isolated frame and persists it under the host game record. Cache identity includes non-cache file metadata and exact Web engine version; unavailable identity or storage falls back to ordinary compilation. The parent never deserializes cache contents.

The hook must not persist saves or arbitrary game files, must bound accepted cache size and message paths, and must not grant the game frame same-origin privileges. This is not a claim that RPA media paging is fast; page I/O and image decoding remain separately measurable costs.

Scene-transition performance remains a separate measured concern: cache reuse does not claim to improve RPA page I/O, image decoding, prediction, texture upload, or rendering.

### Desktop startup and movies (Web 8.6.2)

- `renpy-engine-inflate` (A): prepare the two verified Alpha runtime binaries in the host with `DecompressionStream` → `arrayBuffer()` → `Blob`. Edge can reject `.blob()` on the transformed response even after a successful download. The input archive and six transport files remain pinned by `packages/plugin-system/alpha-channel.lock.json`. No upstream files are rewritten.
- `renpy-local-movie` (B): the packaged MEMFS initialization script checks the desktop Python version, WebAudio and the engine's own game file index. Only a game with supported video entries registers a display-start callback. After WebAudio sets up its proxies, wrap `play` and `queue` once. Only movie channels can substitute a sandbox-local `url:` for a loose video or a contiguous `IOSubFile` range under `game/`. Leave incompatible streams, ordinary audio, existing URLs and Web exports unchanged. Never overwrite a same-named script, write to the imported directory or send movie URLs to the parent. URL reuse is per frame and expires with it.
- Regression checks: `test/renpy-web.test.mjs` covers unpacking, malformed inputs and slice bounds. In foreground Edge also verify a desktop archive containing a WebM intro reaches the interactive menu, and the no-video fixture still runs. Re-check the version guard, display callback and video queue contract on engine upgrades.

## Upgrade behavior

For each Ren'Py version update, re-check the hook protocol and cache format. For static patches, verify the exact new upstream input and guarded anchors. If upstream natively resolves an issue, remove the redundant patch after confirming equivalent behavior. Never relax a failed guard to force a build through.
