# The legacy allocator bounds each MORECORE increment, not the whole heap.
# Emscripten sets UNSIGNED_MORECORE unconditionally, so a -D cannot select
# dlmalloc's original checks. Configure a private copy, never the SDK cache.
function(add_engine_allocator sdk)
  set(allocator "${sdk}/system/lib/dlmalloc.c")
  set(morecore "${sdk}/system/lib/libc/sbrk.c")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${allocator}" "${morecore}")
  file(READ "${allocator}" source)
  file(READ "${morecore}" morecore_source)
  string(SHA256 allocator_hash "${source}")
  string(SHA256 morecore_hash "${morecore_source}")
  if(NOT allocator_hash STREQUAL "175ef7cab6d59b858471ad8ba16ee8a2f0536ddf666742b5e044b187171695d6" OR
     NOT morecore_hash STREQUAL "c5240534df9773b524c3385452e9ec7d45eb1d6c7c37c441cfbea156f0f7fa0e")
    message(FATAL_ERROR "Unreviewed dlmalloc/sbrk sources. Use Emscripten 6.0.9 or review the MORECORE contract before updating the pins.")
  endif()
  string(REPLACE "#define UNSIGNED_MORECORE 1" "#define UNSIGNED_MORECORE 0" configured "${source}")
  set(output "${CMAKE_CURRENT_BINARY_DIR}/dlmalloc.c")
  file(CONFIGURE OUTPUT "${output}" CONTENT "@configured@" @ONLY NEWLINE_STYLE UNIX)

  # Supply both objects normally provided by libmalloc, including the SDK's
  # builtin aliases. Do not link a second allocator with independent state.
  add_library(engine_allocator OBJECT "${output}" "${morecore}")
  target_compile_options(engine_allocator PRIVATE -fno-builtin -fno-lto)
  target_compile_definitions(engine_allocator PRIVATE NDEBUG)
  target_link_options(engine_allocator INTERFACE -sMALLOC=none)
endfunction()
