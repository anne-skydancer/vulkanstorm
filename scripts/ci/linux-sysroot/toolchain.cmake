# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
#
# CMake toolchain file of the Linux build (doc/release_channels.md): compile and link on the
# GitHub ubuntu-latest runner as if on Ubuntu 24.04, against the sysroot that make-sysroot.sh
# builds (Ubuntu 24.04's glibc, libstdc++ and system libraries). The package then needs no
# more than glibc 2.39, GLIBCXX_3.4.33 and CXXABI_1.3.15, and runs on 24.04 and newer.
#
# Environment (the Linux step of .github/actions/viewer-build sets it):
#   VKSTORM_SYSROOT         the unpacked sysroot
#   VKSTORM_LINUX_COMPILER  the compiler, from the "compiler" field of .github/build-platforms.json:
#                           gcc-<major>, the major being the sysroot's GCC (packages.txt)
#
# Host and target are both x86-64 Linux, so CMAKE_SYSTEM_NAME stays unset and what is built
# still runs on the runner. Nothing here touches the compile flags of the viewer
# (indra/cmake/00-Common.cmake): -ffp-contract=off, -march and the rest stay as they are.

set(_vk_sysroot "$ENV{VKSTORM_SYSROOT}")
set(_vk_compiler "$ENV{VKSTORM_LINUX_COMPILER}")
if(NOT EXISTS "${_vk_sysroot}/usr/include/features.h")
  message(FATAL_ERROR "VKSTORM_SYSROOT='${_vk_sysroot}' is not a sysroot (no usr/include/features.h)")
endif()

if(_vk_compiler MATCHES "^gcc-([0-9]+)$")
  set(_vk_gcc "${CMAKE_MATCH_1}")
  # The sysroot holds one GCC's runtime. A compiler of another major would pair its own
  # headers with that runtime, which no GCC supports: refuse it here.
  set(_vk_gcc_dir "${_vk_sysroot}/usr/lib/gcc/x86_64-linux-gnu/${_vk_gcc}")
  set(_vk_cxx_headers "${_vk_sysroot}/usr/include/c++/${_vk_gcc}")
  if(NOT EXISTS "${_vk_gcc_dir}/libstdc++.so" OR NOT IS_DIRECTORY "${_vk_cxx_headers}")
    message(FATAL_ERROR "The sysroot has no GCC ${_vk_gcc} C++ runtime (${_vk_gcc_dir}); "
                        "the compiler must be the sysroot's GCC major (scripts/ci/linux-sysroot/packages.txt)")
  endif()
  set(CMAKE_C_COMPILER "gcc-${_vk_gcc}")
  set(CMAKE_CXX_COMPILER "g++-${_vk_gcc}")
  set(CMAKE_SYSROOT "${_vk_sysroot}")
  # GCC looks for the libstdc++ headers relative to its own prefix, that is on the host: name the
  # sysroot's (the host's GCC 14 is 14.3, the sysroot's 14.2).
  set(CMAKE_CXX_FLAGS_INIT "-nostdinc++ -isystem ${_vk_cxx_headers} -isystem ${_vk_sysroot}/usr/include/x86_64-linux-gnu/c++/${_vk_gcc} -isystem ${_vk_cxx_headers}/backward")
  # The driver finds its start files (Scrt1.o, crti.o, crtbeginS.o) and its library directories
  # (and with them libc.so, libm.so, libstdc++.so, libgcc_s.so) relative to GCC's own prefix, that
  # is on the HOST, and does not apply --sysroot to them: the host's glibc 2.43 would be linked
  # (the first run's host-leak guard showed the host's Scrt1.o and libc.so). -B names the
  # sysroot's start-file directories first. The library directories (-L) go to the END of the
  # link line (the standard libraries), after the viewer's own -L directories: a library named
  # by file (libglib-2.0.a, the prebuilt one) must still come from the autobuild package and not
  # from the sysroot's system package of the same name; the driver's own host directories come
  # after every -L of the command line.
  set(CMAKE_C_FLAGS_INIT "-B${_vk_sysroot}/usr/lib/x86_64-linux-gnu/ -B${_vk_gcc_dir}/")
  set(CMAKE_CXX_FLAGS_INIT "${CMAKE_CXX_FLAGS_INIT} -B${_vk_sysroot}/usr/lib/x86_64-linux-gnu/ -B${_vk_gcc_dir}/")
  set(_vk_link_dirs "-L${_vk_gcc_dir} -L${_vk_sysroot}/usr/lib/x86_64-linux-gnu -L${_vk_sysroot}/usr/lib")
  set(CMAKE_C_STANDARD_LIBRARIES_INIT "${_vk_link_dirs}")
  set(CMAKE_CXX_STANDARD_LIBRARIES_INIT "${_vk_link_dirs}")
else()
  message(FATAL_ERROR "VKSTORM_LINUX_COMPILER='${_vk_compiler}': only gcc-<major> is supported by this toolchain file")
endif()
