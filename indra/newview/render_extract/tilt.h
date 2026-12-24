// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.h"
#include "lighting.h"
#include <ostream>

namespace render_extract
{
// High cadence observation separate from the expensive world census.
// Each cascade is captured exactly where it is used, including deliberate reuse.
struct Cascade
{
    Word status = 0; // 0 unobserved, 1 rendered, 2 reused
    std::array<float, 16> view{}, projection{}; // column major
};

// Diagnostic fingerprints, never cache keys. The commutative sums distinguish
// a reordered list from a changed set of lamps or changed lamp parameters.
struct Selection
{
    Word count = 0, order = 0, members = 0, parameters = 0;
    static Word mix(Word h, Word v) { return (h ^ v) * 16777619u; }
    static Word scramble(Word x)
    {
        x = (x ^ (x >> 16)) * 0x7feb352du;
        x = (x ^ (x >> 15)) * 0x846ca68bu;
        return x ^ (x >> 16);
    }
    void add(Word id, const float* center, float radius, const float* color)
    {
        ++count;
        order = mix(order, id);
        const auto key = mix(2166136261u, id);
        members += scramble(key);
        auto value = mix(key, std::bit_cast<Word>(radius));
        for (int i = 0; i < 3; ++i)
        {
            value = mix(value, std::bit_cast<Word>(center[i]));
            value = mix(value, std::bit_cast<Word>(color[i]));
        }
        parameters += scramble(value);
    }
};

struct Tiles
{
    Word count = 0, placement = 0, revisions = 0;
    void add(Word lamp, Word face, Word x, Word y, Word size, Word drawn, Word layer)
    {
        ++count;
        const Word key = Selection::mix(Selection::mix(2166136261u, lamp), face);
        placement += Selection::scramble(Selection::mix(Selection::mix(Selection::mix(key, x), y), size));
        revisions += Selection::scramble(Selection::mix(Selection::mix(key, drawn), layer));
    }
};

struct TiltFrame
{
    double utcMs = 0, steadyMs = 0;
    std::array<double, 3> origin{};
    Word sample = 0, shadowMethod = 0;
    int shadowDetail = 0;
    Word alpha = 0; // observed, requested stochastic, supported, attempted, drew
    Real3 eye{}, at{}, up{};
    float fov = 0, aspect = 0, nearPlane = 0, farPlane = 0;
    Real3 lightDir{};
    std::array<float, 5> splits{};
    std::array<Cascade, 4> cascades{};
    double doneMs = 0;
    std::array<float, 16> modelview{}, eyeProjection{};
    Word width = 0, height = 0, localMode = 0; // 0 unobserved, 1 no shadows for lamps, 2 slots, 3 pool
    std::array<Word, 2> selected{}, target{};
    std::array<float, 2> weight{};
    std::array<Selection, static_cast<size_t>(Path::Count)> routes{};
    Tiles spotTiles, pointTiles;

    void route(bool requested, bool supported, bool attempted, bool drew)
    {
        alpha = 1u | (Word(requested)<<1) | (Word(supported)<<2) | (Word(attempted)<<3) | (Word(drew)<<4);
    }

    void fit(unsigned index, const float* direction, const float* distances,
             const float* viewMatrix, const float* projection, bool reused)
    {
        if (index >= cascades.size()) return;
        std::copy_n(direction, lightDir.size(), lightDir.begin());
        std::copy_n(distances, splits.size(), splits.begin());
        auto& c = cascades[index];
        c.status = reused ? 2 : 1;
        std::copy_n(viewMatrix, c.view.size(), c.view.begin());
        std::copy_n(projection, c.projection.size(), c.projection.begin());
    }

    void emit(Encoder& e) const
    {
        e.fields(utcMs, steadyMs, origin, sample, shadowMethod, shadowDetail, alpha,
                 eye, at, up, fov, aspect, nearPlane, farPlane, lightDir, splits);
        for (const auto& c : cascades) e.fields(c.status, c.view, c.projection);
        e.fields(doneMs, modelview, eyeProjection, width, height, localMode, selected, target, weight);
        for (const auto& r : routes) e.fields(r.count, r.order, r.members, r.parameters);
        for (const auto& t : {spotTiles, pointTiles}) e.fields(t.count, t.placement, t.revisions);
    }
};

inline constexpr Word maxTiltFrames = 32768;

// Optional binary companion to the fixed-size trace. Keep the submitted face
// set even when the avatar leaves the screen. Never resolve a lamp to a UUID.
struct LightLayouts
{
    Encoder header, faces;
    void add(bool point, Word lamp, Word face, Word size, float fov, float width, float height)
    {
        faces.fields(lamp, face | (point ? 8u : 0u), size, point ? 0.f : fov, point ? 1.f : width/height);
    }

    void flush(std::ostream& out, Word display, const TiltFrame& frame)
    {
        header.bytes.clear();
        if (display == 1) header.fields(0x544c314du, 1u); // M1LT
        header.fields(display, frame.utcMs, frame.steadyMs, frame.doneMs, frame.spotTiles.count, frame.pointTiles.count);
        out.write(reinterpret_cast<const char*>(header.bytes.data()), std::streamsize(header.bytes.size()));
        if (!faces.bytes.empty())
            out.write(reinterpret_cast<const char*>(faces.bytes.data()), std::streamsize(faces.bytes.size()));
        faces.bytes.clear();
        if (!(display % 32)) out.flush();
    }
};

inline void tiltHeader(Encoder& e, size_t count)
{
    if (count > maxTiltFrames) throw std::length_error("too many tilt frames");
    e.fields(0x5456314du, 1u); // M1VT
    e.count(count);
}
}
