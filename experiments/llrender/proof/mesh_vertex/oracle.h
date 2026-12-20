// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mesh_vertex
{
// Plain ABI only. Matrices occupy 16 floats in column order. All dimensions
// and texture parameters are per face. The positions in Vertex are unbound.
enum : uint32_t { RIGGED=1, PLANAR=2, ANIMATED=4, MATERIAL=8, PBR=16, ALPHA=32, SPECULAR=64 };
struct UV { float scale[2], offset[2], rotation; };
struct Face
{
    float position[16], normal[16], animation[16], scale[3], sun[3], moon[3], color[4], glow;
    UV transform[3];
    uint32_t flags, shiny, bump, width, height, discard, textureIndex;
};
struct Vertex
{
    float position[4], normal[4], tangent[4], weights[4], uv[3][2];
    uint32_t color, glow;
};
struct Prepared
{
    float normal[16], cosine[3], sine[3], rayS[3], rayT[3];
    uint32_t color, glow;
};
static_assert(sizeof(Face)==336 && sizeof(Vertex)==96 && sizeof(Prepared)==120);

extern "C" __declspec(dllexport) int oracle(const Face*, const Vertex*, uint32_t, const uint16_t*,
                                          uint32_t, uint16_t, Vertex*, uint16_t*, Prepared*);
extern "C" __declspec(dllexport) int bind_shape(const Face*, Vertex*, uint32_t);
extern "C" __declspec(dllexport) int bump_uv(const Face*, const Vertex*, uint32_t, float*);
extern "C" __declspec(dllexport) int sync_matrices(const float*, const float*, float*, float*);
}
