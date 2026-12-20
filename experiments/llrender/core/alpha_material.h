// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>

namespace render::alpha_material
{
enum class Family : std::uint8_t { unset, basic, material, pbr };

// Exact draw values, independent of asset identity and shader locations.
// The glTF base factor already lives in the vertex stream. Each transform
// contains both vec4s, including its offset in the second vector.
struct Packet
{
    using Transform = std::array<float, 8>;
    Family family{};
    std::array<float, 4> specular{};
    float environment{}, brightness{};
    float minimumAlpha{}, roughness{}, metallic{};
    std::array<float, 3> emissive{};
    std::array<Transform, 4> transforms{}; // base, normal, packed ORM, emission

    bool complete() const noexcept { return family != Family::unset; }
    bool operator==(const Packet& other) const noexcept
    {
        return family == other.family && specular == other.specular &&
               environment == other.environment && brightness == other.brightness &&
               minimumAlpha == other.minimumAlpha && roughness == other.roughness &&
               metallic == other.metallic && emissive == other.emissive &&
               transforms == other.transforms;
    }
};
}
