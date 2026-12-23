# SPDX-License-Identifier: GPL-3.0-or-later
# libFuzzer targets for untrusted-input parsers (brief §6). Configure with clang and
#   -DAIOCAD_MODEL_ONLY=ON -DAIOCAD_FUZZ=ON -DAIOCAD_SANITIZE=address,undefined
# then run e.g.  build/fuzz/fuzz/aiocad_load_fuzz -max_total_time=120 core/fuzz/corpus/load
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "AIOCAD_FUZZ needs clang (libFuzzer)")
endif()

foreach(_t load json rules)
  add_executable(aiocad_${_t}_fuzz ${_t}_fuzz.cpp)
  target_link_libraries(aiocad_${_t}_fuzz PRIVATE aiocad_io aiocad_document)
  target_include_directories(aiocad_${_t}_fuzz PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src")
  target_compile_options(aiocad_${_t}_fuzz PRIVATE -fsanitize=fuzzer)
  target_link_options(aiocad_${_t}_fuzz PRIVATE -fsanitize=fuzzer)
endforeach()

add_executable(aiocad_dxf_fuzz dxf_fuzz.cpp)
target_link_libraries(aiocad_dxf_fuzz PRIVATE aiocad_dxf aiocad_document)
target_include_directories(aiocad_dxf_fuzz PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src")
target_compile_options(aiocad_dxf_fuzz PRIVATE -fsanitize=fuzzer)
target_link_options(aiocad_dxf_fuzz PRIVATE -fsanitize=fuzzer)

add_executable(aiocad_dwg_fuzz dwg_fuzz.cpp)
target_link_libraries(aiocad_dwg_fuzz PRIVATE aiocad_dxf aiocad_document)
target_include_directories(aiocad_dwg_fuzz PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src")
target_compile_options(aiocad_dwg_fuzz PRIVATE -fsanitize=fuzzer)
target_link_options(aiocad_dwg_fuzz PRIVATE -fsanitize=fuzzer)

add_executable(aiocad_dxf_refs_fuzz dxf_refs_fuzz.cpp)
target_link_libraries(aiocad_dxf_refs_fuzz PRIVATE aiocad_dxf aiocad_document)
target_include_directories(aiocad_dxf_refs_fuzz PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src")
target_compile_options(aiocad_dxf_refs_fuzz PRIVATE -fsanitize=fuzzer)
target_link_options(aiocad_dxf_refs_fuzz PRIVATE -fsanitize=fuzzer)

add_executable(aiocad_expr_fuzz expr_fuzz.cpp)
target_link_libraries(aiocad_expr_fuzz PRIVATE aiocad_expr)
target_compile_options(aiocad_expr_fuzz PRIVATE -fsanitize=fuzzer)
target_link_options(aiocad_expr_fuzz PRIVATE -fsanitize=fuzzer)

add_executable(aiocad_plan_fuzz plan_fuzz.cpp)
target_link_libraries(aiocad_plan_fuzz PRIVATE aiocad_plan aiocad_draw2d)
target_compile_options(aiocad_plan_fuzz PRIVATE -fsanitize=fuzzer)
target_link_options(aiocad_plan_fuzz PRIVATE -fsanitize=fuzzer)

add_executable(aiocad_region_fuzz region_fuzz.cpp)
target_link_libraries(aiocad_region_fuzz PRIVATE aiocad_draw2d aiocad_geom2d)
target_compile_options(aiocad_region_fuzz PRIVATE -fsanitize=fuzzer)
target_link_options(aiocad_region_fuzz PRIVATE -fsanitize=fuzzer)

# Writes the seed corpus (valid files); its output is committed under corpus/.
add_executable(aiocad_fuzz_seed seed.cpp)
target_link_libraries(aiocad_fuzz_seed PRIVATE aiocad_io aiocad_document)
target_include_directories(aiocad_fuzz_seed PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src")
