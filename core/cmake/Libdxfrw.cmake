# SPDX-License-Identifier: GPL-3.0-or-later
# libdxfrw (LibreCAD's in-tree copy, GPL-2.0-or-later; ADR-016), fetched by tools/fetch_libdxfrw.sh
# and built here as a static library with the core's flags. Defines target aiocad_dxfrw.
set(AIOCAD_LIBDXFRW_DIR "${AIOCAD_DEPS_DIR}/libdxfrw" CACHE PATH "libdxfrw sources (tools/fetch_libdxfrw.sh)")
set(_stamp "${AIOCAD_LIBDXFRW_DIR}/.aiocad-version")
if(NOT EXISTS "${_stamp}")
  message(FATAL_ERROR "libdxfrw not found in ${AIOCAD_LIBDXFRW_DIR}. Run tools/fetch_libdxfrw.sh.")
endif()
file(READ "${_stamp}" _have)
string(STRIP "${_have}" _have)
if(NOT _have STREQUAL LIBDXFRW_LIBRECAD_COMMIT)
  message(FATAL_ERROR "libdxfrw in ${AIOCAD_LIBDXFRW_DIR} is LibreCAD ${_have}, but third_party/versions.env "
                      "pins ${LIBDXFRW_LIBRECAD_COMMIT}. Run tools/fetch_libdxfrw.sh.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_stamp}")

include("${AIOCAD_LIBDXFRW_DIR}/libdxfrw_sources.cmake")
add_library(aiocad_dxfrw STATIC ${LIBDXFRW_SOURCES})
target_include_directories(aiocad_dxfrw SYSTEM PUBLIC "${AIOCAD_LIBDXFRW_DIR}/src")
set_target_properties(aiocad_dxfrw PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(MSVC)
  target_compile_options(aiocad_dxfrw PRIVATE /W0 /bigobj)
  target_compile_definitions(aiocad_dxfrw PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  target_compile_options(aiocad_dxfrw PRIVATE -w)
endif()
