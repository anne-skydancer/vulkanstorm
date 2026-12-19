// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llownshadowbudget.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// The back end supplies current caster coverage, not screen samples. Each
// request represents one lamp. All its resident affected faces are a unit.
// Only this display's completed unit or the immutable base may reach lighting.
namespace llshadowadmission
{
using Word = std::uint32_t;
struct Group
{
    Word lamp = 0;
    Word requested = 0;  // bit per face, including guard intersections
    Word previous = 0;   // live overlay from the previous publication
    Word submitted = 0;  // set only after every requested draw succeeded
    Word casters = 0;
    float score = 0;
    float prediction = 0;
    bool valid = true;
    bool resident = false;  // taken before a same-frame rebuild can clear previous
    bool receiver = false;  // actual beam and range reach the padded self bounds
};

struct Stats
{
    Word lamps=0, faces=0, selected=0, fallback=0, restored=0, draws=0, stale=0;
    Word groups=0, invalid=0, rollbacks=0, byTime=0, byCount=0, churn=0;
    float cpuMs=0;
};

inline Word count(Word mask)
{
    Word n=0;
    while (mask) { mask &= mask-1; ++n; }
    return n;
}

// Upper estimate, independent of the viewing direction and surface normal.
// range is already the deferred light volume radius (1.5 times authored).
inline float energy(float peak, float range, float distance, float falloff)
{
    if (!(peak>0 && range>0 && distance>=0 && distance<range) ||
        !std::isfinite(peak) || !std::isfinite(range) || !std::isfinite(falloff)) return 0;
    const float attenuation = (1.f-distance/range)/(1.f+std::max(0.f,falloff));
    return peak*2.f*attenuation*attenuation;
}

inline float priority(const Group& g)
{
    const float score = std::isfinite(g.score) ? std::max(g.score,0.f) : 0.f;
    return score*((g.resident || g.previous) ? 1.2f : 1.f);
}

struct Budget
{
    Word faces = llprojectorpool::kOwnAvatarMaxTiles;
    float ms = llprojectorpool::kOwnAvatarCapMs;
    // The full face budget applies to a solo walk. Put an independent
    // ceiling on the amplification of draw work in a crowded scene.
    Word casterDraws = 6*24; // one fully populated point-light cube must fit
    // Exhaustive runs still enforce validity and atomic rollback.
    bool complete = false;
};

// One rendering decision for the fixed pass, the avatar pass and body
// dispatch. Recording controls must never affect shadow coverage.
struct Policy
{
    bool currentPose;

    constexpr std::size_t casterCount(std::size_t total, std::size_t legacyLimit) const noexcept
    {
        return currentPose ? total : std::min(total,legacyLimit);
    }

    constexpr Budget budget() const noexcept
    {
        Budget b;
        b.complete=currentPose;
        return b;
    }
};

constexpr Policy policy(float glVersion) noexcept
{
    return {glVersion>=4.59f};
}

// Back ends must call synchronously on one submission thread. A draw can
// fail after writing. Restore the entire attempted group in that case.
// Cleanup is unconditional, including zero budget and departed casters.
// Time is a soft deadline checked between indivisible lamps. Never leave a
// partially published cube to satisfy an elapsed-time check.
template<class Clock, class Draw, class Restore>
Stats execute(std::vector<Group>& work, Budget limit, Clock elapsed, Draw draw, Restore restore)
{
    Stats stats;
    std::sort(work.begin(),work.end(),[](const Group& a,const Group& b) {
        if (a.receiver!=b.receiver) return a.receiver;
        const float x=priority(a),y=priority(b);
        return x==y ? a.lamp<b.lamp : x>y;
    });
    Word attempted=0;
    for (auto& g:work)
    {
        g.submitted=0;
        Word cleanup=g.previous;
        const Word n=count(g.requested);
        if (n)
        {
            ++stats.lamps;
            stats.faces+=n;
            const float used=elapsed();
            if (!g.valid || (!limit.complete && (!std::isfinite(g.prediction) || g.prediction<0)))
                stats.invalid+=n;
            else if (!limit.complete && (n>limit.faces-attempted || g.casters>limit.casterDraws-stats.draws))
                stats.byCount+=n;
            else if (!limit.complete && (!(used<limit.ms) || (attempted && used+g.prediction>limit.ms)))
                stats.byTime+=n;
            else
            {
                attempted+=n;
                stats.draws+=g.casters;
                if (draw(g))
                {
                    g.submitted=g.requested;
                    stats.selected+=n;
                    ++stats.groups;
                }
                else
                {
                    ++stats.rollbacks;
                    // Even the last failed face may contain partial writes.
                    cleanup|=g.requested;
                }
            }
        }
        const Word retire=cleanup&~g.submitted;
        if (retire)
        {
            restore(g,retire);
            stats.restored+=count(retire);
        }
        stats.churn+=count(g.previous^g.submitted);
    }
    stats.fallback=stats.faces-stats.selected;
    stats.cpuMs=elapsed();
    return stats;
}
} // namespace llshadowadmission
