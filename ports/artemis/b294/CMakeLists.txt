cmake_minimum_required(VERSION 3.22)
project(artemis LANGUAGES C CXX)
if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "Use emcmake cmake; the player requires the WebGL, OpenAL and Asyncify host.")
endif()
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "Use an out-of-tree build directory.")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(ARTEMIS_DIAGNOSTICS "Record real calls in the bounded diagnostic sink" OFF)


# Lua's protected calls and the loader's invoke_* imports share the JS longjmp ABI.
add_compile_options(-sSUPPORT_LONGJMP=emscripten)
include(cmake/Dependencies.cmake)
set(sdk "${EMSCRIPTEN_ROOT_PATH}")
include(cmake/Allocator.cmake)
add_engine_allocator("${sdk}")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/player-config.txt" CONTENT
"emcc=${EMSCRIPTEN_VERSION}
cmake=${CMAKE_VERSION}
compiler=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}
generator=${CMAKE_GENERATOR}
configuration=$<CONFIG>
cxx=${CMAKE_CXX_STANDARD} ${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}
diagnostics=${ARTEMIS_DIAGNOSTICS}
standalone=$<JOIN:$<TARGET_PROPERTY:artemis,LINK_OPTIONS>, >
")
configure_file("${sdk}/LICENSE" licenses/emscripten.txt COPYONLY)
configure_file("${sdk}/system/lib/libc/musl/COPYRIGHT" licenses/musl.txt COPYONLY)
foreach(lib IN ITEMS libcxx libcxxabi compiler-rt)
  configure_file("${sdk}/system/lib/${lib}/LICENSE.TXT" "licenses/${lib}.txt" COPYONLY)
endforeach()

set(engine_sources)
foreach(module IN ITEMS host resources script scene media emote)
  file(GLOB units CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${module}/*.cpp")
  if(NOT units)
    message(FATAL_ERROR "Missing engine implementation: ${module}")
  endif()
  list(APPEND engine_sources ${units})
endforeach()
set(web "${CMAKE_CURRENT_SOURCE_DIR}/web")
foreach(asset IN ITEMS index.html host.js files.js)
  configure_file("${web}/${asset}" "${asset}" COPYONLY)
endforeach()

# Both loaders may suspend on these calls. The callback-based wget2 and
# idb_async_* APIs return immediately and are deliberately absent here.
set(blocking_imports emscripten_wget_data emscripten_idb_exists emscripten_idb_load
                     emscripten_idb_store emscripten_idb_delete)
set(unwind_bytes 262144)
function(player target)
  set(suspend ${blocking_imports})
  if(target STREQUAL "artemis")
    list(APPEND suspend __asyncjs__mappedRead)
  endif()
  list(JOIN suspend "," async_imports)
  add_executable(${target} ${engine_sources})
  target_compile_definitions(${target} PRIVATE ARTEMIS_UNWIND_BYTES=${unwind_bytes})
  target_include_directories(${target} PRIVATE include src/host)
  target_link_libraries(${target} PRIVATE engine_deps engine_allocator -lopenal)
  target_link_options(${target} PRIVATE "SHELL:--js-library \"${web}/http.js\"")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${web}/http.js")
  target_compile_options(${target} PRIVATE -fexceptions -Wall -Wextra)
  set_target_properties(${target} PROPERTIES SUFFIX .js)
  target_link_options(${target} PRIVATE
    -O1 -g2 -fexceptions -sSUPPORT_LONGJMP=emscripten -sWASM_BIGINT=0
    -sENVIRONMENT=web -sUSE_GLFW=3 -sALLOW_MEMORY_GROWTH=1
    -sINITIAL_MEMORY=16777216 -sMAXIMUM_MEMORY=4294967296 -sSTACK_SIZE=2097152
    -sASYNCIFY=1 -sASYNCIFY_STACK_SIZE=${unwind_bytes} "-sASYNCIFY_IMPORTS=${async_imports}"
    -sFORCE_FILESYSTEM=1
    -sDECLARE_ASM_MODULE_EXPORTS=1 -sEXIT_RUNTIME=0)
  if(ARTEMIS_DIAGNOSTICS)
    target_compile_definitions(${target} PRIVATE ARTEMIS_DIAGNOSTICS=1)
  endif()
endfunction()

# B294 standalone is the only runtime built by online_gal.
player(artemis)
target_link_options(artemis PRIVATE -sEXPORTED_RUNTIME_METHODS=FS,addRunDependency,removeRunDependency)
if(ARTEMIS_DIAGNOSTICS)
  target_link_options(artemis PRIVATE "SHELL:--pre-js \"${web}/diagnostics.js\"")
  set_property(TARGET artemis APPEND PROPERTY LINK_DEPENDS "${web}/diagnostics.js")
endif()

