// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llrendertarget.h"

namespace llframe
{
// The G-buffer owns depth. The lighting target references the same image
// without owning it. Existing readers consume the two LLRenderTarget views.
class Targets
{
public:
    Targets() = default;
    Targets(const Targets&) = delete;
    Targets& operator=(const Targets&) = delete;

    bool allocateDeferred(U32 width, U32 height, bool hdr, bool emissive, bool main_view);
    void releaseDeferred();

    LLRenderTarget deferredScreen;
    LLRenderTarget screen;
};
}
