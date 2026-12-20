// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../core/alpha_stream.h"
#include "../core/light_work.h"

namespace render::input_diagnostics
{
// First failing predicate, in the same order as the display collector.
// These are observations, never a count of distinct lamps.
enum class LampIssue : unsigned
{
    valid, object, path, input, falloff, colour, parameters, angle, scale,
    apex, axes, scalars, depth, slope, margin, length, orthogonality, other, count
};
inline constexpr const char* lampNames[]={
    "accepted","object","path","input","falloff","colour","parameters","angle","scale",
    "apex","axes","scalars","depth","slope","margin","length","orthogonality","other"
};
static_assert(std::size(lampNames)==unsigned(LampIssue::count));

inline LampIssue projectionIssue(light_work::ProjectionIssue issue) noexcept
{
    using P=light_work::ProjectionIssue;
    switch (issue)
    {
        case P::valid:         return LampIssue::valid;
        case P::apex:          return LampIssue::apex;
        case P::axes:          return LampIssue::axes;
        case P::scalars:       return LampIssue::scalars;
        case P::depth:         return LampIssue::depth;
        case P::slope:         return LampIssue::slope;
        case P::margin:        return LampIssue::margin;
        case P::length:        return LampIssue::length;
        case P::orthogonality: return LampIssue::orthogonality;
    }
    return LampIssue::other;
}

inline LampIssue projectorIssue(const scene::Vec3& params,const scene::Vec3& scale) noexcept
{
    for (float x:params) if (!scene::finite(x)) return LampIssue::parameters;
    for (float x:scale) if (!scene::finite(x)) return LampIssue::scale;
    if (!(params[0]>0 && params[0]<3.1f)) return LampIssue::angle;
    for (float x:scale) if (!(x>0)) return LampIssue::scale;
    return LampIssue::valid;
}

using Count=std::uint64_t;
struct Lamps
{
    std::array<Count,std::size(lampNames)> byIssue{};
    Count frames{}, affected{}, rejected{}, rejectedSpots{}, rejectedPoints{};
    void observe(LampIssue issue,bool projector) noexcept
    {
        ++byIssue[unsigned(issue)];
        if (issue==LampIssue::valid) return;
        ++rejected;
        if (issue==LampIssue::path) return;
        ++(projector ? rejectedSpots : rejectedPoints);
    }
    void publish(const Lamps& frame) noexcept
    {
        ++frames;
        affected+=frame.rejected!=0;
        rejected+=frame.rejected;
        rejectedSpots+=frame.rejectedSpots;
        rejectedPoints+=frame.rejectedPoints;
        for (unsigned i=0;i<byIssue.size();++i) byIssue[i]+=frame.byIssue[i];
    }
};

// Assess a complete stochastic sequence, including the shaded accumulation
// pass. The per-command precedence keeps the original missing count exactly
// additive, even when one draw contains several differently classified slots.
enum class Missing { none, unused, uncertain, required };
struct Textures
{
    Count frames{}, commands{}, missing{}, required{}, uncertain{}, unused{};
    Count absent{}, unnamed{}, disabled{}, indexed{}, normalChoice{}, unknown{};
    Count base{}, normal{}, packed{}, emissive{};

    Missing classify(const alpha_stream::State& state,alpha_stream::Map role,
                     bool multi,bool uncertainProgram,bool uncertainNormal,bool hasObject) noexcept
    {
        using alpha_stream::Family;
        using alpha_stream::Map;
        if (uncertainProgram || (state.family==Family::material && state.shaderMask>=16))
        {
            ++unknown;
            return Missing::uncertain;
        }
        // A sparse list does not establish which units the vertices address.
        if (role==Map::base && multi)
        {
            ++indexed;
            return Missing::uncertain;
        }
        if (state.family==Family::pbr && role==Map::normal && uncertainNormal)
        {
            // The producer may have bound a flat normal based on discard.
            ++normalChoice;
            return Missing::uncertain;
        }
        // LLViewerShaderMgr sets HAS_NORMAL_MAP and HAS_SPECULAR_MAP from
        // these bits. Alpha-only shortcuts do not remove accumulation reads.
        if (state.family==Family::material &&
            ((role==Map::normal && !(state.shaderMask&8u)) ||
             (role==Map::packed && !(state.shaderMask&4u))))
        {
            ++disabled;
            return Missing::unused;
        }
        // A texture object without a published name might still be loading.
        // Never deduce worker state from this display-side observation.
        ++(hasObject ? unnamed : absent);
        switch (role)
        {
            case Map::base:     ++base; break;
            case Map::normal:   ++normal; break;
            case Map::packed:   ++packed; break;
            case Map::emissive: ++emissive; break;
        }
        return Missing::required;
    }
    void command(Missing worst) noexcept
    {
        ++commands;
        missing+=worst!=Missing::none;
        required+=worst==Missing::required;
        uncertain+=worst==Missing::uncertain;
        unused+=worst==Missing::unused;
    }
    void publish(const Textures& frame) noexcept
    {
        ++frames;
        commands+=frame.commands;
        missing+=frame.missing;
        required+=frame.required;
        uncertain+=frame.uncertain;
        unused+=frame.unused;
        absent+=frame.absent;
        unnamed+=frame.unnamed;
        disabled+=frame.disabled;
        indexed+=frame.indexed;
        normalChoice+=frame.normalChoice;
        unknown+=frame.unknown;
        base+=frame.base;
        normal+=frame.normal;
        packed+=frame.packed;
        emissive+=frame.emissive;
    }
};
}
