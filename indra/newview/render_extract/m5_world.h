// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lighting.h"
#include <cstdint>
#include <memory>

class LLCullResult;
namespace render::live { struct Inputs; }

namespace render_extract::m5
{
struct WorldStats
{
    std::uint64_t draws{}, indices{}, masked{}, pbr{}, rigged{}, attachments{};
    std::uint64_t poses{}, poseFloats{}, pending{}, lights{}, projectors{}, faces{};
    std::uint64_t batches{}, packets{}, rejected{};
};
struct WorldFrame
{
    std::uint64_t display{};
    WorldStats stats;
    std::shared_ptr<const render::live::Inputs> inputs;
};

// Main display thread only. Begin after the deferred geometry pass, feed
// the accepted lights in their selection order, finish before UI or swap.
// An aborted or failed capture never publishes part of a display.
void beginWorld(std::uint64_t display, LLCullResult& result, bool captureRange) noexcept;
void worldLamp(Path path, LLDrawable* drawable, const float* centre, float radius,
               const float* linear, float falloff) noexcept;
std::shared_ptr<const WorldFrame> endWorld() noexcept;
void cancelWorld() noexcept;
void stopLampDiagnostics() noexcept;
}
