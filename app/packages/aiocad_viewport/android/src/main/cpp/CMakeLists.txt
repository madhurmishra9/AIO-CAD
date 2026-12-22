# SPDX-License-Identifier: GPL-3.0-or-later
# Android native build for the aiocad_viewport plugin: the engine + a small JNI shim.
# OCCT shared libraries are IMPORTED targets, so the Android Gradle plugin packages them
# (and libc++_shared.so) into the APK automatically.
cmake_minimum_required(VERSION 3.22)
project(aiocad_viewport_android C CXX)

set(AIOCAD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
get_filename_component(_here "${CMAKE_CURRENT_LIST_DIR}" REALPATH)
get_filename_component(_core_dir "${_here}/../../../../../../../core" ABSOLUTE)
add_subdirectory("${_core_dir}" "${CMAKE_CURRENT_BINARY_DIR}/aiocad_core")

add_library(aiocad_viewport_jni SHARED aiocad_viewport_jni.cpp)
target_link_libraries(aiocad_viewport_jni PRIVATE aiocad_core android log)
target_link_options(aiocad_viewport_jni PRIVATE -Wl,--no-undefined)
