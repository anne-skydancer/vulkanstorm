// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "alpha_material.h"
#include "stochastic.h"
#include <algorithm>
#include <array>

namespace render::alpha_stream
{
using stochastic::Word;
using Id = std::uint64_t;
enum class Stage : Word { total, depth, accumulation, residual };
enum class Family : Word { basic, material, pbr };
enum class Map : Word { base, normal, packed, emissive };

struct View
{
    Id display{};
    Word width{}, height{}, samples{}, seedFrame{}, target{};
    bool underwater{};
};

// The request is invariant across all three passes. The unit, program and
// even whether a sampler exists belong to one pass. A GL name is borrowed
// only at submission. Statistics and run keys never pin image contents.
struct Request
{
    Id asset{};
    Map role{};
    Word name{}, width{}, height{}, format{}, address{}, filter{};
    std::int32_t discard{-1};
    bool metadata{}, mipmaps{};
    bool indexedGap{}; // Explicit face membership excludes this empty base slot.
    bool operator==(const Request&) const = default;
};

enum class Route : Word { unresolved, unused, direct, grey, nullImage, flat };

struct Binding
{
    Word unit{}, name{};
    Route route{};
    bool operator==(const Binding&) const = default;

    static Binding observed(Word unit, Word selected, Word bound, Word grey, Word nullImage, bool flat)
    {
        if (!bound) return {};
        if (selected)
            return bound == selected ? Binding{unit,bound,flat ? Route::flat : Route::direct} : Binding{};
        if (bound == grey) return {unit,bound,Route::grey};
        if (bound == nullImage) return {unit,bound,Route::nullImage};
        return {};
    }
};

struct Texture : Request
{
    std::array<Binding,3> bindings{};
    bool operator==(const Texture&) const = default;

    static bool gap(Word used, Word index, std::size_t slots) noexcept
    {
        return used && slots>1 && slots<=32 && index<slots &&
               (slots==32 || !(used>>slots)) && !(used & (1u<<index));
    }

    bool skipped(const Binding& b) const noexcept
    {
        return indexedGap && role==Map::base && !name && !asset && b.unit<32 &&
               b.route==Route::unused && !b.name;
    }

    // A real layer can disappear from an alpha-only program. When sampled
    // by multiple passes its effective image must agree, even on fallback.
    bool available() const noexcept
    {
        const auto& colour=bindings[2];
        if (indexedGap)
            return skipped(colour) && skipped(bindings[0]) && skipped(bindings[1]) &&
                   bindings[0].unit==colour.unit && bindings[1].unit==colour.unit;
        for (const auto& b:bindings)
        {
            if (b.route==Route::unresolved) return false;
            if (b.route==Route::unused) continue;
            if (!b.name || b.name!=colour.name || b.route!=colour.route) return false;
        }
        return role!=Map::base || (bindings[0].name && bindings[1].name && colour.name);
    }
};

struct State
{
    Id material{}, revision{}, avatar{}, skin{}, geometryRevision{};
    Word vertices{}, indices{}, attributes{}, indexBytes{}, shaderMask{}, poseFrame{};
    Word blendSource{}, blendDestination{}, alphaMode{};
    float gloss{}, environment{}, cutoff{};
    std::array<float, 3> specular{};
    std::array<float, 16> model{}, uv{};
    alpha_material::Packet values{};
    Family family{};
    bool rigged{}, particle{}, customBlend{}, twoSided{}, fullbright{}, glow{};
    bool transformed{}, animated{}, poseKnown{};
    bool operator==(const State&) const = default;
};

struct Draw
{
    State state;
    Word firstIndex{}, count{}, start{}, end{}, seed{}, rank{};
    bool operator==(const Draw&) const = default;
};

struct Row
{
    Draw draw;
    Word firstTexture{}, textureCount{};
    std::array<Word, 3> program{}; // residual uses slot zero only
};

struct Stats
{
    std::array<Word, 4> submitted{};
    Word rigged{}, particles{}, customBlend{}, glare{}, glow{}, animated{};
    Word missing{}, unverified{}, runs{}, commands{}, ready{}, fallback{}, blocked{};
    Id triangles{}, residualTriangles{};
    bool consistent{};
};

struct Frame
{
    View view;
    Stats stats;
    std::vector<Texture> textures;
    std::vector<Row> draws, residual;
    stochastic::Plan plan; // shared by all three ordinary passes only

    std::span<const Texture> maps(const Row& row) const noexcept
    {
        return std::span<const Texture>(textures).subspan(row.firstTexture, row.textureCount);
    }
};

// The first stage owns the input. Verify the two later stages in submission
// order without allocating a second or third copy. A mismatch suppresses
// publication of the *whole* plan. Residual effects never enter the compiler.
class Recorder
{
    Frame frame;
    std::vector<stochastic::Packet> packets;
    Word stage{};
    bool open{}, published{};

