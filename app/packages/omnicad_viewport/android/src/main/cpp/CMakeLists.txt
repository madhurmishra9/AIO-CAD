# Android native build for the omnicad_viewport plugin: the engine + a small JNI shim.
# OCCT shared libraries are IMPORTED targets, so the Android Gradle plugin packages them
# (and libc++_shared.so) into the APK automatically.
cmake_minimum_required(VERSION 3.22)
project(omnicad_viewport_android C CXX)

set(OMNICAD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
get_filename_component(_here "${CMAKE_CURRENT_LIST_DIR}" REALPATH)
get_filename_component(_core_dir "${_here}/../../../../../../../core" ABSOLUTE)
add_subdirectory("${_core_dir}" "${CMAKE_CURRENT_BINARY_DIR}/omnicad_core")

add_library(omnicad_viewport_jni SHARED omnicad_viewport_jni.cpp)
target_link_libraries(omnicad_viewport_jni PRIVATE omnicad_core android log)
target_link_options(omnicad_viewport_jni PRIVATE -Wl,--no-undefined)
