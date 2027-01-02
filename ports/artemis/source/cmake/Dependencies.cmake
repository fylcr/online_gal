# Artemis third-party dependency targets.
#
# Included by the top-level CMakeLists.txt after
#   project(artemis ... LANGUAGES C CXX)
# and expects:
#   ARTEMIS_DEPS  absolute path to the directory produced by
#                 node tools/dependencies.mjs --offline --cache ... --dest ...
#
# Consumers only need:
#   target_link_libraries(artemis PRIVATE engine_deps)
#
# No network access, install rules, or in-source writes happen here.
# Generated headers and license copies go to the build tree.

if(TARGET engine_deps)
  return()
endif()

if(NOT DEFINED ARTEMIS_DEPS OR "${ARTEMIS_DEPS}" STREQUAL "")
  message(FATAL_ERROR
    "ARTEMIS_DEPS is not set. Run tools/dependencies.mjs to unpack the locked "
    "sources and configure with -DARTEMIS_DEPS=<absolute directory>.")
endif()
if(NOT IS_ABSOLUTE "${ARTEMIS_DEPS}")
  message(FATAL_ERROR "ARTEMIS_DEPS must be an absolute path: ${ARTEMIS_DEPS}")
endif()
file(TO_CMAKE_PATH "${ARTEMIS_DEPS}" ARTEMIS_DEPS)
string(REGEX REPLACE "/$" "" ARTEMIS_DEPS "${ARTEMIS_DEPS}")
if(NOT IS_DIRECTORY "${ARTEMIS_DEPS}")
  message(FATAL_ERROR "ARTEMIS_DEPS does not exist: ${ARTEMIS_DEPS}")
endif()

foreach(required IN ITEMS
    "lua-5.1.5/src/lua.h"
    "lua-5.1.5/src/lauxlib.h"
    "lua-5.1.5/src/lualib.h"
    "lua-5.1.5/COPYRIGHT"
    "zlib-1.3.1/zlib.h"
    "zlib-1.3.1/LICENSE"
    "libogg-1.3.5/include/ogg/ogg.h"
    "libogg-1.3.5/include/ogg/config_types.h.in"
    "libogg-1.3.5/COPYING"
    "libtheora-1.1.1/include/theora/theoradec.h"
    "libtheora-1.1.1/include/theora/theora.h"
    "libtheora-1.1.1/COPYING"
    "libtheora-1.1.1/LICENSE"
    "jpeg-9f/jpeglib.h"
    "jpeg-9f/jconfig.txt"
    "jpeg-9f/README"
    "stb/stb_image.h"
    "freetype-VER-2-14-3/include/ft2build.h"
    "freetype-VER-2-14-3/docs/FTL.TXT"
    "stb/stb_vorbis.c"
    "stb/LICENSE")
  if(NOT EXISTS "${ARTEMIS_DEPS}/${required}")
    message(FATAL_ERROR
      "ARTEMIS_DEPS is incomplete: missing ${ARTEMIS_DEPS}/${required}. "
      "Re-run node tools/dependencies.mjs --offline --cache <cache> --dest <new dir>.")
  endif()
endforeach()

if(NOT EMSCRIPTEN)
  message(WARNING
    "Dependencies.cmake is intended for the Emscripten toolchain "
    "(emcmake, Emscripten 6.0.9); CMAKE_SYSTEM_NAME is ${CMAKE_SYSTEM_NAME}.")
else()
  message(STATUS "Artemis dependencies: Emscripten ${EMSCRIPTEN_VERSION}, ARTEMIS_DEPS=${ARTEMIS_DEPS}")
endif()

set(ARTEMIS_DEPS_LUA_DIR "${ARTEMIS_DEPS}/lua-5.1.5")
set(ARTEMIS_DEPS_ZLIB_DIR "${ARTEMIS_DEPS}/zlib-1.3.1")
set(ARTEMIS_DEPS_OGG_DIR "${ARTEMIS_DEPS}/libogg-1.3.5")
set(ARTEMIS_DEPS_THEORA_DIR "${ARTEMIS_DEPS}/libtheora-1.1.1")
set(ARTEMIS_DEPS_STB_DIR "${ARTEMIS_DEPS}/stb")

