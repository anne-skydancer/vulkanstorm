// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lldir.h"

namespace llshadowdemand
{
// Called on the display thread during setup. Control executables must
// never acquire the experiment merely by allocating a sparse atlas.
inline bool viewer()
{
#if LL_WINDOWS
    return gDirUtilp && gDirUtilp->getExecutableFilename()=="vulkanstorm-demand.exe";
#else
    return false;
#endif
}
}
