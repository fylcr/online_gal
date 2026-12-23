## ADDED Requirements

### Requirement: Detect an extracted Ren'Py Web Application export

The platform SHALL identify an extracted Ren'Py Web Application directory as runnable only when its root contains `index.html`, `game.zip`, a `gameZipURL` setting in `index.html`, and at least one of `renpy-pre.js`, `renpy.js`, or `renpy.wasm`.

#### Scenario: Complete Web export

- **WHEN** the selected directory contains the complete root Web export layout
- **THEN** the Ren'Py provider reports a high-confidence runnable match with evidence for the runtime and `game.zip`

#### Scenario: Incomplete or unrelated Web directory

- **WHEN** the directory is missing the loader setting, game archive, or all Ren'Py runtime markers
- **THEN** the Ren'Py provider does not report a runnable match

### Requirement: Identify desktop Ren'Py distributions honestly

The platform SHALL recognize a desktop Ren'Py distribution from a root native launcher and non-empty `game/` and `renpy/` directories, and SHALL report that match as unavailable for browser execution.

#### Scenario: Desktop distribution selected

- **WHEN** a desktop Ren'Py directory is imported
- **THEN** the library records Ren'Py with unavailable status and does not start the generic iframe runtime

### Requirement: Keep Ren'Py Web assets lazy

The platform SHALL pass Ren'Py Web scripts, WebAssembly files and `game.zip` to the iframe as Blob values when the source supports Blob access. It SHALL NOT convert these complete assets into JavaScript byte arrays or mount `game.zip` through the generic archive layer.

#### Scenario: Large Web export asset requested

- **WHEN** Ren'Py requests a local script, WebAssembly file, or `game.zip`
- **THEN** the host sends Blob-backed values to the iframe, which creates local Blob URLs and uses native Fetch/XHR for the request
