include(FetchContent)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG ${GOOGLETEST_TAG}
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(googletest)

add_executable(omnicad_core_tests
  geom_test.cpp
  capi_test.cpp
  $<$<BOOL:${OMNICAD_WITH_RENDER}>:render_test.cpp>
)
target_link_libraries(omnicad_core_tests PRIVATE omnicad_geom omnicad_core GTest::gtest_main)
target_compile_definitions(omnicad_core_tests PRIVATE
  OMNICAD_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}"
  OMNICAD_WITH_RENDER=$<BOOL:${OMNICAD_WITH_RENDER}>)
set_target_properties(omnicad_core_tests PROPERTIES BUILD_RPATH "$<TARGET_FILE_DIR:omnicad_core>;${OMNICAD_OCCT_LIB_DIR}")

if(WIN32)
  # Windows has no RPATH: test discovery runs the exe at build time, so the core and OCCT DLLs
  # must sit next to it.
  file(GLOB _occt_dlls "${OMNICAD_OCCT_LIB_DIR}/../bin/*.dll")
  add_custom_command(TARGET omnicad_core_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:omnicad_core> ${_occt_dlls}
            $<TARGET_FILE_DIR:omnicad_core_tests>
    VERBATIM)
endif()

include(GoogleTest)
gtest_discover_tests(omnicad_core_tests DISCOVERY_TIMEOUT 60)
