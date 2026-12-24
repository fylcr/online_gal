#!/usr/bin/env bash
# Build in a scratch directory with Emscripten 4.0.23 activated.
set -euo pipefail
vendor="$(cd "$(dirname "$0")" && pwd)"
tarball=unrarsrc-7.3.3.tar.gz
test -f "$tarball" || curl -fSL "https://www.rarlab.com/rar/$tarball" -o "$tarball"
echo "d4221a218c58be33154e0aba4249b6f5eb022e9f72fa7ba3d61906f63be8c970  $tarball" | sha256sum -c -
tar xzf "$tarball"
cd unrar
mkdir -p "$vendor/licenses"
cp license.txt acknow.txt "$vendor/licenses/"
sdk="$(dirname "$(command -v em++)")"
cp "$sdk/LICENSE" "$vendor/licenses/emscripten.txt"
cp "$sdk/system/lib/libc/musl/COPYRIGHT" "$vendor/licenses/musl.txt"
for lib in libcxx libcxxabi libunwind; do
  cp "$sdk/system/lib/$lib/LICENSE.TXT" "$vendor/licenses/$lib.txt"
done

# Use upstream's library object list. No CLI, host filesystem, threads or writes.
flags="-Oz -std=c++17 -fexceptions -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -DRARDLL -Wno-logical-op-parentheses -Wno-switch -Wno-dangling-else"
make -j8 -f makefile -f - CXX=em++ CXXFLAGS="$flags" DEFINES= WHAT=RARDLL browser <<'MAKE'
browser: $(OBJECTS) $(LIB_OBJ)
MAKE
em++ $flags -I. "$vendor/bridge.cpp" ./*.o --no-entry -o "$vendor/unrar.mjs" \
  -sENVIRONMENT=worker -sMODULARIZE -sEXPORT_ES6 -sEXPORT_NAME=createUnrar \
  -sEXPORTED_RUNTIME_METHODS=ccall -sFILESYSTEM=0 -sDYNAMIC_EXECUTION=0 \
  -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=2097152 -sMAXIMUM_MEMORY=268435456
