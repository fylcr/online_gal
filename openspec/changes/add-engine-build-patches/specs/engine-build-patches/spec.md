## ADDED Requirements

### Requirement: Classify engine fixes by scope

The project SHALL classify changes for each engine as engine-wide static build patches (A) or conditional runtime hooks for a defined game class (B). Class A SHALL address a behavior common to the engine's supported games and SHALL be applied during build without runtime source rewriting. Class B SHALL be packaged during build and SHALL activate only when a declared game-class eligibility predicate matches; identifying the engine alone SHALL NOT be sufficient.

#### Scenario: Universal behavior fix

- **WHEN** a behavior defect applies to all supported games and can be corrected in a generated runtime
- **THEN** the port applies a guarded class A patch during build and preserves pristine upstream inputs

#### Scenario: Game-specific optimization

- **WHEN** an optimization benefits only a recognizable class of games or depends on a game's files or runtime state
- **THEN** the port packages a class B hook and activates it only for games matching the declared predicate, without modifying game files

### Requirement: Guard patch application

Every source or artifact patch SHALL identify its upstream provenance, target semantic anchor, preconditions, expected match count, and postconditions. The build SHALL fail if any guard does not match exactly. Patches SHALL NOT rely on line numbers or replace an entire upstream file for a local behavior change.

#### Scenario: Upstream target drift

- **WHEN** an upstream update removes, duplicates, or changes a patch target
- **THEN** the build fails with the patch ID and failed guard

#### Scenario: Upstream already fixes the issue

- **WHEN** the upstream version provides equivalent behavior
- **THEN** maintainers verify equivalence and remove or disable the now redundant patch explicitly

### Requirement: Preserve upstream provenance

The port SHALL keep verified upstream archives and source trees immutable and apply changes only in an isolated build staging area. The produced runtime SHALL record the upstream version/digest and applied patch IDs.

#### Scenario: Patch staging

- **WHEN** a patched runtime is built
- **THEN** the verified original remains unchanged and the output inventory identifies the exact patch set
