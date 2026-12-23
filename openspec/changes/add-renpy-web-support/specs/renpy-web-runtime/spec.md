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

The manager SHALL retain file or Blob references across import and reopening, and SHALL NOT read entire RPAs for detection or mounting. The desktop runtime SHALL implement random reads with 128 KiB pages, at most 64 cached pages per instance and cleanup of each temporary page URL. It SHALL keep other game files read-only, load only Ren'Py bytecode and analysis caches from browser persistence, and persist generated cache files when browser storage is available.

#### Scenario: Seek across a page boundary

- **WHEN** Ren'Py seeks into a large archive and requests bytes spanning two uncached pages
- **THEN** the mount reads those two pages, returns the exact span and limits a short final read to EOF

#### Scenario: A file cannot be read

- **WHEN** a local page read fails
- **THEN** the runtime rejects the read and releases its temporary URL without a whole-file fallback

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
