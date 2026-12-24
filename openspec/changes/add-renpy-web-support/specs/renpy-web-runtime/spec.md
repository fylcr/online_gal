## ADDED Requirements

### Requirement: Detect and launch compatible desktop directories

The Alpha manager SHALL recognize a Ren'Py desktop root from a native launcher, game/ and renpy/. It SHALL require the Python entrypoint, bootstrap files and game scripts or archives before offering desktop launch. It SHALL use the verified upstream Web runtime, not the native executable.

#### Scenario: Complete desktop distribution

- **WHEN** a user selects a complete extracted desktop installation with game/*.rpa
- **THEN** the provider identifies a Ren'Py desktop candidate and mounts the Python tree, launcher and game data without requiring conversion or a user-created ZIP

#### Scenario: Incomplete desktop distribution

- **WHEN** the root has the desktop markers but lacks a Python launcher
- **THEN** the library records Ren'Py as unavailable and prevents Ren'Py launch

### Requirement: Read desktop game files on demand

The manager SHALL retain file or Blob references across import and reopening, and SHALL NOT read entire RPAs for detection or mounting. The desktop runtime SHALL implement random reads with 128 KiB pages, at most 64 cached pages per instance and cleanup of each temporary page URL.

#### Scenario: Seek across a page boundary

- **WHEN** Ren'Py seeks into a large archive and requests bytes spanning two uncached pages
- **THEN** the mount reads those two pages, returns the exact span and limits a short final read to EOF

#### Scenario: A file cannot be read

- **WHEN** a local page read fails
- **THEN** the runtime rejects the read and releases its temporary URL without a whole-file fallback

### Requirement: Prepare the pinned desktop engine in Edge

The manager SHALL decode raw DEFLATE for the pinned Web engine data and WASM via byte buffers before constructing their Blobs. It SHALL identify the failing asset if decompression fails. This path SHALL NOT inflate local game archives or Web exports.

#### Scenario: Edge rejects Blob consumption of a decompression stream

- **WHEN** the compressed runtime assets are valid but the browser cannot turn the transformed response directly into a Blob
- **THEN** the host still delivers byte-exact data and WASM to the sandbox without intercepting iframe fetches

### Requirement: Play local desktop movies without unpacking the archive

For Ren'Py 8.6.2 WebAudio games whose index contains local videos, the manager SHALL provide a build-packaged conditional movie bridge in the sandbox. It SHALL retain engine resolution order and restrict URL substitution to movie channels with supported loose files or validated contiguous RPA ranges.

#### Scenario: An opening movie is in an RPA

- **WHEN** the engine resolves a movie to a mounted game archive and an in-bounds byte range
- **THEN** the sandbox passes the local slice as a Blob URL to the WebAudio video queue without copying the entire archive or serializing the movie into a Python list

#### Scenario: No eligible movie

- **WHEN** the engine version, video index, channel or local file range is unsuitable
- **THEN** no movie URL is substituted and the original engine path remains in use

### Requirement: Isolate local games

The host SHALL run Ren'Py without same-origin privileges and send local files only to the active game frame.

#### Scenario: Another window sends the ready message

- **WHEN** the ready message comes from a different window or repeats after delivery
- **THEN** the host does not send any files in response

### Requirement: Detect an extracted Web export

The provider SHALL require index.html with gameZipURL, game.zip, renpy-pre.js, renpy.js, renpy.data and renpy.wasm at the root for Web export launch. The manager SHALL NOT mount game.zip through generic archive handling.

#### Scenario: Complete Web export

- **WHEN** the user selects an extracted official Web export
- **THEN** the frame receives Blob-backed assets and passes game.zip to the export's own loader

#### Scenario: Partial Web export

- **WHEN** a required Web runtime asset is missing
- **THEN** the directory is not classified as a runnable Ren'Py Web export
