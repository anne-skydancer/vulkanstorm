// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class LLDrawable;
namespace render_extract
{
// Classification at the point where a main-view light takes a submission path.
// Counts are before any backend truncation. No GPU state is queried.
enum class Path { Cluster, PointBox, PointScreen, SpotBox, SpotScreen, Count };
bool beginLights(const float* view, int width, int height, bool pool) noexcept;
void candidate(Path path, const LLDrawable* light, const float* center, float radius, const float* color) noexcept;
void shadowSlot(unsigned index, const LLDrawable* current, const LLDrawable* target, float weight) noexcept;
void tile(bool point, unsigned lamp, unsigned face, unsigned x, unsigned y, unsigned size,
          unsigned drawn, unsigned layer, float fov, float width, float height) noexcept;
void endLights() noexcept;
}
