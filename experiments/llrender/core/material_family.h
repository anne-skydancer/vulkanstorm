// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
#include <stdexcept>

namespace render::material
{
enum class Alpha : unsigned { opaque, blend, mask, emissive };
struct Program
{
    unsigned index;
    Alpha alpha;
    bool specular, normal, rigged;
    constexpr bool ordered() const { return alpha == Alpha::blend; }
    constexpr bool masked() const { return alpha == Alpha::mask; }
    // The oracle requests HAS_ALPHA_MASK for three modes but clips only one.
    constexpr bool alphaFeature() const { return alpha != Alpha::opaque; }
};

constexpr Program decode(unsigned index)
{
    if (index >= 32) throw std::invalid_argument("material index");
    return {index, Alpha(index & 3), bool(index & 4), bool(index & 8), bool(index & 16)};
}

constexpr Program select(Alpha stored, bool alphaPass, bool specular, bool normal, bool rigged,
                         std::optional<Alpha> overrideMode = {})
{
    auto mode = overrideMode.value_or(stored);
    if (unsigned(mode) > 3) throw std::invalid_argument("material alpha");
    if (!overrideMode && !alphaPass && mode == Alpha::blend) mode = Alpha::opaque;
    return decode(unsigned(mode) | (specular ? 4 : 0) | (normal ? 8 : 0) | (rigged ? 16 : 0));
}
}
