# SPDX-License-Identifier: GPL-3.0-or-later
# Model tests: document + file format, no OCCT or Filament. Fast, and built under sanitizers in CI.
include(FetchContent)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG ${GOOGLETEST_TAG}
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(googletest)

add_executable(aiocad_model_tests
  document_test.cpp
  drawing_test.cpp
  expr_test.cpp
  geom2d_test.cpp
  geom2d_edit_test.cpp
  edit_test.cpp clipboard_test.cpp
  draw2d_test.cpp
  io_test.cpp
  jobs_test.cpp
  dxf_test.cpp
  thumbnail_test.cpp
  unused_test.cpp schema3_test.cpp schema4_test.cpp schema5_test.cpp schema6_test.cpp schema7_test.cpp schema8_test.cpp schema9_test.cpp text_test.cpp building_test.cpp link_test.cpp sheet_test.cpp sheet_dxf_test.cpp steps_test.cpp constraints_test.cpp attachments_test.cpp rule_state_test.cpp drag_test.cpp infer_test.cpp hatching_test.cpp plan_dimensions_test.cpp
  plan_test.cpp
  plan_mesh_test.cpp
  fill_test.cpp
  plan_drawing_test.cpp
  plan_export_test.cpp
  pdf_test.cpp
  dwg_test.cpp
  region_test.cpp
  solver_test.cpp
  mates_test.cpp
  picture_test.cpp
  mesh_file_test.cpp
)
target_link_libraries(aiocad_model_tests PRIVATE aiocad_solver aiocad_sheet aiocad_plan aiocad_pdf aiocad_files aiocad_dxf aiocad_draw2d aiocad_io aiocad_jobs aiocad_document aiocad_expr aiocad_geom2d aiocad_miniz GTest::gtest_main)
target_include_directories(aiocad_model_tests PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../src")
target_include_directories(aiocad_model_tests SYSTEM PRIVATE "${AIOCAD_LIBDXFRW_DIR}/src"
  "${CMAKE_CURRENT_LIST_DIR}/../../../third_party/nlohmann_json")
target_compile_definitions(aiocad_model_tests PRIVATE AIOCAD_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}"
  AIOCAD_FUZZ_CORPUS_DIR="${CMAKE_CURRENT_LIST_DIR}/../../fuzz/corpus"
  AIOCAD_LIBRARY_JSON="${CMAKE_CURRENT_LIST_DIR}/../../../app/assets/library/library.json"
  AIOCAD_FIXTURES_DIR="${CMAKE_CURRENT_LIST_DIR}/../../../tests/fixtures")

include(GoogleTest)
gtest_discover_tests(aiocad_model_tests DISCOVERY_TIMEOUT 60)
