# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(aiocad_core VERSION 1.1.0 LANGUAGES C CXX)

# ---------------------------------------------------------------- options
get_directory_property(_has_parent PARENT_DIRECTORY)
if(_has_parent)
  set(_top OFF)
else()
  set(_top ON)
endif()
option(AIOCAD_BUILD_TESTS "Build GoogleTest suite" ${_top})
option(AIOCAD_WITH_RENDER "Build the Filament viewport" ON)
# Document model + file format only (no OCCT, no Filament): fast sanitizer and fuzzing builds.
option(AIOCAD_MODEL_ONLY "Build only the model libraries, their tests and fuzzers" OFF)
option(AIOCAD_FUZZ "Build libFuzzer targets (clang, implies sanitizers)" OFF)
set(AIOCAD_SANITIZE "" CACHE STRING "Sanitizers for every target, e.g. address,undefined or thread")
set(AIOCAD_DEPS_DIR "${CMAKE_CURRENT_LIST_DIR}/../.deps" CACHE PATH "Prebuilt dependencies (tools/*.sh output)")
get_filename_component(AIOCAD_DEPS_DIR "${AIOCAD_DEPS_DIR}" ABSOLUTE)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")
include(Versions)
include(Platform)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Windows app builds (the Flutter plugin) may be Debug, but Filament and OCCT are release builds
# with the release CRT (/MD). The core is a DLL with a C ABI, so it can always use /MD too.
# The Flutter runner's CMake predates policy CMP0091, so rewrite the flags of this directory.
if(MSVC AND NOT _top)
  set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
  foreach(_v CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS_DEBUG)
    string(REPLACE "/MDd" "/MD" ${_v} "${${_v}}")
    string(REPLACE "/RTC1" "" ${_v} "${${_v}}")
  endforeach()
endif()

# Cross-platform floating point consistency (ADR-003).
if(MSVC)
  add_compile_options(/fp:precise /permissive- /utf-8)
else()
  add_compile_options(-ffp-contract=off)
endif()

# Fuzz builds instrument every library for coverage, not only the fuzz targets: without it libFuzzer
# can't see which inputs reach new parser code.
if(AIOCAD_FUZZ)
  add_compile_options(-fsanitize=fuzzer-no-link)
  # Variables that are read before they are set hold a pattern, not by luck a harmless zero (a bool of 0xAA is an
  # error to UBSan). ASan does the same for the heap.
  add_compile_options(-ftrivial-auto-var-init=pattern)
endif()
if(AIOCAD_SANITIZE)
  add_compile_options(-fsanitize=${AIOCAD_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${AIOCAD_SANITIZE})
endif()

# Linux: clang + libc++ to match Filament's prebuilt libraries (ADR-006).
if(AIOCAD_TARGET_ID STREQUAL "linux" AND NOT AIOCAD_MODEL_ONLY)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "Linux builds require clang (Filament prebuilts use libc++). Set CXX=clang++.")
  endif()
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>)
  add_link_options(-stdlib=libc++)
endif()

