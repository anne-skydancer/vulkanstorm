// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <chrono>
#include <cstdint>

namespace render_extract::m5
{
// Wall time, including driver or scheduler waits. Charge a nested interval
// only to its innermost scope. All state belongs to this doFrame invocation.
enum class Phase : unsigned
{
    other, events, idle, display, snapshot, background, textureThreads, mesh, limiter,
    acquire, geometry, cull, images, shadows, opaque, extract, lighting, localLights,
    alphaTotal, alphaDepth, alphaAccum, alphaComposite, measure, post, ui, swap,
    present, arena, platformSwap, paletteWait, occlusionWait, clusterWait, sculptRead,
    network, objects, cleanup, movement, lod, visibility, admission, drawableBuild,
    priorityBuild, meshNotify, glUpdate, textureCreate, downscale, visibleBuild, count
};
using StallTick=std::int64_t;
inline StallTick stallNow() noexcept
{
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

struct StallSample
{
    static constexpr auto size=static_cast<unsigned>(Phase::count);
    std::array<StallTick,size> elapsed{};
    std::array<unsigned,size> calls{};
    StallTick start{}, previous{}, gap{};
    Phase current=Phase::other;
    std::uint64_t display{}, backlog{}, draws{}, indices{}, lights{};
    std::uint64_t packets{}, candidates{}, roots{}, pastThrottle{}, partitions{}, drawables{}, groups{};
    std::uint64_t budgetUs{}, networkLimited{}, newObjects{};
    std::uint64_t loadedMeshes{}, glUpdates{}, textureQueue{}, texturePops{}, downQueue{}, downPops{};
    bool world{}, focus{}, presented{};

    Phase change(Phase next, StallTick now) noexcept
    {
        const auto old=current;
        elapsed[static_cast<unsigned>(old)]+=now-previous;
        current=next;
        previous=now;
        return old;
    }
    Phase enter(Phase next, StallTick now) noexcept
    {
        ++calls[static_cast<unsigned>(next)];
        return change(next,now);
    }
    StallTick wall() const noexcept { return previous-start; }
    bool slow() const noexcept { return wall()>=100000000 || gap>=100000000; }
    bool severe() const noexcept { return wall()>=1000000000 || gap>=1000000000; }
};

// Keep every long pause, even consecutive ones. Limit shorter episodes
// to one trigger per second. Counts and maxima still include all frames.
struct StallCounts
{
    std::uint64_t frames{}, slow{}, severe{}, triggers{};
    StallTick last{}, maxWall{}, maxGap{};
    bool record(const StallSample& s) noexcept
    {
        ++frames;
        if (s.wall()>maxWall) maxWall=s.wall();
        if (s.gap>maxGap) maxGap=s.gap;
        if (!s.slow()) return false;
        ++slow;
        if (s.severe()) ++severe;
        else if (triggers && s.previous-last<1000000000) return false;
        ++triggers;
        last=s.previous;
        return true;
    }
};

inline thread_local StallSample* currentFrame=nullptr;

class StallScope final
{
    StallSample* const frame=currentFrame;
    Phase saved{};
public:
    explicit StallScope(Phase phase) noexcept
    {
        if (frame) saved=frame->enter(phase,stallNow());
    }
    StallScope(const StallScope&)=delete;
    StallScope& operator=(const StallScope&)=delete;
    ~StallScope() { if (frame) frame->change(saved,stallNow()); }
};

class StallFrame final
{
    StallSample sample;
    std::uint64_t threadStart{};
public:
    StallFrame(bool world,bool focus) noexcept;
    StallFrame(const StallFrame&)=delete;
    StallFrame& operator=(const StallFrame&)=delete;
    ~StallFrame();
};
}
