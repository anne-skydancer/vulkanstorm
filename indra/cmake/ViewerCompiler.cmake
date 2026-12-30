# SPDX-License-Identifier: GPL-3.0-or-later
# Check both languages before configuring dependencies or using a stale cache.
foreach(_lang IN ITEMS C CXX)
  if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if (NOT CMAKE_${_lang}_COMPILER_ID STREQUAL "Clang" OR
        NOT CMAKE_${_lang}_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
      message(FATAL_ERROR
        "Windows requires ClangCL for ${_lang}. Configure a fresh build directory "
        "with -T ClangCL in Visual Studio or clang-cl for both languages in Ninja.")
    endif()
  elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if (NOT CMAKE_${_lang}_COMPILER_ID STREQUAL "Clang" OR
        NOT CMAKE_${_lang}_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
      message(FATAL_ERROR
        "Linux requires Clang for ${_lang}. Configure a fresh build directory "
        "with clang and clang++.")
    endif()
  endif()
endforeach()