# ---------------------------------------------------------------- model (no OCCT, no Filament)
add_library(aiocad_expr STATIC src/expr/expr.cpp)
target_include_directories(aiocad_expr PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")

add_library(aiocad_geom2d STATIC src/geom2d/geom2d.cpp src/geom2d/edit.cpp src/geom2d/region.cpp)
target_include_directories(aiocad_geom2d PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")

add_library(aiocad_document STATIC
  src/document/schema.cpp
  src/document/document.cpp
  src/document/geometry.cpp src/document/anchors.cpp src/document/edit.cpp
  src/document/measure.cpp src/document/constraints.cpp src/document/attachments.cpp
  src/document/rule_state.cpp src/document/suggest.cpp src/document/unused.cpp src/document/sketch_drawing.cpp src/document/shapes.cpp src/document/sheets.cpp src/document/building.cpp src/document/features.cpp src/document/floors.cpp src/document/steps.cpp src/document/box.cpp src/document/drag.cpp src/document/infer.cpp src/document/hatching.cpp
)
# Pictures (M6b) through stb_image: the only code that sees it.
add_library(aiocad_media STATIC src/media/picture.cpp)
target_include_directories(aiocad_media PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
target_include_directories(aiocad_media SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/stb")
target_link_libraries(aiocad_document PUBLIC aiocad_geom2d aiocad_expr aiocad_media PRIVATE aiocad_solver)
target_include_directories(aiocad_document PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
target_include_directories(aiocad_document SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json")

# Vendored: miniz (zip) and nlohmann/json, see third_party/VENDORED.md.
add_library(aiocad_miniz STATIC "${CMAKE_CURRENT_LIST_DIR}/../third_party/miniz/miniz.c")
target_include_directories(aiocad_miniz SYSTEM PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../third_party/miniz")
target_compile_definitions(aiocad_miniz PUBLIC MINIZ_NO_STDIO)
if(NOT MSVC)
  target_compile_options(aiocad_miniz PRIVATE -w)
endif()

add_library(aiocad_io STATIC
  src/io/atomic_file.cpp
  src/io/aiocad_file.cpp
  src/io/png.cpp src/io/thumbnail.cpp src/io/shaded_image.cpp)
target_include_directories(aiocad_io SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json")
target_link_libraries(aiocad_io PUBLIC aiocad_document PRIVATE aiocad_miniz aiocad_draw2d aiocad_plan)  # plan: thumbnails of plans
target_compile_definitions(aiocad_io PRIVATE AIOCAD_VERSION="${PROJECT_VERSION}")

# Stroke fonts for drawing text, embedded as byte arrays (third_party/fonts; ADR-007 amendment).
# Byte arrays, not string literals: MSVC limits a literal to 16 KB.
set(AIOCAD_FONT_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/fonts")
set(_fonts "standard;simplex")
set(_out "// Generated by core/CMakeLists.txt from third_party/fonts. Do not edit.\n#include <cstddef>\nnamespace aiocad::draw2d::embedded {\n")
foreach(_f IN LISTS _fonts)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AIOCAD_FONT_DIR}/${_f}.lff")
  file(READ "${AIOCAD_FONT_DIR}/${_f}.lff" _hex HEX)
  string(LENGTH "${_hex}" _n)
  math(EXPR _bytes "${_n} / 2")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _arr "${_hex}")
  string(APPEND _out "extern const unsigned char k_${_f}[] = {${_arr}};\nextern const std::size_t k_${_f}_size = ${_bytes};\n")
endforeach()
string(APPEND _out "}  // namespace aiocad::draw2d::embedded\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/aiocad_fonts.cpp.tmp" "${_out}")
configure_file("${CMAKE_CURRENT_BINARY_DIR}/generated/aiocad_fonts.cpp.tmp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/aiocad_fonts.cpp" COPYONLY)

include(TextLibs)
include(PlaneGCS)
# The constraint solver (ADR-008): the only code that sees PlaneGCS.
add_library(aiocad_solver STATIC src/solver/sketch.cpp src/solver/rules.cpp src/solver/mates.cpp)
target_link_libraries(aiocad_solver PUBLIC aiocad_geom2d PRIVATE aiocad_planegcs)
target_include_directories(aiocad_solver PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
if(MSVC)
  target_compile_options(aiocad_solver PRIVATE /bigobj)
endif()

# 2D drawing: entities as styled strokes and wide-line meshes (no Filament; render/ draws them).
add_library(aiocad_draw2d STATIC
  src/draw2d/annotate.cpp
  src/draw2d/font.cpp
  src/draw2d/text.cpp
  src/draw2d/linetypes.cpp
  src/draw2d/drawing.cpp
  src/draw2d/dimension.cpp
  src/draw2d/index.cpp
  src/draw2d/snap.cpp
  src/draw2d/fill.cpp
  src/draw2d/patterns.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/aiocad_fonts.cpp"
)
target_link_libraries(aiocad_draw2d PUBLIC aiocad_document PRIVATE aiocad_clipper2 aiocad_text_libs aiocad_noto)
target_include_directories(aiocad_draw2d SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/earcut/include")
target_include_directories(aiocad_draw2d PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")

# DXF import and export (ADR-016) through libdxfrw.
include(Libdxfrw)
add_library(aiocad_dxf STATIC src/io/dxf_import.cpp src/io/dxf_export.cpp src/io/dxf_tokens.cpp src/io/dxf_common.cpp
            src/io/dxf_aci.cpp src/io/dxf_report.cpp)
target_link_libraries(aiocad_dxf PUBLIC aiocad_document PRIVATE aiocad_io aiocad_draw2d aiocad_plan aiocad_sheet aiocad_dxfrw)
target_include_directories(aiocad_dxf SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json")

# Vendored: Clipper2 (polygon booleans, offsets, open-path clipping), see third_party/VENDORED.md.
set(_clipper "${CMAKE_CURRENT_LIST_DIR}/../third_party/clipper2")
add_library(aiocad_clipper2 STATIC "${_clipper}/src/clipper.engine.cpp" "${_clipper}/src/clipper.offset.cpp"
            "${_clipper}/src/clipper.rectclip.cpp")  # not its triangulator (beta): earcut triangulates
target_include_directories(aiocad_clipper2 SYSTEM PUBLIC "${_clipper}/include")
if(NOT MSVC)
  target_compile_options(aiocad_clipper2 PRIVATE -w)
endif()

# Plan mode geometry (ADR-019): walls, joins, openings, spaces. No OCCT or Filament.
add_library(aiocad_plan STATIC src/plan/plan.cpp src/plan/scene.cpp src/plan/drawing.cpp src/plan/dimensions.cpp src/plan/mesh.cpp src/plan/walk.cpp
            src/plan/to_drawing.cpp src/plan/outline.cpp src/plan/clipboard.cpp src/plan/link.cpp src/plan/stairs.cpp src/plan/roof.cpp src/plan/building.cpp src/plan/furniture.cpp)
target_include_directories(aiocad_plan SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/earcut/include")
target_link_libraries(aiocad_plan PUBLIC aiocad_document aiocad_geom2d aiocad_draw2d PRIVATE aiocad_clipper2)
target_include_directories(aiocad_plan PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")

# Drawing sheets (ADR-022): views, dimensions and tables in mm of paper. No OCCT or Filament.
add_library(aiocad_sheet STATIC src/sheet/attach.cpp src/sheet/auto_dims.cpp src/sheet/compose.cpp src/sheet/drawing.cpp
            src/sheet/to_drawing.cpp)
target_link_libraries(aiocad_sheet PUBLIC aiocad_document aiocad_geom2d aiocad_draw2d aiocad_plan PRIVATE aiocad_clipper2)
target_include_directories(aiocad_sheet PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")

# PDF export at scale (M3): our own small writer, through Plan to Draft for plans.
add_library(aiocad_pdf STATIC src/io/pdf.cpp)
target_link_libraries(aiocad_pdf PUBLIC aiocad_document aiocad_geom2d PRIVATE aiocad_io aiocad_plan aiocad_sheet aiocad_draw2d aiocad_miniz)
target_include_directories(aiocad_pdf SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json"
                           "${CMAKE_CURRENT_LIST_DIR}/../third_party/miniz")

# Other programs' 3D files, as far as they need no OCCT: meshes, and what STEP and IGES files may hold (M7).
add_library(aiocad_files STATIC src/geom/exchange_check.cpp src/geom/mesh_file.cpp src/geom/scene_file.cpp)
target_include_directories(aiocad_files PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
target_include_directories(aiocad_files SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/earcut/include"
                           "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json")

add_library(aiocad_jobs STATIC src/jobs/job.cpp)
target_include_directories(aiocad_jobs PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
find_package(Threads REQUIRED)
target_link_libraries(aiocad_jobs PUBLIC Threads::Threads)

set_target_properties(aiocad_expr aiocad_geom2d aiocad_media aiocad_document aiocad_draw2d aiocad_io aiocad_miniz aiocad_dxf aiocad_jobs
  aiocad_clipper2 aiocad_plan aiocad_sheet aiocad_pdf aiocad_files PROPERTIES
  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON C_VISIBILITY_PRESET hidden)

if(AIOCAD_MODEL_ONLY)
  if(AIOCAD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/model)
  endif()
  if(AIOCAD_FUZZ)
    add_subdirectory(fuzz)
  endif()
  return()
endif()

# ---------------------------------------------------------------- OCCT
set(OCCT_PREFIX "${AIOCAD_DEPS_DIR}/occt/${AIOCAD_TARGET_ID}/install")
if(NOT EXISTS "${OCCT_PREFIX}/lib/cmake/opencascade/OpenCASCADEConfig.cmake")
  message(FATAL_ERROR "OCCT not found at ${OCCT_PREFIX}. Run: tools/build_occt.sh --target ${AIOCAD_TARGET_ID}")
endif()
set(OpenCASCADE_DIR "${OCCT_PREFIX}/lib/cmake/opencascade")
find_package(OpenCASCADE CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${OpenCASCADE_DIR}" NO_CMAKE_FIND_ROOT_PATH)
set(AIOCAD_OCCT_LIBS TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKPrim TKBO TKMesh
                      TKShHealing TKXSBase TKDE TKDESTEP TKBool TKFillet TKOffset
                      TKXCAF TKLCAF TKCAF TKCDF TKDEIGES)  # STEP and IGES with names and colours
set(AIOCAD_OCCT_LIB_DIR "${OCCT_PREFIX}/lib" CACHE INTERNAL "")
set(AIOCAD_OCCT_BIN_DIR "${OCCT_PREFIX}/bin" CACHE INTERNAL "")  # Windows DLLs

# ---------------------------------------------------------------- geometry (static, unit-tested directly)
add_library(aiocad_geom STATIC
  src/geom/mesh.cpp
  src/geom/step_io.cpp
  src/geom/exchange.cpp
)
target_include_directories(aiocad_geom PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src")
target_include_directories(aiocad_geom SYSTEM PUBLIC "${OpenCASCADE_INCLUDE_DIR}")
target_link_libraries(aiocad_geom PUBLIC ${AIOCAD_OCCT_LIBS} aiocad_files aiocad_media)
set_target_properties(aiocad_geom PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# ---------------------------------------------------------------- parts: solids from sketches and features (ADR-021)
add_library(aiocad_part STATIC src/part/solid.cpp src/part/sketch.cpp src/part/operate.cpp src/part/features.cpp src/part/forms.cpp src/part/repeat.cpp src/part/build.cpp
  src/part/engine.cpp src/part/pick.cpp src/part/describe.cpp
  src/part/project.cpp src/part/export.cpp src/part/measure.cpp src/part/sample.cpp src/part/view.cpp src/part/import.cpp src/part/assembly.cpp src/part/insert.cpp)
target_include_directories(aiocad_part SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json")
target_link_libraries(aiocad_part PUBLIC aiocad_geom aiocad_document aiocad_solver Threads::Threads)
set_target_properties(aiocad_part PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# ---------------------------------------------------------------- core library (the C ABI)
add_library(aiocad_core SHARED
  src/capi/aiocad_capi.cpp
  src/capi/document_capi.cpp
  src/capi/drag_capi.cpp
  src/capi/edit_capi.cpp
  src/capi/plan_capi.cpp
  src/capi/part_capi.cpp
  src/capi/sheet_capi.cpp
  src/capi/job_capi.cpp
  src/platform/crash_log.cpp
)
target_include_directories(aiocad_core
  PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../bindings"
  PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")
target_link_libraries(aiocad_core PRIVATE aiocad_part aiocad_geom aiocad_io aiocad_draw2d aiocad_plan aiocad_sheet aiocad_dxf aiocad_pdf aiocad_jobs ${CMAKE_DL_LIBS})
target_include_directories(aiocad_core SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party/nlohmann_json")
target_compile_definitions(aiocad_core PRIVATE AIOCAD_CORE_BUILD AIOCAD_VERSION="${PROJECT_VERSION}")
set_target_properties(aiocad_core PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
  INSTALL_RPATH "\$ORIGIN")
# Standalone builds (tests) find OCCT in .deps; app builds bundle everything next to the core,
# so only $ORIGIN is embedded (no build-machine paths in shipped binaries).
if(APPLE)
  set_target_properties(aiocad_core PROPERTIES INSTALL_RPATH "@loader_path")
endif()
if(_top)
  # CMake adds the OCCT library dir to the build RPATH by itself.
  if(APPLE)
    set_target_properties(aiocad_core PROPERTIES BUILD_RPATH "@loader_path")
  else()
    set_target_properties(aiocad_core PROPERTIES BUILD_RPATH "\$ORIGIN")
  endif()
else()
  # Use only the install RPATH, even in the build tree: CMake would otherwise add the
  # directories of every linked shared library.
  set_target_properties(aiocad_core PROPERTIES BUILD_WITH_INSTALL_RPATH ON)
  if(NOT APPLE AND NOT WIN32)
    # Executables linking the core still need to resolve its OCCT dependencies at link time.
    target_link_options(aiocad_core INTERFACE "-Wl,-rpath-link,${OCCT_PREFIX}/lib")
  endif()
endif()
if(AIOCAD_TARGET_ID STREQUAL "linux" OR ANDROID)
  target_link_options(aiocad_core PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,libaiocad_text_libs.a)
endif()
if(APPLE)
  # OCCT is static on Apple (tools/build_occt.sh): export only the C ABI and drop unused code.
  # Header padding lets tools/build_apple_framework.sh rewrite the install name.
  set(_exports "${CMAKE_CURRENT_BINARY_DIR}/aiocad_core.exports")
  file(WRITE "${_exports}" "_ac_*\n")
  target_link_options(aiocad_core PRIVATE "LINKER:-exported_symbols_list,${_exports}" "LINKER:-dead_strip"
                      "LINKER:-headerpad_max_install_names")
  set_target_properties(aiocad_core PROPERTIES LINK_DEPENDS "${_exports}")
endif()

if(AIOCAD_WITH_RENDER)
  include(Filament)
  set(AIOCAD_MATERIALS_DIR "${AIOCAD_DEPS_DIR}/materials/${FILAMENT_VERSION}" CACHE PATH "Compiled .filamat")
  set(_mats "${AIOCAD_MATERIALS_DIR}/cad_lit.filamat;${AIOCAD_MATERIALS_DIR}/cad_edge.filamat;${AIOCAD_MATERIALS_DIR}/cad_line.filamat;${AIOCAD_MATERIALS_DIR}/cad_fill.filamat;${AIOCAD_MATERIALS_DIR}/cad_glass.filamat;${AIOCAD_MATERIALS_DIR}/cad_edge3.filamat;${AIOCAD_MATERIALS_DIR}/cad_tint.filamat;${AIOCAD_MATERIALS_DIR}/cad_image.filamat")
  foreach(_m IN LISTS _mats)
    if(NOT EXISTS "${_m}")
      message(FATAL_ERROR "Material ${_m} missing. Run: tools/build_materials.sh")
    endif()
  endforeach()
  # Stale materials (matgen edited since they were compiled) would embed old shaders: compare
  # the stamp tools/build_materials.sh writes with the hash of matgen's sources, and re-check
  # whenever either changes.
  set(_matgen_srcs "${CMAKE_CURRENT_LIST_DIR}/tools/matgen/matgen.cpp" "${CMAKE_CURRENT_LIST_DIR}/tools/matgen/CMakeLists.txt")
  set(_matgen_text "")
  foreach(_f IN LISTS _matgen_srcs)
    file(READ "${_f}" _t)
    string(APPEND _matgen_text "${_t}")
  endforeach()
  string(REPLACE "\r" "" _matgen_text "${_matgen_text}")  # as tools/build_materials.sh: CRLF checkouts
  string(SHA256 _matgen_hash "${_matgen_text}")
  string(SUBSTRING "${_matgen_hash}" 0 16 _matgen_hash)
  set(_stamp "${AIOCAD_MATERIALS_DIR}/.stamp")
  set(_stamp_hash "")
  if(EXISTS "${_stamp}")
    file(STRINGS "${_stamp}" _stamp_hash LIMIT_COUNT 1)
  endif()
  if(NOT _stamp_hash STREQUAL _matgen_hash)
    message(FATAL_ERROR "Materials in ${AIOCAD_MATERIALS_DIR} are older than core/tools/matgen. Run: tools/build_materials.sh")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_matgen_srcs} "${_stamp}")
  set(_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
  add_custom_command(
    OUTPUT "${_gen}/aiocad_materials.c" "${_gen}/aiocad_materials.h"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_gen}"
    COMMAND ${CMAKE_COMMAND} "-DINPUTS=${_mats}" "-DNAMES=AIOCAD_MAT_CAD_LIT;AIOCAD_MAT_CAD_EDGE;AIOCAD_MAT_CAD_LINE;AIOCAD_MAT_CAD_FILL;AIOCAD_MAT_CAD_GLASS;AIOCAD_MAT_CAD_EDGE3;AIOCAD_MAT_CAD_TINT;AIOCAD_MAT_CAD_IMAGE"
            "-DOUT_C=${_gen}/aiocad_materials.c" "-DOUT_H=${_gen}/aiocad_materials.h"
            "-DEXTRA_H=#define AIOCAD_FILAMENT_VERSION \"${FILAMENT_VERSION}\""
            -P "${CMAKE_CURRENT_LIST_DIR}/cmake/bin2c.cmake"
    DEPENDS ${_mats} "${CMAKE_CURRENT_LIST_DIR}/cmake/bin2c.cmake"
    COMMENT "Embedding Filament materials"
    VERBATIM)
  target_sources(aiocad_core PRIVATE src/render/viewport.cpp src/render/document_view.cpp src/render/vulkan_probe.cpp
    "${_gen}/aiocad_materials.c")
  if(ANDROID)
    target_sources(aiocad_core PRIVATE src/platform/android_jni.cpp)
  endif()
  target_include_directories(aiocad_core PRIVATE "${_gen}")
  target_link_libraries(aiocad_core PRIVATE aiocad::filament)
  target_compile_definitions(aiocad_core PRIVATE AIOCAD_WITH_RENDER=1)
else()
  target_compile_definitions(aiocad_core PRIVATE AIOCAD_WITH_RENDER=0)
endif()

# ---------------------------------------------------------------- tests
if(AIOCAD_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/model)
  add_subdirectory(tests)
endif()
if(AIOCAD_FUZZ)
  add_subdirectory(fuzz)
endif()
