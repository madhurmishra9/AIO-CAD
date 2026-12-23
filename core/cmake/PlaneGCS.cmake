# SPDX-License-Identifier: GPL-3.0-or-later
# PlaneGCS (FreeCAD, LGPL-2.1-or-later) and Eigen (MPL-2.0), fetched and patched by
# tools/fetch_planegcs.sh and built here with the core's flags (ADR-008). Defines target
# aiocad_planegcs; only core/src/solver may link it.
set(AIOCAD_PLANEGCS_DIR "${AIOCAD_DEPS_DIR}/planegcs" CACHE PATH "PlaneGCS and Eigen (tools/fetch_planegcs.sh)")
set(_stamp "${AIOCAD_PLANEGCS_DIR}/.aiocad-version")
if(NOT EXISTS "${_stamp}")
  message(FATAL_ERROR "PlaneGCS not found in ${AIOCAD_PLANEGCS_DIR}. Run tools/fetch_planegcs.sh.")
endif()
file(READ "${_stamp}" _have)
string(STRIP "${_have}" _have)
set(_want "${PLANEGCS_FREECAD_COMMIT}+${EIGEN_COMMIT}+${PLANEGCS_PATCH}")
if(NOT _have STREQUAL _want)
  message(FATAL_ERROR "PlaneGCS in ${AIOCAD_PLANEGCS_DIR} is ${_have}, but third_party/versions.env pins ${_want}. "
                      "Run tools/fetch_planegcs.sh.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_stamp}")

find_package(Threads REQUIRED)  # PlaneGCS diagnoses with std::async
set(_gcs "${AIOCAD_PLANEGCS_DIR}/planegcs")
add_library(aiocad_planegcs STATIC "${_gcs}/GCS.cpp" "${_gcs}/Constraints.cpp" "${_gcs}/Geo.cpp"
            "${_gcs}/SubSystem.cpp" "${_gcs}/qp_eq.cpp")
target_include_directories(aiocad_planegcs SYSTEM PUBLIC "${_gcs}" "${AIOCAD_PLANEGCS_DIR}/eigen")
target_compile_definitions(aiocad_planegcs PUBLIC EIGEN_MPL2_ONLY)
target_link_libraries(aiocad_planegcs PUBLIC Threads::Threads)
set_target_properties(aiocad_planegcs PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(MSVC)
  target_compile_options(aiocad_planegcs PRIVATE /W0 /bigobj)
  target_compile_definitions(aiocad_planegcs PRIVATE _USE_MATH_DEFINES NOMINMAX)
else()
  target_compile_options(aiocad_planegcs PRIVATE -w)
endif()
