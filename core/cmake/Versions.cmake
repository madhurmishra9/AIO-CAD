# SPDX-License-Identifier: GPL-3.0-or-later
# Parses third_party/versions.env (KEY=VALUE) into CMake variables of the same names (ADR-010).
set(_versions_file "${CMAKE_CURRENT_LIST_DIR}/../../third_party/versions.env")
file(STRINGS "${_versions_file}" _lines REGEX "^[A-Z0-9_]+=")
foreach(_line IN LISTS _lines)
  string(REGEX MATCH "^([A-Z0-9_]+)=(.*)$" _ "${_line}")
  set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_versions_file}")
