# Build a private smooth module; keep the verified archive and other renderers intact.
function(configure_font_raster upstream)
  set(source "${upstream}/ftgrays.c")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
  file(READ "${source}" gray)
  string(SHA256 hash "${gray}")
  if(NOT hash STREQUAL "232214dee3690bffe6eeb514f16b7f9a7ad5f9747a7a0213fdd752ed25e17649")
    message(FATAL_ERROR "Review the gray raster before changing FreeType 2.14.3")
  endif()

  # Use the scanline integrator even when the compiler offers 64-bit arithmetic.
  string(REPLACE "#ifndef FT_INT64" "#if 1 /* Artemis: integrate per scanline */" gray "${gray}")
  string(FIND "${gray}" "  /* Scale area and apply fill rule" fill)
  string(FIND "${gray}" "  /* It is faster to write small spans" spans)
  string(FIND "${gray}" "  /*\n   * For cubic" cubic)
  string(FIND "${gray}" "  static void\n  gray_render_cubic" render)
  string(FIND "${gray}" "      /* with each split, control points" flatness)
  string(FIND "${gray}" "      gray_render_line( RAS_VAR_ arc[0].x, arc[0].y );" draw REVERSE)
  math(EXPR span_size "${cubic} - ${spans}")
  math(EXPR render_size "${flatness} - ${render}")
  string(SUBSTRING "${gray}" 0 ${fill} prefix)
  string(SUBSTRING "${gray}" ${spans} ${span_size} body)
  string(SUBSTRING "${gray}" ${render} ${render_size} curve)
  string(SUBSTRING "${gray}" ${draw} -1 suffix)
  set(dir "${CMAKE_CURRENT_BINARY_DIR}/generated/smooth")
  configure_file("${upstream}/smooth.c" "${dir}/smooth.c" COPYONLY)
  configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/scene/font_raster.h" "${dir}/font_raster.h" COPYONLY)
  file(CONFIGURE OUTPUT "${dir}/ftgrays.c" CONTENT [=[
@prefix@#include "font_raster.h"
@body@@curve@      if ( gray_needs_split( arc ) )
      {
        if ( arc == bez_stack + sizeof( bez_stack ) / sizeof( *arc ) - 4 )
        {
          ras.error = FT_THROW( Invalid_Outline );
          return;
        }
        goto Split;
      }
@suffix@]=] @ONLY NEWLINE_STYLE UNIX)

  set_source_files_properties("${upstream}/smooth.c" TARGET_DIRECTORY freetype PROPERTIES HEADER_FILE_ONLY ON)
  target_sources(freetype PRIVATE "${dir}/smooth.c")
  target_include_directories(freetype PRIVATE "${upstream}")
endfunction()
