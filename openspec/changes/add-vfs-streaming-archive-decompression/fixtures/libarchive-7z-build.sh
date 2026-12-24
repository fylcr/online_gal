#!/usr/bin/env bash
# Run under WSL. Inputs, intermediate files, and artifacts live under task212-tools.
set -eo pipefail
probe=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
tools=$(cd -- "$probe/../../../../../task212-tools" && pwd)
out="$tools/libarchive-7z"
sdk=${LIBARCHIVE_7Z_EMSDK:-$tools/rar-probe/emsdk-4.0.23}
# On Task 212 the extracted Linux SDK lives here, alongside the Drive D launcher sources.
if [[ ! -x "$sdk/upstream/emscripten/emcc" && -z ${LIBARCHIVE_7Z_EMSDK:-} ]]; then
  sdk="$HOME/task212-rar/emsdk-4.0.23"
fi
source "$sdk/emsdk_env.sh"
emcc --version
mkdir -p "$out"
cd "$out"
archive_tar="$tools/rar-probe/libarchive-3.8.5.tar.xz"
xz_tar=xz-5.8.1.tar.xz
if [[ ! -f "$xz_tar" ]]; then
  curl -fLsS --connect-timeout 5 --max-time 20 \
    https://deb.debian.org/debian/pool/main/x/xz-utils/xz-utils_5.8.1.orig.tar.xz -o "$xz_tar.part"
  mv -- "$xz_tar.part" "$xz_tar"
fi
printf '%s  %s\n' \
  d68068e74beee3a0ec0dd04aee9037d5757fcc651591a6dcf1b6d542fb15a703 "$archive_tar" \
  0b54f79df85912504de0b14aec7971e3f964491af1812d83447005807513cd9e "$xz_tar" | sha256sum -c
[[ -f libarchive-3.8.5/configure ]] || tar -xf "$archive_tar"
[[ -f xz-5.8.1/CMakeLists.txt ]] || tar -xf "$xz_tar"

emcmake cmake -G Ninja -S xz-5.8.1 -B xz-build \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE='-O2 -DNDEBUG' \
  -DBUILD_SHARED_LIBS=OFF -DXZ_THREADS=no -DXZ_NLS=OFF -DBUILD_TESTING=OFF
cmake --build xz-build --target liblzma --parallel "${LIBARCHIVE_7Z_JOBS:-6}"

mkdir -p archive-build
(
  cd archive-build
  if [[ ! -f Makefile ]]; then
    emconfigure ../libarchive-3.8.5/configure --host=wasm32-unknown-emscripten \
      --disable-shared --enable-static --disable-bsdtar --disable-bsdcpio \
      --disable-bsdcat --disable-bsdunzip --disable-acl --disable-xattr \
      --without-zlib --without-bz2lib --without-libb2 --without-iconv \
      --without-lz4 --without-zstd --with-lzma --without-openssl \
      --without-xml2 --without-expat --without-nettle --without-mbedtls \
      CPPFLAGS="-I$out/xz-5.8.1/src/liblzma/api" LDFLAGS="-L$out/xz-build" CFLAGS=-O2
  fi
  grep -qx '#define HAVE_LIBLZMA 1' config.h
  emmake make -j"${LIBARCHIVE_7Z_JOBS:-6}" libarchive.la
)

[[ ${1:-} != --libs-only ]] || exit 0
emcc -O2 -Ilibarchive-3.8.5/libarchive -Ixz-5.8.1/src/liblzma/api \
  "$probe/libarchive-7z-probe.c" archive-build/.libs/libarchive.a xz-build/liblzma.a \
  -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=worker -sFILESYSTEM=0 -sALLOW_MEMORY_GROWTH \
  -sINITIAL_MEMORY=8388608 -sMAXIMUM_MEMORY=134217728 \
  -sASYNCIFY -sEXPORTED_RUNTIME_METHODS=HEAPU8,UTF8ToString,ccall -Wl,-Map,libarchive-7z-probe.map \
  -o libarchive-7z-probe.mjs
wc -c libarchive-7z-probe.{mjs,wasm}
