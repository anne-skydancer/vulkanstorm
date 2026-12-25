# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# A toy built with the Linux toolchain file before the viewer is configured: it proves that the
# toolchain compiles and links against the Ubuntu 24.04 sysroot (the floor check and the
# host-leak guard then run over it). Not part of the viewer.
cmake_minimum_required(VERSION 3.20)
project(vkstorm_sysroot_probe C CXX)
set(CMAKE_CXX_STANDARD 20)
add_executable(probe_cxx main.cpp)
add_executable(probe_c main.c)
