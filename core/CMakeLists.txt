cmake_minimum_required(VERSION 3.22)
project(omnicad_core VERSION 0.0.1 LANGUAGES C CXX)

# ---------------------------------------------------------------- options
get_directory_property(_has_parent PARENT_DIRECTORY)
if(_has_parent)
  set(_top OFF)
else()
  set(_top ON)
endif()
option(OMNICAD_BUILD_TESTS "Build GoogleTest suite" ${_top})
option(OMNICAD_WITH_RENDER "Build the Filament viewport" ON)
set(OMNICAD_DEPS_DIR "${CMAKE_CURRENT_LIST_DIR}/../.deps" CACHE PATH "Prebuilt dependencies (tools/*.sh output)")
get_filename_component(OMNICAD_DEPS_DIR "${OMNICAD_DEPS_DIR}" ABSOLUTE)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")
include(Versions)
include(Platform)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Cross-platform floating point consistency (ADR-003).
if(MSVC)
  add_compile_options(/fp:precise /permissive- /utf-8)
else()
  add_compile_options(-ffp-contract=off)
endif()

# Linux: clang + libc++ to match Filament's prebuilt libraries (ADR-006).
if(OMNICAD_TARGET_ID STREQUAL "linux")
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "Linux builds require clang (Filament prebuilts use libc++). Set CXX=clang++.")
  endif()
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>)
  add_link_options(-stdlib=libc++)
endif()

# ---------------------------------------------------------------- OCCT
set(OCCT_PREFIX "${OMNICAD_DEPS_DIR}/occt/${OMNICAD_TARGET_ID}/install")
if(NOT EXISTS "${OCCT_PREFIX}/lib/cmake/opencascade/OpenCASCADEConfig.cmake")
  message(FATAL_ERROR "OCCT not found at ${OCCT_PREFIX}. Run: tools/build_occt.sh --target ${OMNICAD_TARGET_ID}")
endif()
set(OpenCASCADE_DIR "${OCCT_PREFIX}/lib/cmake/opencascade")
find_package(OpenCASCADE CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${OpenCASCADE_DIR}" NO_CMAKE_FIND_ROOT_PATH)
set(OMNICAD_OCCT_LIBS TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKPrim TKBO TKMesh
                      TKShHealing TKXSBase TKDE TKDESTEP)
set(OMNICAD_OCCT_LIB_DIR "${OCCT_PREFIX}/lib" CACHE INTERNAL "")

# ---------------------------------------------------------------- geometry (static, unit-tested directly)
add_library(omnicad_geom STATIC
  src/geom/mesh.cpp
  src/geom/step_io.cpp
)
target_include_directories(omnicad_geom PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
target_include_directories(omnicad_geom SYSTEM PUBLIC "${OpenCASCADE_INCLUDE_DIR}")
target_link_libraries(omnicad_geom PUBLIC ${OMNICAD_OCCT_LIBS})
set_target_properties(omnicad_geom PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# ---------------------------------------------------------------- core library (the C ABI)
add_library(omnicad_core SHARED
  src/capi/omnicad_capi.cpp
)
target_include_directories(omnicad_core
  PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../bindings"
  PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")
target_link_libraries(omnicad_core PRIVATE omnicad_geom)
target_compile_definitions(omnicad_core PRIVATE OMNICAD_CORE_BUILD OMNICAD_VERSION="${PROJECT_VERSION}")
set_target_properties(omnicad_core PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
  INSTALL_RPATH "\$ORIGIN")
# Standalone builds (tests) find OCCT in .deps; app builds bundle everything next to the core,
# so only $ORIGIN is embedded (no build-machine paths in shipped binaries).
if(APPLE)
  set_target_properties(omnicad_core PROPERTIES INSTALL_RPATH "@loader_path")
endif()
if(_top)
  # CMake adds the OCCT library dir to the build RPATH by itself.
  if(APPLE)
    set_target_properties(omnicad_core PROPERTIES BUILD_RPATH "@loader_path")
  else()
    set_target_properties(omnicad_core PROPERTIES BUILD_RPATH "\$ORIGIN")
  endif()
else()
  # Use only the install RPATH, even in the build tree: CMake would otherwise add the
  # directories of every linked shared library.
  set_target_properties(omnicad_core PROPERTIES BUILD_WITH_INSTALL_RPATH ON)
  if(NOT APPLE AND NOT WIN32)
    # Executables linking the core still need to resolve its OCCT dependencies at link time.
    target_link_options(omnicad_core INTERFACE "-Wl,-rpath-link,${OCCT_PREFIX}/lib")
  endif()
endif()
if(OMNICAD_TARGET_ID STREQUAL "linux" OR ANDROID)
  target_link_options(omnicad_core PRIVATE -Wl,--no-undefined)
endif()

if(OMNICAD_WITH_RENDER)
  include(Filament)
  set(OMNICAD_MATERIALS_DIR "${OMNICAD_DEPS_DIR}/materials/${FILAMENT_VERSION}" CACHE PATH "Compiled .filamat")
  set(_mats "${OMNICAD_MATERIALS_DIR}/cad_lit.filamat;${OMNICAD_MATERIALS_DIR}/cad_edge.filamat")
  foreach(_m IN LISTS _mats)
    if(NOT EXISTS "${_m}")
      message(FATAL_ERROR "Material ${_m} missing. Run: tools/build_materials.sh")
    endif()
  endforeach()
  set(_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
  add_custom_command(
    OUTPUT "${_gen}/omnicad_materials.c" "${_gen}/omnicad_materials.h"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_gen}"
    COMMAND ${CMAKE_COMMAND} "-DINPUTS=${_mats}" "-DNAMES=OMNICAD_MAT_CAD_LIT;OMNICAD_MAT_CAD_EDGE"
            "-DOUT_C=${_gen}/omnicad_materials.c" "-DOUT_H=${_gen}/omnicad_materials.h"
            "-DEXTRA_H=#define OMNICAD_FILAMENT_VERSION \"${FILAMENT_VERSION}\""
            -P "${CMAKE_CURRENT_LIST_DIR}/cmake/bin2c.cmake"
    DEPENDS ${_mats} "${CMAKE_CURRENT_LIST_DIR}/cmake/bin2c.cmake"
    COMMENT "Embedding Filament materials"
    VERBATIM)
  target_sources(omnicad_core PRIVATE src/render/viewport.cpp "${_gen}/omnicad_materials.c")
  if(ANDROID)
    target_sources(omnicad_core PRIVATE src/platform/android_jni.cpp)
  endif()
  target_include_directories(omnicad_core PRIVATE "${_gen}")
  target_link_libraries(omnicad_core PRIVATE omnicad::filament)
  target_compile_definitions(omnicad_core PRIVATE OMNICAD_WITH_RENDER=1)
else()
  target_compile_definitions(omnicad_core PRIVATE OMNICAD_WITH_RENDER=0)
endif()

# ---------------------------------------------------------------- tests
if(OMNICAD_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
