#!/usr/bin/env bash
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
if [[ -n ${LIBARCHIVE_7Z_EMSDK:-} ]]; then
  set +u
  source "$LIBARCHIVE_7Z_EMSDK/emsdk_env.sh"
  set -u
fi
version=$(emcc --version)
if [[ ! $version =~ [[:space:]]4\.0\.23[[:space:]] ]]; then
  printf '%s\n' 'Activate Emscripten 4.0.23 or set LIBARCHIVE_7Z_EMSDK to its SDK directory.' >&2
  exit 1
fi

# Resolve any cached tarballs before entering the clean build directory.
archive_input=${LIBARCHIVE_7Z_ARCHIVE_TARBALL:-}
xz_input=${LIBARCHIVE_7Z_XZ_TARBALL:-}
[[ -z $archive_input ]] || archive_input=$(realpath -- "$archive_input")
[[ -z $xz_input ]] || xz_input=$(realpath -- "$xz_input")
jobs=${LIBARCHIVE_7Z_JOBS:-6}
export LC_ALL=C SOURCE_DATE_EPOCH=0
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd -- "$work"

archive_tar=libarchive-3.8.5.tar.xz
xz_tar=xz-5.8.1.tar.xz
if [[ -n $archive_input ]]; then
  cp -- "$archive_input" "$archive_tar"
else
  curl -fsSL "https://www.libarchive.org/downloads/$archive_tar" -o "$archive_tar"
fi
if [[ -n $xz_input ]]; then
  cp -- "$xz_input" "$xz_tar"
else
  curl -fsSL https://deb.debian.org/debian/pool/main/x/xz-utils/xz-utils_5.8.1.orig.tar.xz -o "$xz_tar"
fi
sha256sum -c <<EOF
d68068e74beee3a0ec0dd04aee9037d5757fcc651591a6dcf1b6d542fb15a703  $archive_tar
0b54f79df85912504de0b14aec7971e3f964491af1812d83447005807513cd9e  $xz_tar
EOF

tar -xf "$archive_tar"
tar -xf "$xz_tar"
patch --batch --forward --fuzz=0 -d libarchive-3.8.5 -p1 < "$here/libarchive-7z.patch"
emcmake cmake -G Ninja -S xz-5.8.1 -B xz-build \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE='-O2 -DNDEBUG' \
  -DBUILD_SHARED_LIBS=OFF -DXZ_THREADS=no -DXZ_NLS=OFF -DBUILD_TESTING=OFF
cmake --build xz-build --target liblzma --parallel "$jobs"

mkdir archive-build
(
  cd archive-build
  emconfigure ../libarchive-3.8.5/configure --host=wasm32-unknown-emscripten \
    --disable-shared --enable-static --disable-bsdtar --disable-bsdcpio \
    --disable-bsdcat --disable-bsdunzip --disable-acl --disable-xattr \
    --without-zlib --without-bz2lib --without-libb2 --without-iconv \
    --without-lz4 --without-zstd --with-lzma --without-openssl \
    --without-xml2 --without-expat --without-nettle --without-mbedtls \
    CPPFLAGS="-I$work/xz-5.8.1/src/liblzma/api" LDFLAGS="-L$work/xz-build" CFLAGS=-O2
  grep -qx '#define HAVE_LIBLZMA 1' config.h
  emmake make -j"$jobs" libarchive.la
)

emcc -O2 -Ilibarchive-3.8.5/libarchive -Ixz-5.8.1/src/liblzma/api "$here/sevenzip.c" \
  archive-build/.libs/libarchive.a xz-build/liblzma.a \
  -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=worker -sFILESYSTEM=0 \
  -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536 -sSTACK_SIZE=1048576 \
  -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=8388608 -sMAXIMUM_MEMORY=134217728 \
  -sEXPORTED_RUNTIME_METHODS=ccall,HEAPU8,UTF8ToString -o sevenzip.mjs
cp -- sevenzip.mjs sevenzip.wasm "$here/"
