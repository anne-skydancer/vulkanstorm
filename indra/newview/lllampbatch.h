// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "v3math.h"
#include <array>
#include <cstddef>
#include <cstdint>

class LLViewerTexture;

namespace llproxy
{
struct View
{
    LLVector3 origin,right,up,front;
    float nearZ,farZ,tanX,tanY;
    std::array<float,3> lens{}; // Extra projector plane in this logical face's view.
};
}

namespace lllamp
{
constexpr unsigned width = 8;
constexpr unsigned layers = 6;

// One contiguous uniform array for both stages. The matrix columns match the
// scalar GL_FALSE uploads. Only the entries in the draw are transferred.
// See scripts/shaders/lamp_packets.py for the corresponding shader accesses.
struct Data
{
    std::array<float,4> center;       // 0, agent or eye position and radius
    std::array<float,4> colour;       // 1, linear RGB and falloff
    float fan, shadow, emitter, farZ;  // 2, shadow is zero until a tile is valid
    float matrix[16];                 // 3..6, eye to fixed lamp
    std::array<float,4> tile, grid;   // 7..8
    float origin[3], route;           // 9, three bits per posed face
    float cells[16 * 4];              // 10..25, fixed tiles or point pages
    float bounds[6 * 4];              // 26..31, zero for an absent posed face
    float projection[16];             // 32..35, eye to projector image
    std::array<float,4> plane;        // 36, plane origin and near clip
    std::array<float,4> normal;       // 37, plane normal and focus
    std::array<float,4> aperture;     // 38, origin and range
    std::array<float,4> image;        // 39, lod, ambiance, ambient lod
    float tint[16];                   // 40..43, zero for opaque-only faces
};
constexpr unsigned stride = 44;
static_assert(sizeof(Data) == stride * 4 * sizeof(float));
static_assert(offsetof(Data, matrix) == 3 * 16);
static_assert(offsetof(Data, cells) == 10 * 16);
static_assert(offsetof(Data, bounds) == 26 * 16);
static_assert(offsetof(Data, projection) == 32 * 16);
static_assert(offsetof(Data, tint) == 40 * 16);

struct Casters
{
    llproxy::View views[layers];
    unsigned mask;
};

struct Light
{
    Data& data;
    Casters& casters;
};

// The same eight corner indices as the viewer's original box occlusion
// fan, packed into an exactly representable 24-bit integer. Different
// octants can share a draw without sorting the lights or changing winding.
inline float packFan(const std::uint16_t* indices)
{
    std::uint32_t fan = 0;
    for (unsigned i = 0; i < 8; ++i)
        fan |= std::uint32_t(indices[i]) << (3 * i);
    return float(fan);
}

struct Packet
{
    Data data[width];
    Casters casters[width];
    unsigned count = 0;
    LLViewerTexture* image = nullptr; // held by its lamp until this pass ends

    template<typename Draw>
    void flush(Draw&& draw)
    {
        if (count) draw(*this);
        count = 0;
        image = nullptr;
    }

    // A draw binds one projected image for its whole, ordered prefix.
    // A capacity or cookie split never drops the next light.
    template<typename Draw>
    Light append(LLViewerTexture* cookie, Draw&& draw)
    {
        if (count == width || cookie != image) flush(draw);
        image = cookie;
        const unsigned slot = count++;
        data[slot] = {};
        casters[slot].mask = 0;
        return {data[slot], casters[slot]};
    }
};
}
