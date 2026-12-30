# SPDX-License-Identifier: GPL-3.0-or-later
# Visual Studio's ClangCL toolset does not translate CMake's IPO property to
# an LLVM LTO compile flag. Evaluate the target's configuration-specific IPO
# setting first, then its general setting, so excluded targets stay native.
if (MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_GENERATOR MATCHES "^Visual Studio")
  set(_vk_ipo_config "$<TARGET_PROPERTY:INTERPROCEDURAL_OPTIMIZATION_$<UPPER_CASE:$<CONFIG>>>")
  set(_vk_ipo "$<IF:$<STREQUAL:${_vk_ipo_config},>,$<TARGET_PROPERTY:INTERPROCEDURAL_OPTIMIZATION>,${_vk_ipo_config}>")
  add_compile_options("$<$<BOOL:${_vk_ipo}>:/clang:-flto=full>")
endif ()
