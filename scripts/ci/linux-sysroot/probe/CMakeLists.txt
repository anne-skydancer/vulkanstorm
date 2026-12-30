# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# A C and C++ LTO archive/link probe built before the viewer. On Linux the
# floor and host-leak checks also verify the Ubuntu 24.04 sysroot. Windows CI
# uses the same source to check the ClangCL toolset. Not part of the viewer.
cmake_minimum_required(VERSION 3.20)
project(vkstorm_sysroot_probe C CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../indra/cmake/ViewerCompiler.cmake)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../indra/cmake/ClangCLLTO.cmake)
add_library(probe_library STATIC library.cpp)
add_executable(probe_cxx main.cpp)
target_link_libraries(probe_cxx PRIVATE probe_library)
add_executable(probe_c main.c)
if(MSVC AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
  target_compile_options(probe_c PRIVATE /WX /arch:AVX2 /clang:-ffp-contract=off)
  add_executable(probe_shadow ../../../../indra/newview/tests/llshadowcascadefit_test.cpp)
  target_include_directories(probe_shadow PRIVATE ../../../../indra/newview)
  target_compile_options(probe_shadow PRIVATE /WX /O2 /arch:AVX2 /clang:-ffp-contract=off)
endif()
