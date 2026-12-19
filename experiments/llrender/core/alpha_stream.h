// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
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

// Display-local observations, never a lifetime claim on an image or a
// certificate of transparency. Subimage and media updates can reuse names.
struct Texture
{
    Id asset{};
    Map role{};
    Word name{}, width{}, height{}, format{}, address{}, filter{};
    std::int32_t discard{-1};
    bool metadata{}, mipmaps{};
    bool operator==(const Texture&) const = default;
};

struct State
{
    Id material{}, revision{}, avatar{}, skin{};
    Word vertices{}, indices{}, attributes{}, indexBytes{}, shaderMask{}, poseFrame{};
    Word blendSource{}, blendDestination{}, alphaMode{};
    float gloss{}, environment{}, cutoff{};
    std::array<float, 3> specular{};
    std::array<float, 16> model{}, uv{};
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
    Word missing{}, unverified{}, runs{}, commands{};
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
                !std::ranges::equal(frame.maps(frame.draws[index]), textures))
            {
                cancel();
                return;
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
            // A palette hash doesn't prove equal poses. Keep rigged calls
            // separate until the palette itself has a pinned revision.
            if (!i || s.rigged || frame.draws[i-1].draw.state != s ||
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
