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

include(GoogleTest)
gtest_discover_tests(omnicad_core_tests DISCOVERY_TIMEOUT 60)
