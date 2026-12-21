// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>

namespace llgeometry::pose
{
inline constexpr char helper[] = "avatar/objectSkinV.glsl#ring";
inline constexpr unsigned binding = 7;

// Adapt only the four indexed matrix reads in the viewer's object skin
// helper. Keep its exact weights, arithmetic, clamps and AMD static uses.
// If the input contract changes, decline the optional helper.
inline bool adapt(std::vector<std::string>& lines)
{
    unsigned reads[4]{};
    bool declared = false, fetched = false;
    for (auto& line : lines)
    {
        if (line.find("uniform mat3x4 matrixPalette[MAX_JOINTS_PER_MESH_OBJECT];") != std::string::npos)
        {
            if (declared) return false;
            declared = true;
            line += "\nlayout(std430, binding = " + std::to_string(binding) + R"() readonly buffer DisplayPalettes
{
    mat3x4 poseJoints[];
};
uniform int displayPose = 0;
mat3x4 poseJoint(int i)
{
    if (displayPose == 0) return matrixPalette[i];
    return poseJoints[(displayPose >> 8) + min(i, (displayPose & 255) - 1)];
}
)";
            continue;
        }
        if (line.find("int i4 = int(index.w);") != std::string::npos)
        {
            if (!declared || fetched) return false;
            fetched = true;
            // Fetch each joint once before the weighted expression. Repeating
            // the storage/uniform selection inside it changed rounding on GL.
            line += R"(
    mat3x4 joint1 = poseJoint(i1);
    mat3x4 joint2 = poseJoint(i2);
    mat3x4 joint3 = poseJoint(i3);
    mat3x4 joint4 = poseJoint(i4);
)";
            continue;
        }
        std::size_t pos = 0;
        while ((pos = line.find("matrixPalette[", pos)) != std::string::npos)
        {
            const auto arg = pos + sizeof("matrixPalette[") - 1;
            constexpr char last[] = "MAX_JOINTS_PER_MESH_OBJECT-1]";
            if (line.compare(arg, 2, "0]") == 0 || line.compare(arg, sizeof(last) - 1, last) == 0)
            {
                pos = arg;
                continue;
            }
            if (!fetched || arg + 2 >= line.size() || line[arg] != 'i' ||
                line[arg + 1] < '1' || line[arg + 1] > '4' || line[arg + 2] != ']') return false;
            ++reads[line[arg + 1] - '1'];
            line.replace(pos, arg + 3 - pos, "joint" + line.substr(arg + 1, 1));
        }
    }
    for (unsigned count : reads) if (count != 4) return false;
    return declared;
}
}
