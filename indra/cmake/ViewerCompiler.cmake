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
  # A Visual Studio toolset or a stale CMake cache can select a different
  # installation even when the pinned binaries are first on PATH.
  if(DEFINED ENV{VKSTORM_LLVM_VERSION} AND
     NOT CMAKE_${_lang}_COMPILER_VERSION STREQUAL "$ENV{VKSTORM_LLVM_VERSION}")
    message(FATAL_ERROR "Expected Clang $ENV{VKSTORM_LLVM_VERSION} for ${_lang}, got ${CMAKE_${_lang}_COMPILER_VERSION}")
  endif()
endforeach()

if(DEFINED ENV{VKSTORM_LLVM_ROOT})
  file(TO_CMAKE_PATH "$ENV{VKSTORM_LLVM_ROOT}/bin" _llvm_bin)
  foreach(_tool CMAKE_C_COMPILER CMAKE_CXX_COMPILER CMAKE_LINKER CMAKE_AR)
    get_filename_component(_tool_dir "${${_tool}}" DIRECTORY)
    if(NOT _tool_dir STREQUAL _llvm_bin)
      message(FATAL_ERROR "${_tool}=${${_tool}} is outside the pinned LLVM directory ${_llvm_bin}")
    endif()
    message(STATUS "Pinned LLVM $ENV{VKSTORM_LLVM_VERSION}: ${_tool}=${${_tool}}")
  endforeach()
endif()
