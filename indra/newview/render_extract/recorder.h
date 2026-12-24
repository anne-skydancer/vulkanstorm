// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lighting.h"

class LLCamera;
namespace render_extract
{
// Only the outermost display on the viewer thread may publish a sample.
class Scope
{
    bool owner = false;
    bool tracking = false;
public:
    explicit Scope(bool world, bool snapshot = false) noexcept;
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    ~Scope();
    void camera(const LLCamera& camera) noexcept;
    void gather() noexcept;
    void finish() noexcept;
};

void view(const LLCamera& camera, bool hud) noexcept;
void cascade(unsigned index, const float* direction, const float* splits,
             const float* view, const float* projection, bool reused) noexcept;
void mainAlpha(bool requested, bool supported, bool attempted, bool drew) noexcept;
void stop() noexcept;
}
