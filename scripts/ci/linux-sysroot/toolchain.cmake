# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# Linux CI compiles on the runner against the Ubuntu 24.04 sysroot built by
# make-sysroot.sh. Keep its glibc and libstdc++ floor (doc/release_channels.md).
# VKSTORM_SYSROOT names the unpacked sysroot; VKSTORM_LINUX_COMPILER names
# clang-<major> from .github/build-platforms.json.

set(_vk_sysroot "$ENV{VKSTORM_SYSROOT}")
set(_vk_compiler "$ENV{VKSTORM_LINUX_COMPILER}")
if(NOT EXISTS "${_vk_sysroot}/usr/include/features.h")
  message(FATAL_ERROR "VKSTORM_SYSROOT='${_vk_sysroot}' is not a sysroot (no usr/include/features.h)")
endif()
if(NOT _vk_compiler MATCHES "^clang-([0-9]+)$")
  message(FATAL_ERROR "VKSTORM_LINUX_COMPILER='${_vk_compiler}': expected clang-<major>")
endif()
set(_vk_clang "${CMAKE_MATCH_1}")
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/packages.txt" _vk_gcc_line REGEX "^gcc [0-9]+$")
if(NOT _vk_gcc_line MATCHES "^gcc ([0-9]+)$")
  message(FATAL_ERROR "Expected one GCC runtime major in scripts/ci/linux-sysroot/packages.txt")
endif()
set(_vk_gcc "${CMAKE_MATCH_1}")
set(_vk_gcc_dir "${_vk_sysroot}/usr/lib/gcc/x86_64-linux-gnu/${_vk_gcc}")
set(_vk_cxx_headers "${_vk_sysroot}/usr/include/c++/${_vk_gcc}")
if(NOT EXISTS "${_vk_gcc_dir}/libstdc++.so" OR NOT IS_DIRECTORY "${_vk_cxx_headers}")
  message(FATAL_ERROR "The sysroot has no GCC ${_vk_gcc} C++ runtime (${_vk_gcc_dir})")
endif()

set(CMAKE_C_COMPILER "clang-${_vk_clang}")
set(CMAKE_CXX_COMPILER "clang++-${_vk_clang}")
set(CMAKE_AR "llvm-ar-${_vk_clang}")
set(CMAKE_RANLIB "llvm-ranlib-${_vk_clang}")
set(CMAKE_SYSROOT "${_vk_sysroot}")
# Select the sysroot's GCC runtime explicitly, never the runner's. Preserve the
# viewer's own library search order: sysroot -L entries go at the end of links.
set(_vk_driver "--gcc-install-dir=${_vk_gcc_dir} -B${_vk_sysroot}/usr/lib/x86_64-linux-gnu/ -B${_vk_gcc_dir}/")
set(CMAKE_C_FLAGS_INIT "${_vk_driver}")
set(CMAKE_CXX_FLAGS_INIT "${_vk_driver} -nostdinc++ -isystem ${_vk_cxx_headers} -isystem ${_vk_sysroot}/usr/include/x86_64-linux-gnu/c++/${_vk_gcc} -isystem ${_vk_cxx_headers}/backward")
# LLD handles Clang LTO bitcode. Put this on link commands, including CMake's
# compiler probes, since the viewer overrides CMAKE_EXE_LINKER_FLAGS itself.
set(_vk_link_dirs "-fuse-ld=lld-${_vk_clang} -L${_vk_gcc_dir} -L${_vk_sysroot}/usr/lib/x86_64-linux-gnu -L${_vk_sysroot}/usr/lib")
set(CMAKE_C_STANDARD_LIBRARIES_INIT "${_vk_link_dirs}")
set(CMAKE_CXX_STANDARD_LIBRARIES_INIT "${_vk_link_dirs}")
