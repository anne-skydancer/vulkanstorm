// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>

class LLWindow;
class LLCullResult;
namespace render::alpha_submission { struct Command; }
namespace render::alpha_owned { struct Mesh; struct Palette; struct Draw; }
namespace render_extract::m5
{
// Display thread only. Selection precedes the creation of the WGL context
// and shader selection. Other executables retain the platform default.
void select(const std::string& executable) noexcept;
bool selected() noexcept;
void open();
bool active() noexcept;
std::uint64_t display() noexcept;
bool submitAlpha(std::uint64_t display, const render::alpha_owned::Mesh& mesh,
                 const render::alpha_submission::Command& command, bool sample,
                 const render::alpha_owned::Draw* run=nullptr, unsigned count=1) noexcept;
struct VolumeDraw { unsigned first, count, base; };
bool submitVolumes(const VolumeDraw*,unsigned count,unsigned width) noexcept;
render::alpha_owned::Palette alphaPalette(std::uint64_t display, const void* key,
                                         const float* values, unsigned joints) noexcept;
bool begin(int width, int height);
bool needsGeometry() noexcept;
void beforeWorldCull() noexcept;
void sampleSun(LLCullResult&, const unsigned* passes, unsigned count, unsigned cascade,
               unsigned width, unsigned height, const float* view, const float* projection) noexcept;
void measureAlpha(std::uint32_t accum, std::uint32_t trans, std::uint32_t depth, std::uint32_t opaque);
void submitWorld();
void present(LLWindow& window);
void close();
}