# ---------------------------------------------------------------------------
# Generated headers (never write into the unpacked source tree).
# ---------------------------------------------------------------------------
set(ARTEMIS_DEPS_GENERATED_INCLUDE "${CMAKE_BINARY_DIR}/generated/artemis_deps/include")
file(MAKE_DIRECTORY "${ARTEMIS_DEPS_GENERATED_INCLUDE}/ogg")

# libogg 1.3.5: include/ogg/config_types.h.in -> build/include/ogg/config_types.h
# Emscripten provides <stdint.h>, <inttypes.h> and <sys/types.h>.
set(INCLUDE_INTTYPES_H 1)
set(INCLUDE_STDINT_H 1)
set(INCLUDE_SYS_TYPES_H 1)
set(SIZE16 "int16_t")
set(USIZE16 "uint16_t")
set(SIZE32 "int32_t")
set(USIZE32 "uint32_t")
set(SIZE64 "int64_t")
set(USIZE64 "uint64_t")
configure_file(
  "${ARTEMIS_DEPS_OGG_DIR}/include/ogg/config_types.h.in"
  "${ARTEMIS_DEPS_GENERATED_INCLUDE}/ogg/config_types.h"
  @ONLY)

# ---------------------------------------------------------------------------
# Lua 5.1.5 (MIT). Static library without standalone lua.c, luac.c, print.c.
# ---------------------------------------------------------------------------
set(ARTEMIS_LUA_SOURCES
  lapi.c lauxlib.c lbaselib.c lcode.c ldblib.c ldebug.c ldo.c ldump.c
  lfunc.c lgc.c linit.c liolib.c llex.c lmathlib.c lmem.c loadlib.c
  lobject.c lopcodes.c loslib.c lparser.c lstate.c lstring.c lstrlib.c
  ltable.c ltablib.c ltm.c lundump.c lvm.c lzio.c)
list(TRANSFORM ARTEMIS_LUA_SOURCES PREPEND "${ARTEMIS_DEPS_LUA_DIR}/src/")
add_library(artemis_lua STATIC ${ARTEMIS_LUA_SOURCES})
target_include_directories(artemis_lua PUBLIC "${ARTEMIS_DEPS_LUA_DIR}/src")
add_library(artemis::lua ALIAS artemis_lua)

# ---------------------------------------------------------------------------
# zlib 1.3.1 (zlib license). Static library including gz* wrappers.
# Emscripten provides <unistd.h>; Z_HAVE_UNISTD_H also selects z_off_t=off_t,
# so it is PUBLIC to keep gzseek/gztell prototypes ABI-consistent for callers.
# ---------------------------------------------------------------------------
set(ARTEMIS_ZLIB_SOURCES
  adler32.c compress.c crc32.c deflate.c gzclose.c gzlib.c gzread.c gzwrite.c
  infback.c inffast.c inflate.c inftrees.c trees.c uncompr.c zutil.c)
list(TRANSFORM ARTEMIS_ZLIB_SOURCES PREPEND "${ARTEMIS_DEPS_ZLIB_DIR}/")
add_library(artemis_zlib STATIC ${ARTEMIS_ZLIB_SOURCES})
target_include_directories(artemis_zlib PUBLIC "${ARTEMIS_DEPS_ZLIB_DIR}")
target_compile_definitions(artemis_zlib PUBLIC Z_HAVE_UNISTD_H=1)
add_library(artemis::zlib ALIAS artemis_zlib)

# ---------------------------------------------------------------------------
# libogg 1.3.5 (BSD-3-Clause). Static library.
# ---------------------------------------------------------------------------
add_library(artemis_ogg STATIC
  "${ARTEMIS_DEPS_OGG_DIR}/src/bitwise.c"
  "${ARTEMIS_DEPS_OGG_DIR}/src/framing.c")