    static bool glare(const State& s)
    {
        return s.family == Family::pbr ||
               (s.family == Family::material && !s.fullbright &&
                !(s.gloss <= 0.f && s.environment <= 0.f));
    }
public:
    void begin(View view)
    {
        frame.view = view;
        frame.stats = {};
        frame.textures.clear();
        frame.draws.clear();
        frame.residual.clear();
        packets.clear();
        stage = 0;
        published = false;
        open = view.display && view.width && view.height && view.samples && view.target;
    }
    void cancel() noexcept { open = published = false; }
    bool active() const noexcept { return open; }

    void record(Stage phase, const Draw& d, Word program, std::span<const Texture> textures)
    {
        if (!open) return;
        const auto pass = Word(phase);
        const auto& s = d.state;
        const bool residual = phase == Stage::residual;
        constexpr auto limit = std::numeric_limits<Word>::max();
        if (pass < stage || pass > Word(Stage::residual) || !program ||
            residual != (s.particle || s.customBlend) || !s.vertices || !s.indices ||
            (s.indexBytes != 2 && s.indexBytes != 4) || d.start > d.end ||
            d.count > limit - d.firstIndex || frame.stats.submitted[pass] == limit ||
            textures.empty() || textures.size() > limit - frame.textures.size())
        {
            cancel();
            return;
        }
        stage = pass;
        const Word index = frame.stats.submitted[pass]++;
        if (phase != Stage::total && !residual)
        {
            if (index >= frame.draws.size() || frame.draws[index].draw != d ||
                frame.draws[index].textureCount != textures.size())
            {
                cancel();
                return;
            }
            const auto first=frame.draws[index].firstTexture;
            for (Word i=0;i<textures.size();++i)
            {
                auto& slot=frame.textures[first+i];
                if (static_cast<const Request&>(slot)!=static_cast<const Request&>(textures[i]))
                {
                    cancel();
                    return;
                }
                slot.bindings[pass]=textures[i].bindings[pass];
            }
            frame.draws[index].program[pass] = program;
            return;
        }

        auto& rows = residual ? frame.residual : frame.draws;
        rows.push_back({d, Word(frame.textures.size()), Word(textures.size()), {program}});
        frame.textures.insert(frame.textures.end(), textures.begin(), textures.end());
        auto& stats = frame.stats;
        if (residual)
        {
            stats.particles += s.particle;
            stats.customBlend += s.customBlend;
            stats.residualTriangles += d.count / 3;
            return;
        }
        stats.triangles += d.count / 3;
        stats.rigged += s.rigged;
        stats.glare += glare(s);
        stats.glow += s.glow;
        stats.animated += s.animated;
        stats.missing += std::ranges::any_of(textures, [](auto& t){ return !t.name; });
        stats.unverified += std::ranges::any_of(textures, [](auto& t){ return !t.metadata; });
    }

    Stats finish(bool completed)
    {
        auto& stats = frame.stats;
        const auto& counts = stats.submitted;
        const bool valid = open && completed && counts[0] == counts[1] && counts[1] == counts[2];
        cancel();
        stats.consistent = false;
        if (!valid) return stats;
        packets.reserve(frame.draws.size());
        Word state = 0;
        for (Word i = 0; i < counts[0]; ++i)
        {
            const auto& row = frame.draws[i];
            const auto& d = row.draw;
            const auto& s = d.state;
            bool ready=true, fallback=false;
            for (const auto& t:frame.maps(row))
            {
                ready &= t.available();
                const auto route=t.bindings[2].route;
                fallback |= route==Route::grey || route==Route::nullImage;
            }
            stats.ready+=ready;
            stats.fallback+=ready && fallback;
            stats.blocked+=!ready;
            // A palette hash doesn't prove equal poses. Keep rigged calls
            // separate until the palette itself has a pinned revision.
            if (!i || !ready || s.rigged || frame.draws[i-1].draw.state != s ||
                frame.draws[i-1].program != row.program ||
                !std::ranges::equal(frame.maps(frame.draws[i-1]), frame.maps(row)))
                state = i;
            // No viewer image path certifies every filtered mip, nor do we
            // have per-sample opaque bounds. Neither omission is permitted.
            stochastic::Visibility opacity{};
            opacity.ordinaryBlend = true;
            opacity.possibleGlare = glare(s);
            opacity.otherOutputs = s.glow;
            packets.push_back({d.firstIndex, d.count, i, d.rank, state, 0, {}, opacity});
        }
        frame.plan.compile(packets, frame.view.display);
        stats.commands = Word(frame.plan.commands.size());
        stats.runs = Word(frame.plan.runs.size());
        stats.consistent = published = stats.commands == counts[0];
        return stats;
    }
    const Frame* latest(Id display) const noexcept
    {
        return published && display == frame.view.display ? &frame : nullptr;
    }
};
} // namespace render::alpha_stream
