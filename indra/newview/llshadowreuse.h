// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llshadowdemand.h"

namespace llshadowreuse
{
// The display owner installs the cache only for the current-pose overlay.
// Replay, static fill, all beauty views and other GL threads have no scope.
struct Overlay
{
    static inline thread_local llshadowranges::Pool* current=nullptr;
    llshadowranges::Pool* previous=current;
    explicit Overlay(llshadowranges::Pool* pool)
    {
        current=pool;
        if (pool) pool->begin();
    }
    ~Overlay() { current=previous; }
};

struct Draw
{
    static inline thread_local Draw* current=nullptr;
    Draw* previous=current;
    llshadowdemand::Face face;
    const void* palette=nullptr;
    const void* shader=nullptr;
    Draw(const float* view, const float* projection, bool replay) : face(view,projection)
    {
        current=(!replay && Overlay::current) ? this : nullptr;
    }
    ~Draw() { current=previous; }
};
}