target_include_directories(artemis_ogg PUBLIC
  "${ARTEMIS_DEPS_GENERATED_INCLUDE}"
  "${ARTEMIS_DEPS_OGG_DIR}/include")
add_library(artemis::ogg ALIAS artemis_ogg)

# ---------------------------------------------------------------------------
# libtheora 1.1.1 (BSD-3-Clause + On2 patent statement).
# Decoder-only, portable pure C sources (no x86 asm, no encoder, no Cairo).
# HAVE_CONFIG_H / HAVE_CAIRO are intentionally not defined.
# ---------------------------------------------------------------------------
set(ARTEMIS_THEORA_SOURCES
  apiwrapper.c
  bitpack.c
  decapiwrapper.c
  decinfo.c
  decode.c
  dequant.c
  fragment.c
  huffdec.c
  idct.c
  info.c
  internal.c
  quant.c
  state.c)
list(TRANSFORM ARTEMIS_THEORA_SOURCES PREPEND "${ARTEMIS_DEPS_THEORA_DIR}/lib/")
add_library(artemis_theora STATIC ${ARTEMIS_THEORA_SOURCES})
target_include_directories(artemis_theora PUBLIC "${ARTEMIS_DEPS_THEORA_DIR}/include")
target_link_libraries(artemis_theora PUBLIC artemis_ogg)
add_library(artemis::theora ALIAS artemis_theora)

# ---------------------------------------------------------------------------
# Use the upstream module list (including CFF, PS hinter and TrueType).
# Never discover optional system libraries on the build host.
function(add_font_engine)
  # Emscripten sets UNIX, but the original loader has no mmap/munmap
  # imports. Select FreeType's portable memory backend, not POSIX ftsystem.
  set(UNIX FALSE)
  set(SKIP_INSTALL_ALL ON)
  set(BUILD_SHARED_LIBS OFF)
  foreach(lib ZLIB BZIP2 PNG HARFBUZZ BROTLI)
    set(FT_DISABLE_${lib} ON CACHE BOOL "Disable external FreeType dependencies" FORCE)
  endforeach()
  # Keep FT_OPEN_STREAM: FreeType reopens an extracted sfnt/POST resource
  # through an owned memory stream even when the outer face is memory-only.
  add_subdirectory("${ARTEMIS_DEPS}/freetype-VER-2-14-3" freetype-build EXCLUDE_FROM_ALL)
  include("${CMAKE_CURRENT_LIST_DIR}/FontRaster.cmake")
  configure_font_raster("${ARTEMIS_DEPS}/freetype-VER-2-14-3/src/smooth")
endfunction()
add_font_engine()

# IJG memory codecs (no command line tools or backing store).
set(jpeg_root "${ARTEMIS_DEPS}/jpeg-9f")
set(jpeg_config "${CMAKE_CURRENT_BINARY_DIR}/generated/jpeg")
configure_file("${jpeg_root}/jconfig.txt" "${jpeg_config}/jconfig.h" COPYONLY)
set(jpeg_units
  jaricom.c jcomapi.c jcapimin.c jcapistd.c jcarith.c jccoefct.c jccolor.c
  jcdctmgr.c jchuff.c jcinit.c jcmainct.c jcmarker.c jcmaster.c jcparam.c
  jcprepct.c jcsample.c jfdctflt.c jfdctfst.c jfdctint.c
  jdapimin.c jdapistd.c jdarith.c jdatasrc.c
  jdcoefct.c jdcolor.c jddctmgr.c jdhuff.c jdinput.c jdmainct.c
  jdmarker.c jdmaster.c jdmerge.c jdpostct.c jdsample.c jdtrans.c
  jerror.c jidctflt.c jidctfst.c jidctint.c jquant1.c jquant2.c
  jutils.c jmemmgr.c jmemnobs.c)
list(TRANSFORM jpeg_units PREPEND "${jpeg_root}/")
add_library(artemis_jpeg STATIC ${jpeg_units})
target_include_directories(artemis_jpeg PUBLIC "${jpeg_config}" "${jpeg_root}")

