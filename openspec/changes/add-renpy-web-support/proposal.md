# Proposal

## Why

Ren'Py has separate desktop and Web distributions. Desktop folders contain a native launcher, Python/runtime files and game data, so the generic browser iframe cannot execute them. Official Ren'Py Web Application exports already include a browser runtime and can run inside the existing HTML5 host when their files stay lazy and the `game.zip` Blob is passed to the loader without whole-file conversion.

## What Changes

- Recognize extracted official Ren'Py Web Application directories and run them with the existing web host.
- Recognize desktop Ren'Py directories as Ren'Py while reporting them unavailable in the browser.
- Preserve Blob-backed Ren'Py import files and route `game.zip` requests through the browser's native Blob Fetch/XHR path without whole-file conversion.
- Include the provider in the `v0.0.4alpha` runtime allowlist and document the compatibility boundary.

## Capabilities

### New Capabilities

- `renpy-web-runtime` defines detection and browser execution of extracted official Ren'Py Web Application exports.

## Impact

- `packages/engine/core/web-html5/` hosts the provider using the existing iframe runtime.
- `packages/core/` records per-game availability, keeps large Ren'Py import files as Blobs, and leaves `game.zip` mounted as a file for the Ren'Py loader.
- Desktop Ren'Py execution, `.rpa` interpretation and conversion of desktop games to Web exports remain unsupported.
