// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../../experiments/llrender/core/alpha_stream.h"

class LLDrawInfo;
namespace render_extract::m5_alpha
{
// Viewer thread only. Observe the actual LLDrawInfo submissions after
// palette acceptance. Keep depth restore, DoF and glow-only redraws out.
void begin() noexcept;
void draw(unsigned phase, bool rigged, bool particle, const LLDrawInfo& info) noexcept;
render::alpha_stream::Stats finish(bool completed) noexcept;

// Borrow for synchronous consumption within the active display, until
// the next begin or stop. No viewer objects or GL resources are retained.
const render::alpha_stream::Frame* latest() noexcept;
void stop() noexcept;
}
