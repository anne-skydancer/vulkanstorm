// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Check once on the current context. Linux exposes GL prototypes, so testing
// the address of the linked function does not test the driver's dispatch.
#if LL_WINDOWS
namespace llgeometry::gl46
{
template<typename Proc>
inline bool validProcedure(Proc proc) noexcept
{
    const auto value = reinterpret_cast<std::uintptr_t>(proc);
    return value > 3 && value != UINTPTR_MAX;
}
}
#define LL_GL46_ENTRY(proc) ::llgeometry::gl46::validProcedure(proc)
#else
#include <SDL2/SDL_video.h>
#define LL_GL46_ENTRY(proc) (SDL_GL_GetProcAddress(#proc) != nullptr)
#endif
