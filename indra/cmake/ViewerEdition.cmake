# SPDX-License-Identifier: GPL-3.0-or-later
# A disabled edition macro must be absent. The viewer uses both #if and #ifdef.
foreach(_macro LL_RELEASE LL_RELEASE_WITH_DEBUG_INFO LL_RELEASE_FOR_DOWNLOAD)
  string(REGEX REPLACE "(^|[ \t])[-/]D${_macro}(=[^ \t]+)?([ \t]|$)" " "
         _ll_build_flags "${_ll_build_flags}")
endforeach()
add_compile_definitions(
  LL_RELEASE=1
  "$<$<CONFIG:RelWithDebInfo>:LL_RELEASE_WITH_DEBUG_INFO=1>"
  "$<$<CONFIG:Release>:LL_RELEASE_FOR_DOWNLOAD=1>"
)
