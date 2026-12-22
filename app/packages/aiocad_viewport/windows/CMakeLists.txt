# SPDX-License-Identifier: GPL-3.0-or-later
# Windows build of the viewport plugin: builds the AIO-CAD core from this repository and bundles
# it with its OCCT DLLs next to the app (Flutter copies `*_bundled_libraries`).
# Prerequisites: tools/build_occt.sh --target windows, tools/fetch_filament.sh --target windows,
# tools/build_materials.sh (see CLAUDE.md).
cmake_minimum_required(VERSION 3.14)

set(PROJECT_NAME "aiocad_viewport")
project(${PROJECT_NAME} LANGUAGES C CXX)
cmake_policy(VERSION 3.14...3.25)

# This value is used when generating builds using this plugin, so it must not be changed.
set(PLUGIN_NAME "aiocad_viewport_plugin")

# The core. Flutter reaches this file through a symlink, so resolve it to find the repository.
set(AIOCAD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
get_filename_component(_here "${CMAKE_CURRENT_SOURCE_DIR}" REALPATH)
get_filename_component(_core_dir "${_here}/../../../../core" ABSOLUTE)
add_subdirectory("${_core_dir}" "${CMAKE_CURRENT_BINARY_DIR}/aiocad_core")

add_library(${PLUGIN_NAME} SHARED
  "include/aiocad_viewport/aiocad_viewport_plugin_c_api.h"
  "aiocad_viewport_plugin_c_api.cpp"
  "aiocad_viewport_plugin.cpp"
  "aiocad_viewport_plugin.h"
)
apply_standard_settings(${PLUGIN_NAME})
set_target_properties(${PLUGIN_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_compile_definitions(${PLUGIN_NAME} PRIVATE FLUTTER_PLUGIN_IMPL)
target_include_directories(${PLUGIN_NAME} INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(${PLUGIN_NAME} PRIVATE flutter flutter_wrapper_plugin aiocad_core)

# The core DLL and the OCCT DLLs it needs ship next to the app executable.
file(GLOB _occt_dlls "${AIOCAD_OCCT_BIN_DIR}/*.dll")
if(NOT _occt_dlls)
  message(FATAL_ERROR "No OCCT DLLs in ${AIOCAD_OCCT_BIN_DIR}. Run: tools/build_occt.sh --target windows")
endif()
set(aiocad_viewport_bundled_libraries
  $<TARGET_FILE:aiocad_core>
  ${_occt_dlls}
  PARENT_SCOPE
)
