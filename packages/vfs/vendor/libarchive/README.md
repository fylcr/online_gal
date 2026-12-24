# libarchive RAR WASM

The decoder builds from [libarchive 3.8.5](https://www.libarchive.org/downloads/libarchive-3.8.5.tar.xz), SHA-256 `d68068e74beee3a0ec0dd04aee9037d5757fcc651591a6dcf1b6d542fb15a703`, with Emscripten 4.0.23 (`7a5d93b50f6a3a35e85a0d2fc9e667b8498e6aed`). Activate that SDK in Linux or WSL and run `bash packages/vfs/vendor/libarchive/build-rar.sh` from the repository root. The script verifies the archive and links `rar.c` with the RAR4/RAR5 readers. It needs curl, tar with XZ support, sha256sum, and GNU Make.

`rar.c` exposes libarchive read, skip, and seek callbacks and uses Asyncify to await source reads in the worker. The build starts with 16 MiB of linear memory and caps growth at 128 MiB. The VFS rejects solid RAR4 before decoding. RAR5 uses a separate bounded header index so listing a solid archive avoids replay. For solid RAR5, libarchive replays earlier blocks while selecting the member. The VFS accounts for that work before creating a worker. Plain RAR5 can skip earlier blocks without charging their unpacked sizes.

| Artifact | SHA-256 |
| --- | --- |
| `rar.mjs` | `f32010a519e157b99e112c511cc260ef1fb2faa13762a04c673ac1b3df3ca089` |
| `rar.wasm` | `3b96548e63baa62d0181942620eca7289d65f295e6ad860526de061060cb7daf` |

The [libarchive notices](licenses/) apply to this build. Emscripten and the linked runtime notices are shared with the [7z build](../libarchive-7z/licenses/). The fixture generator uses the independently installed RAR 6.23 command. This decoder ships no RAR or UnRAR binaries.
