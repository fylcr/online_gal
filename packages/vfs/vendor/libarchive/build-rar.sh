#!/usr/bin/env bash
set -euo pipefail

# Activate Emscripten 4.0.23 before running. Pass a prepared libarchive
# source directory to reuse a prior configure/make, or omit it for a clean build.
readonly here="$(cd "$(dirname "$0")" && pwd)"
readonly archive_name=libarchive-3.8.5.tar.xz
readonly source_hash=d68068e74beee3a0ec0dd04aee9037d5757fcc651591a6dcf1b6d542fb15a703
if [[ $# -eq 0 ]]; then
  work="$(mktemp -d)"
  trap 'rm -rf -- "$work"' EXIT
  cd "$work"
  curl -fsSLO "https://www.libarchive.org/downloads/$archive_name"
  echo "$source_hash  $archive_name" | sha256sum -c
  tar -xf "$archive_name"
  cd libarchive-3.8.5
  emconfigure ./configure --host=wasm32-unknown-emscripten \
    --disable-shared --enable-static --disable-bsdtar --disable-bsdcpio \
    --disable-bsdcat --disable-bsdunzip --disable-acl --disable-xattr \
    --without-zlib --without-bz2lib --without-libb2 --without-iconv \
    --without-lz4 --without-zstd --without-lzma --without-openssl \
    --without-xml2 --without-expat CFLAGS='-O2'
  emmake make -j4 libarchive.la
else
  cd "$1"
fi

emcc -O2 -Ilibarchive "$here/rar.c" .libs/libarchive.a \
  -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=worker -sASYNCIFY \
  -sASYNCIFY_STACK_SIZE=65536 -sSTACK_SIZE=1048576 \
  -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=16777216 -sMAXIMUM_MEMORY=134217728 \
  -sEXPORTED_RUNTIME_METHODS=ccall,HEAPU8,UTF8ToString \
  -o "$here/rar.mjs"
