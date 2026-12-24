# SPDX-License-Identifier: GPL-3.0-or-later
include(FetchContent)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG ${GOOGLETEST_TAG}
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(googletest)

add_executable(aiocad_core_tests
  geom_test.cpp
  geom2d_occt_test.cpp
  capi_test.cpp
  crash_log_test.cpp
  document_capi_test.cpp
  job_capi_test.cpp
  drag_capi_test.cpp
  plan_capi_test.cpp
  sheet_capi_test.cpp
  $<$<BOOL:${AIOCAD_WITH_RENDER}>:render_test.cpp>
  $<$<BOOL:${AIOCAD_WITH_RENDER}>:render_document_test.cpp>
  $<$<BOOL:${AIOCAD_WITH_RENDER}>:render_draft_test.cpp>
  $<$<BOOL:${AIOCAD_WITH_RENDER}>:render_sheet_test.cpp>
)
target_link_libraries(aiocad_core_tests PRIVATE aiocad_geom aiocad_geom2d aiocad_core GTest::gtest_main)
target_include_directories(aiocad_core_tests SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/../third_party/nlohmann_json")
target_compile_definitions(aiocad_core_tests PRIVATE
  AIOCAD_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}"
  AIOCAD_FIXTURES_DIR="${PROJECT_SOURCE_DIR}/../tests/fixtures"
  AIOCAD_WITH_RENDER=$<BOOL:${AIOCAD_WITH_RENDER}>)
set_target_properties(aiocad_core_tests PROPERTIES BUILD_RPATH "$<TARGET_FILE_DIR:aiocad_core>;${AIOCAD_OCCT_LIB_DIR}")

if(WIN32)
  # Windows has no RPATH: test discovery runs the exe at build time, so the core and OCCT DLLs
  # must sit next to it.
  file(GLOB _occt_dlls "${AIOCAD_OCCT_BIN_DIR}/*.dll")
  add_custom_command(TARGET aiocad_core_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:aiocad_core> ${_occt_dlls}
            $<TARGET_FILE_DIR:aiocad_core_tests>
    VERBATIM)
endif()

include(GoogleTest)
gtest_discover_tests(aiocad_core_tests DISCOVERY_TIMEOUT 60)

add_executable(aiocad_part_tests
  part/naming_test.cpp
  part/sketch_test.cpp
  part/features_test.cpp part/forms_test.cpp part/steps_test.cpp
  part/build_test.cpp
  part/pick_test.cpp
  part/project_test.cpp
  part/export_test.cpp part/import_test.cpp part/section_test.cpp part/assembly_test.cpp part/insert_test.cpp
  part/sample_test.cpp
  part/view_test.cpp
)
target_link_libraries(aiocad_part_tests PRIVATE aiocad_part aiocad_io GTest::gtest_main)
target_compile_definitions(aiocad_part_tests PRIVATE AIOCAD_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(aiocad_part_tests PROPERTIES BUILD_RPATH "${AIOCAD_OCCT_LIB_DIR}")
if(WIN32)
  add_dependencies(aiocad_part_tests aiocad_core_tests)  # which copies OCCT's DLLs to the same directory
endif()
gtest_discover_tests(aiocad_part_tests DISCOVERY_TIMEOUT 60)

if(AIOCAD_WITH_RENDER AND AIOCAD_TARGET_ID STREQUAL "linux")
  # No Vulkan driver at all: the viewport must fail softly (the probe is per process, so this is
  # a separate test process).
  add_test(NAME NoVulkan.ViewportFailsSoftly.no_driver
           COMMAND aiocad_core_tests --gtest_filter=NoVulkan.ViewportFailsSoftly)
  set_tests_properties(NoVulkan.ViewportFailsSoftly.no_driver PROPERTIES ENVIRONMENT
    "AIOCAD_EXPECT_NO_VULKAN=1;VK_ICD_FILENAMES=/nonexistent/icd.json;VK_DRIVER_FILES=/nonexistent/icd.json")
endif()
