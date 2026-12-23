# Build-time engine patches and game-specific runtime hooks

## Why

Engine ports need targeted compatibility and performance fixes without maintaining modified upstream source trees. Patches must survive unrelated upstream changes, fail closed when their target behavior changes, and keep upstream upgrades reviewable.

## What Changes

- Define an engine-scoped patch model separating engine-wide static build transformations (A) from conditional runtime hooks for a defined class of games using that engine (B).
- Require every patch to declare its target, applicability, expected match count, version/provenance, and validation evidence.
- Specify that upstream inputs remain immutable and that transformed outputs are created in isolated build staging.
- Apply the model first to Ren'Py startup and transition performance, focusing on reusable compiled-script caches and safe per-game cache identity.

## Capabilities

### New Capabilities

- `engine-build-patches`: guarded build-time patches and eligibility-gated hooks for engine-specific game classes.
- `renpy-performance`: per-game Ren'Py performance support that reuses valid compiled Python cache and keeps game files untouched.

## Impact

Applies as a design reference to all engine ports. This change implements only the Ren'Py portion. It does not change other engine runtimes, game files, the generic VFS, or the upstream Ren'Py repository.
