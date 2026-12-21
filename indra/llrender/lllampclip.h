// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <string>
#include <vector>

namespace lllampclip
{
// The projector still emits along local -Z after the view turns to a
// cube side. In cube_face_basis that direction is -right, +right,
// -up or +up. The front already has its own near clip. Points have none
// of these extra planes, including when their face index is nonzero.
using Plane = std::array<float,3>;
inline Plane side(unsigned face, float nearZ)
{
    switch (face)
    {
        case 1: return {-1.f, 0.f, -nearZ};
        case 2: return { 1.f, 0.f, -nearZ};
        case 3: return { 0.f,-1.f, -nearZ};
        case 4: return { 0.f, 1.f, -nearZ};
        default: return {};
    }
}

// Input positions have homogeneous w=1. Before the perspective divide,
// cancelling the projection scale recovers the original forward distance
// in metres, including the guard band. Keep clip.z and clip.w untouched.
inline Plane projected(const Plane& plane, float scaleX, float scaleY)
{
    return {plane[0]/scaleX, plane[1]/scaleY, plane[2]};
}

// A vertex-only entry point around the existing position producer. The
// fixed programs use a named uniform. Moving casters carry the plane after
// the four existing vec4s in their per-view upload, before packet routing.
inline bool wrap(std::vector<std::string>& parts, bool moving)
{
    const std::string entry = "void main()";
    bool found = false;
    for (auto& part : parts)
    {
        const auto pos = part.find(entry);
        if (pos == std::string::npos) continue;
        if (found || part.find(entry, pos + entry.size()) != std::string::npos) return false;
        found = true;
        part.replace(pos, entry.size(), "void projectLampCaster()");
    }
    if (!found) return false;
    parts.emplace_back(moving ?
        "\nlayout(std140, binding=0) uniform LampClip { layout(offset=64) vec3 lampLens; };\n" :
        "\nuniform vec3 lampLens;\n");
    parts.emplace_back(R"(
void main()
{
    projectLampCaster();
    gl_ClipDistance[0] = dot(lampLens.xy, gl_Position.xy) + lampLens.z;
}
)");
    return true;
}
}
