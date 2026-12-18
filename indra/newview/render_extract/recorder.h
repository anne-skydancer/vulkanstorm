// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class LLCamera;
namespace render_extract
{
// Only the outermost display on the viewer thread may publish a sample.
class Scope
{
    bool owner = false;
public:
    explicit Scope(bool world, bool snapshot = false) noexcept;
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    ~Scope();
    void gather() noexcept;
    void finish() noexcept;
};

void view(const LLCamera& camera, bool hud) noexcept;
void stop() noexcept;
}
