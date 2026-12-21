# Linux build of the omnicad_viewport plugin. Builds the C++ core (../../../../core) as part of the
# Flutter build and bundles it with OCCT and libc++ (ADR-003, ADR-006).
cmake_minimum_required(VERSION 3.22)
set(PROJECT_NAME "omnicad_viewport")
project(${PROJECT_NAME} LANGUAGES C CXX)
set(PLUGIN_NAME "omnicad_viewport_plugin")

# The engine.
set(OMNICAD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# Flutter reaches this file through a symlink (.plugin_symlinks); resolve it first.
get_filename_component(_here "${CMAKE_CURRENT_SOURCE_DIR}" REALPATH)
get_filename_component(_core_dir "${_here}/../../../../core" ABSOLUTE)
add_subdirectory("${_core_dir}" "${CMAKE_CURRENT_BINARY_DIR}/omnicad_core")

add_library(${PLUGIN_NAME} SHARED "omnicad_viewport_plugin.cc")
apply_standard_settings(${PLUGIN_NAME})
set_target_properties(${PLUGIN_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_compile_definitions(${PLUGIN_NAME} PRIVATE FLUTTER_PLUGIN_IMPL)
target_include_directories(${PLUGIN_NAME} INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(${PLUGIN_NAME} PRIVATE flutter PkgConfig::GTK)
# PUBLIC so the runner gets the core's -rpath-link to OCCT.
target_link_libraries(${PLUGIN_NAME} PUBLIC omnicad_core)

# Everything the bundle's lib/ directory needs at runtime.
file(GLOB _occt_libs "${OMNICAD_OCCT_LIB_DIR}/libTK*.so*")
set(_cxx_runtime "")
foreach(_name libc++.so.1 libc++abi.so.1 libunwind.so.1)
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=${_name}
                  OUTPUT_VARIABLE _path OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(EXISTS "${_path}" AND NOT _path STREQUAL _name)
    get_filename_component(_real "${_path}" REALPATH)
    # Copy under the soname so the dynamic loader finds it in the bundle.
    set(_staged "${CMAKE_CURRENT_BINARY_DIR}/cxx_runtime/${_name}")
    configure_file("${_real}" "${_staged}" COPYONLY)
    list(APPEND _cxx_runtime "${_staged}")
  endif()
endforeach()

set(omnicad_viewport_bundled_libraries
  $<TARGET_FILE:omnicad_core>
  ${_occt_libs}
  ${_cxx_runtime}
  PARENT_SCOPE
)
