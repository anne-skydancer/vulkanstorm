# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# A C and C++ LTO archive/link probe built before the viewer. On Linux the
# floor and host-leak checks also verify the Ubuntu 24.04 sysroot. Windows CI
# uses the same source to check the ClangCL toolset. Not part of the viewer.
cmake_minimum_required(VERSION 3.20)
project(vkstorm_sysroot_probe C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
add_library(probe_library STATIC library.cpp)
add_executable(probe_cxx main.cpp)
target_link_libraries(probe_cxx PRIVATE probe_library)
add_executable(probe_c main.c)
