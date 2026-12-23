# SPDX-License-Identifier: GPL-3.0-or-later
# Linux build of the aiocad_viewport plugin. Builds the C++ core (../../../../core) as part of the
# Flutter build and bundles it with OCCT and libc++ (ADR-003, ADR-006).
cmake_minimum_required(VERSION 3.22)
set(PROJECT_NAME "aiocad_viewport")
project(${PROJECT_NAME} LANGUAGES C CXX)
set(PLUGIN_NAME "aiocad_viewport_plugin")

# The engine.
set(AIOCAD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# Flutter reaches this file through a symlink (.plugin_symlinks); resolve it first.
get_filename_component(_here "${CMAKE_CURRENT_SOURCE_DIR}" REALPATH)
get_filename_component(_core_dir "${_here}/../../../../core" ABSOLUTE)
add_subdirectory("${_core_dir}" "${CMAKE_CURRENT_BINARY_DIR}/aiocad_core")

add_library(${PLUGIN_NAME} SHARED "aiocad_viewport_plugin.cc")
apply_standard_settings(${PLUGIN_NAME})
set_target_properties(${PLUGIN_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_compile_definitions(${PLUGIN_NAME} PRIVATE FLUTTER_PLUGIN_IMPL)
target_include_directories(${PLUGIN_NAME} INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(${PLUGIN_NAME} PRIVATE flutter PkgConfig::GTK)
# PUBLIC so the runner gets the core's -rpath-link to OCCT.
target_link_libraries(${PLUGIN_NAME} PUBLIC aiocad_core)

# Everything the bundle's lib/ directory needs at runtime.
file(GLOB _occt_libs "${AIOCAD_OCCT_LIB_DIR}/libTK*.so*")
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

# One C++ runtime for every throw and catch in the engine. The engine and OCCT use LLVM's
# (libc++, libc++abi); the runner uses libstdc++, which comes first in the process's global symbol
# scope, and Flutter's GTK embedder exports an LLVM unwinder of its own (_Unwind_RaiseException
# and friends). Both runtimes define the Itanium C++ ABI entry points (__cxa_*, the personality
# routine) and std::exception_ptr's functions under the same names, so the engine got libstdc++'s:
#  - a C++ exception ran libstdc++'s __cxa_throw with the embedder's unwinder and libgcc's rethrow,
#    and aborted the app ("terminate called recursively"): every error the C ABI should have
#    returned, such as a malformed DXF, killed the app;
#  - std::current_exception() read libstdc++'s exception state and returned null, so a viewport
#    whose render thread failed to start (no Vulkan driver) looked created, and the next call
#    waited for that thread forever.
# Making libc++abi and libc++ the runner's first dependencies puts them first in that scope. They
# implement the same ABI, so the runner's own libstdc++ code works with them too. libunwind isn't
# moved forward: it would also take over __register_frame, whose libgcc semantics Mesa's llvmpipe
# JIT relies on; libc++abi works with either unwinder.
set(_first_runtime "")
foreach(_name libc++abi.so.1 libc++.so.1)
  if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/cxx_runtime/${_name}")
    list(APPEND _first_runtime "${CMAKE_CURRENT_BINARY_DIR}/cxx_runtime/${_name}")
  endif()
endforeach()
if(_first_runtime)
  # Link options come before the objects and libraries on the link line: these become the
  # executable's first DT_NEEDED entries (checked by tools/ci/linux_runtime_check.sh).
  target_link_options(${PLUGIN_NAME} INTERFACE "LINKER:--push-state,--no-as-needed" ${_first_runtime}
                      "LINKER:--pop-state")
endif()

set(aiocad_viewport_bundled_libraries
  $<TARGET_FILE:aiocad_core>
  ${_occt_libs}
  ${_cxx_runtime}
  PARENT_SCOPE
)
