# Spec Delta

## ADDED Requirements

### Requirement: CatSystem2 is available only in the Alpha site

The `v0.0.2alpha` site MUST be labeled `v0.0.2alpha`, with `0.0.2-alpha` in any SemVer-constrained manager artifact metadata. Its Alpha provider and packaged runtime allowlist MUST include `catsystem2` only when the pinned runtime asset set is fully verified. Beta MUST retain the current ONS/KiriKiri allowlist and MUST NOT advertise CatSystem2 as launchable or package CatSystem2 runtime bytes.

#### Scenario: Alpha build contains verified CatSystem2

- **WHEN** the Alpha site is built from the pinned CatSystem2 Web release
- **THEN** its channel label is `v0.0.2alpha`
- **AND** its manager metadata records SemVer `0.0.2-alpha`
- **AND** the registered Alpha provider and manager package include exactly the pinned CatSystem2 runtime files

#### Scenario: Missing or modified CatSystem2 release fails closed

- **WHEN** an Alpha build has no installed release, a changed file, or an incomplete asset inventory
- **THEN** the build or verified provider setup fails closed
- **AND** it MUST NOT publish a CatSystem2 launch link whose runtime files are absent or unverified

#### Scenario: Beta remains ONS/KiriKiri-only

- **WHEN** the Beta site is built or a CatSystem2 game is detected there
- **THEN** CatSystem2 runtime bytes and a launchable provider are absent
- **AND** the game is presented as unsupported rather than started

### Requirement: CatSystem2 uses host runtime contracts

The CatSystem2 provider MUST use the host game source, runtime provider, session, input, and save interfaces. It MUST load the verified same-origin upstream standalone runtime without bundling user game data.

#### Scenario: Local game starts through the host session

- **WHEN** a supported local CatSystem2 game is opened in Alpha
- **THEN** the host passes its read-only game source to the provider
- **AND** the provider loads the same-origin pinned runtime and forwards host input and session frame calls

### Requirement: CatSystem2 serializes lifecycle work

The provider MUST map game files read-only, serialize asynchronous startup, frame, input, save, and restore operations, and dispose the upstream instance when its host session ends. Missing files, unsupported profiles/media, runtime startup errors, and stale async completions MUST NOT be reported as successful running sessions.

#### Scenario: Host closes while upstream work is pending

- **WHEN** the user closes the host session while an upstream open or frame operation is pending
- **THEN** the upstream runtime is disposed and a late completion cannot update the closed session

### Requirement: CatSystem2 derives bounded mount identity

The adapter MUST set the upstream game identity to SHA-256 over sorted relative paths, exact file sizes, and up to the first 256 bytes when each file has a confirmed bounded-read path. It MUST reuse bytes from ordinary reads for other files and MUST NOT read whole files solely for identity. This identity is not a whole-content integrity proof.

#### Scenario: Mount identity reads only safe file headers

- **WHEN** CatSystem2 resolves its installed files and opens the game
- **THEN** the identity includes every relative path and file size
- **AND** for each file whose source confirms bounded reads, it includes up to the first 256 bytes
- **AND** it does not pre-read files whose range path would materialize the whole entry
- **AND** ordinary whole-file reads contribute their first 256 bytes when already loaded
- **AND** no whole-file payload is read solely for hashing

### Requirement: CatSystem2 migrates verified legacy saves

The provider MUST accept a version 1 checkpoint only after confirming its pinned upstream full-content identity against the selected game. It MUST then migrate engine-owned records to the stable host game-record namespace without replacing newer target records.

#### Scenario: Existing full-content save is restored explicitly

- **WHEN** the user restores a version 1 adapter checkpoint created with the previous upstream full-content hash
- **THEN** the adapter computes that legacy hash only as part of the explicit restore and caches it for the mounted session
- **AND** restoration succeeds only when the legacy hash matches the currently selected game
- **AND** the adapter migrates matching native save records, platform preferences, and settings from the legacy namespace to the stable host game-record namespace without overwriting newer target records
- **AND** newly written checkpoints use adapter format version 2 and the mount identity

### Requirement: CatSystem2 uses host saves

The provider MUST write opaque upstream checkpoints using the host's game-scoped save contract. The upstream IndexedDB namespace MUST use a stable host game-record ID, independent of the mount digest. Game files MUST remain local and upstream persistence MUST NOT silently create a separate host-invisible save store.

#### Scenario: Host saves an upstream checkpoint

- **WHEN** the upstream runtime exposes a checkpoint
- **THEN** the opaque checkpoint is written using the host's game-scoped save contract
- **AND** game files remain local and upstream persistence does not silently create a separate host-invisible save store

### Requirement: CatSystem2 provenance and real-game acceptance are explicit

The build MUST pin the upstream source/release and verify the archive and exact staged file inventory by SHA-256. The distribution MUST preserve the upstream `LICENSE`, `NOTICE.md`, and bundled component notices/source materials. Synthetic tests and successful builds MUST NOT be represented as real-game acceptance; actual compatibility MUST be tested by the user with their own game files.

#### Scenario: Runtime provenance is checked

- **WHEN** a CatSystem2 release is installed or packaged
- **THEN** its source identity, archive digest, and every shipped runtime file match the committed pin
- **AND** a changed or unlisted file fails the build

#### Scenario: Real-game claim is made

- **WHEN** support is described as verified for a real game
- **THEN** the user has personally launched the game through the deployed Alpha library on repeated runs
- **AND** the record distinguishes real-game evidence from synthetic tests and build checks
