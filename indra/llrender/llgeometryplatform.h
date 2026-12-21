// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#if LL_WINDOWS || (LL_LINUX && LL_SDL2 && !LL_MESA_HEADLESS)
#define LL_HAS_GL46_DEVICE 1
#else
#define LL_HAS_GL46_DEVICE 0
#endif