# stb (MIT / public domain dual). Header-only include directory.
# Implementations live in Artemis translation units:
#   src/host/image.cpp : stb_image.h IMPLEMENTATION
#   media C++ source   : #include "stb_vorbis.c" exactly once
# Do not add a stb_vorbis.c compilation unit here.
# ---------------------------------------------------------------------------
add_library(engine_deps INTERFACE)
target_include_directories(engine_deps INTERFACE "${ARTEMIS_DEPS_STB_DIR}")
target_link_libraries(engine_deps INTERFACE
  artemis_jpeg
  freetype
  artemis_lua
  artemis_zlib
  artemis_ogg
  artemis_theora)
add_library(artemis::deps ALIAS engine_deps)

# ---------------------------------------------------------------------------
# License and notice copies in the build tree.
# ---------------------------------------------------------------------------
set(ARTEMIS_THIRD_PARTY_LICENSE_DIR "${CMAKE_BINARY_DIR}/licenses")
set(ARTEMIS_THIRD_PARTY_NOTICE "${CMAKE_CURRENT_LIST_DIR}/../THIRD_PARTY.md")
if(NOT EXISTS "${ARTEMIS_THIRD_PARTY_NOTICE}")
  message(FATAL_ERROR "Missing third-party notice: ${ARTEMIS_THIRD_PARTY_NOTICE}")
endif()

file(MAKE_DIRECTORY "${ARTEMIS_THIRD_PARTY_LICENSE_DIR}")
set(ARTEMIS_LICENSE_MAP
  "jpeg-9f/README|IJG-README.txt"
  "freetype-VER-2-14-3/docs/FTL.TXT|FreeType-FTL.txt"
  "lua-5.1.5/COPYRIGHT|lua-5.1.5-COPYRIGHT.txt"
  "zlib-1.3.1/LICENSE|zlib-1.3.1-LICENSE.txt"
  "libogg-1.3.5/COPYING|libogg-1.3.5-COPYING.txt"
  "libtheora-1.1.1/COPYING|libtheora-1.1.1-COPYING.txt"
  "libtheora-1.1.1/LICENSE|libtheora-1.1.1-LICENSE.txt"
  "stb/LICENSE|stb-LICENSE.txt")

set(ARTEMIS_LICENSE_COPY_COMMANDS)
foreach(entry IN LISTS ARTEMIS_LICENSE_MAP)
  string(REPLACE "|" ";" parts "${entry}")
  list(GET parts 0 ARTEMIS_LICENSE_SRC_REL)
  list(GET parts 1 ARTEMIS_LICENSE_DST_NAME)
  set(ARTEMIS_LICENSE_SRC "${ARTEMIS_DEPS}/${ARTEMIS_LICENSE_SRC_REL}")
  set(ARTEMIS_LICENSE_DST "${ARTEMIS_THIRD_PARTY_LICENSE_DIR}/${ARTEMIS_LICENSE_DST_NAME}")
  configure_file("${ARTEMIS_LICENSE_SRC}" "${ARTEMIS_LICENSE_DST}" COPYONLY)
  list(APPEND ARTEMIS_LICENSE_COPY_COMMANDS
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ARTEMIS_LICENSE_SRC}" "${ARTEMIS_LICENSE_DST}")
endforeach()

configure_file("${ARTEMIS_THIRD_PARTY_NOTICE}"
  "${ARTEMIS_THIRD_PARTY_LICENSE_DIR}/THIRD_PARTY.md" COPYONLY)
list(APPEND ARTEMIS_LICENSE_COPY_COMMANDS
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${ARTEMIS_THIRD_PARTY_NOTICE}" "${ARTEMIS_THIRD_PARTY_LICENSE_DIR}/THIRD_PARTY.md")

add_custom_target(artemis_third_party_licenses ALL
  ${ARTEMIS_LICENSE_COPY_COMMANDS}
  VERBATIM)
