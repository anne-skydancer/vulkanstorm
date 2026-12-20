// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <type_traits>

// Byte contract for stored.slang. Matrix columns are explicit vec4s.
// All IDs belong to a submission. No mutable GPU address is an asset ID.
namespace render::mesh_records
{
struct alignas(16) V { float x, y, z, w; };
struct alignas(16) U { std::uint32_t x, y, z, w; };
struct Placement
{
    V model[4], direction[3], previous[4], scale;
    U refs; // mesh row, look row, camera row, reserved
};
struct Look
{
    V animation[4], cosineMask, sineBump, transform[3];
    U packed; // RGBA8 tint, RGBA8 glow, flags, material slot
    U extra;  // start of private bump coordinates in float2 units, reserved
};
struct View
{
    V view[4], projection[4], combined[4], light[4], lightProjection[4], lightCombined[4];
    V direction[3];
};
struct Mesh { U range; }; // first vertex, vertex count, first index, index count
struct Shading { V normal, tangent, uv; };
struct Original { V position, normal; }; // planar basis for bind-shaped meshes

static_assert(sizeof(V)==16 && sizeof(U)==16);
static_assert(std::is_standard_layout_v<Placement> && sizeof(Placement)==208 &&
    offsetof(Placement,model)==0 && offsetof(Placement,direction)==64 &&
    offsetof(Placement,previous)==112 && offsetof(Placement,scale)==176 &&
    offsetof(Placement,refs)==192);
static_assert(std::is_standard_layout_v<Look> && sizeof(Look)==176 &&
    offsetof(Look,animation)==0 && offsetof(Look,cosineMask)==64 &&
    offsetof(Look,sineBump)==80 && offsetof(Look,transform)==96 &&
    offsetof(Look,packed)==144 && offsetof(Look,extra)==160);
static_assert(sizeof(View)==432 && offsetof(View,projection)==64 && offsetof(View,combined)==128 &&
    offsetof(View,light)==192 && offsetof(View,lightProjection)==256 &&
    offsetof(View,lightCombined)==320 && offsetof(View,direction)==384);
static_assert(sizeof(Mesh)==16 && sizeof(Shading)==48 && sizeof(Original)==32);
static_assert(offsetof(Shading,tangent)==16 && offsetof(Shading,uv)==32 && offsetof(Original,normal)==16);
inline constexpr std::uint32_t instanceThreshold = 256;
}
