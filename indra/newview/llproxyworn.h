// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace llproxy
{
using UV = std::array<float, 2>;

// An affine map from the source mesh UV. Keep the untransformed coordinates
// with the fit so changes in material or animation never trigger a refit.
struct WornSurface
{
    std::uint32_t texture = 0;
    float cutoff = 0.f;
    float xx = 1.f, xy = 0.f, x0 = 0.f;
    float yx = 0.f, yy = 1.f, y0 = 0.f;

    UV transform(UV uv) const
    {
        return {xx*uv[0]+xy*uv[1]+x0, yx*uv[0]+yy*uv[1]+y0};
    }

    void legacy(float sx, float sy, float angle, float dx, float dy)
    {
        const float c = std::cos(angle), s = std::sin(angle);
        xx = sx*c; xy = sx*s; x0 = dx+.5f-.5f*(xx+xy);
        yx = -sy*s; yy = sy*c; y0 = dy+.5f-.5f*(yx+yy);
    }

    // textureUtilV applies the animation first, flips V around the KHR
    // transform, and scales before rotating. Compose it once per face.
    void khr(float sx, float sy, float angle, float dx, float dy)
    {
        const float c = std::cos(angle), s = std::sin(angle);
        const auto m = *this;
        xx = c*sx*m.xx-s*sy*m.yx;
        xy = c*sx*m.xy-s*sy*m.yy;
        x0 = c*sx*m.x0+s*sy*(1-m.y0)+dx;
        yx = s*sx*m.xx+c*sy*m.yx;
        yy = s*sx*m.xy+c*sy*m.yy;
        y0 = s*sx*m.x0-c*sy*(1-m.y0)+1-dy;
    }
};

// One contiguous run per set of texture bindings. Each vertex belongs to
// exactly one fitted face. Slot zero leaves its triangle solid.
struct WornStream
{
    static constexpr unsigned slots = 11;
    struct Batch
    {
        std::size_t first = 0;
        std::array<std::uint32_t,slots> textures{};
        unsigned used = 0;
    };
    using Vertex = std::array<float,4>;
    std::vector<Vertex> vertices;
    std::vector<Batch> batches;

    void begin()
    {
        vertices.clear();
        batches.clear();
    }

    // Material selection happens only after a fit succeeds. Missing UVs
    // leave the entire face solid, including triangles sharing vertices.
    template<class Read>
    void append(std::size_t base, std::size_t count, std::size_t firstIndex,
                const WornSurface& surface, Read uv)
    {
        if (!surface.texture || !count || !(surface.cutoff>0.f && surface.cutoff<=1.f)) return;
        const auto previous = vertices.size();
        vertices.resize(base+count);
        for (std::size_t i=0; i<count; ++i)
        {
            const UV p = surface.transform(uv(i));
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
            {
                vertices.resize(previous);
                return;
            }
            vertices[base+i] = {p[0],p[1],surface.cutoff,0.f};
        }
        if (batches.empty()) batches.emplace_back();
        auto* batch = &batches.back();
        unsigned slot = 0;
        while (slot<batch->used && batch->textures[slot]!=surface.texture) ++slot;
        if (slot==slots)
        {
            batch = &batches.emplace_back();
            batch->first = firstIndex;
            slot = 0;
        }
        if (slot==batch->used) batch->textures[batch->used++] = surface.texture;
        for (std::size_t i=0; i<count; ++i) vertices[base+i][3] = float(slot+1);
    }
};
}
