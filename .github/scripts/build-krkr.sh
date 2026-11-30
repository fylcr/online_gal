#!/usr/bin/env bash
# Build the pinned KRKRSDL3 browser engine with the OnlineGal storage adapter.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source_dir="$(cd "${UPSTREAM_PATH:-$root/.ref/krkrsdl3-build}" && pwd)"
build_dir="${KRKR_BUILD_DIR:-$source_dir/out/onlinegal-web}"
out_dir="${KRKR_OUT_DIR:-$root/dist/krkr}"
export VCPKG_ROOT="${VCPKG_ROOT:-$root/.vcpkg}"
export EMSDK="${EMSDK_DIR:-${EMSDK:?Activate Emscripten 6.0.9 before building KRKRSDL3}}"
export EMSCRIPTEN_ROOT="$EMSDK/upstream/emscripten"
export PATH="$EMSCRIPTEN_ROOT:$PATH"

if [[ -n "${UPSTREAM_COMMIT:-}" && "$(git -C "$source_dir" rev-parse HEAD)" != "$UPSTREAM_COMMIT" ]]; then
  echo "KRKRSDL3 checkout does not match $UPSTREAM_COMMIT" >&2
  exit 1
fi
if [[ ! -f "$source_dir/cpp/environ/wasm/wasm_file.cpp" ]]; then
  echo "Initialize the pinned KRKRSDL3 cpp submodule before building" >&2
  exit 1
fi

export SOURCE_DATE_EPOCH="$(git -C "$source_dir" show -s --format=%ct HEAD)"
export VCPKG_KEEP_ENV_VARS="${VCPKG_KEEP_ENV_VARS:+$VCPKG_KEEP_ENV_VARS;}SOURCE_DATE_EPOCH"

# Emscripten 6.0.9 port scripts must pass numerical settings to emcc.
for port in libpng freetype; do
  sed -i 's/-sWASM_LEGACY_EXCEPTIONS={settings\.WASM_LEGACY_EXCEPTIONS}/-sWASM_LEGACY_EXCEPTIONS={int(settings.WASM_LEGACY_EXCEPTIONS)}/g' \
    "$EMSCRIPTEN_ROOT/tools/ports/$port.py"
done

if [[ ! -x "$VCPKG_ROOT/vcpkg" && ! -x "$VCPKG_ROOT/vcpkg.exe" ]]; then
  "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
fi
if [[ -n "${VCPKG_BINARY_CACHE:-}" ]]; then
  mkdir -p "$VCPKG_BINARY_CACHE"
  export VCPKG_BINARY_SOURCES="clear;files,$VCPKG_BINARY_CACHE,readwrite"
fi

node "$root/ports/krkr/krkrsdl3/patch-web.mjs" "$source_dir"
# Upstream checks LINUX before EMSCRIPTEN. Newer CMake defines LINUX on the
# runner before project(), so explicitly disable that native configuration.
cmake -S "$source_dir" -B "$build_dir" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DLINUX=OFF -DEMSCRIPTEN=ON \
  -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$EMSCRIPTEN_ROOT/cmake/Modules/Platform/Emscripten.cmake" \
  -DUSE_FFMPEG=OFF -DUSE_RENDER_VK=OFF -DENABLE_AUTOTEST=OFF
cmake --build "$build_dir" --parallel "${KRKR_BUILD_JOBS:-$(nproc)}"

for asset in index.html index.js index.wasm index.data; do
  [[ -s "$build_dir/$asset" ]] || { echo "Missing KRKRSDL3 artifact $asset" >&2; exit 1; }
done
mkdir -p "$out_dir"
for asset in index.html index.js index.wasm index.data; do
  cp "$build_dir/$asset" "$out_dir/$asset"
done
cp "$root/ports/krkr/krkrsdl3/storage.js" "$out_dir/onlinegal-storage.js"
cp "$source_dir/LICENSE" "$out_dir/LICENSE"
