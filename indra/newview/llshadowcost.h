// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"
#include <array>
#include <sstream>

namespace llshadowcost
{
using llprojectorpool::Cause;
using llprojectorpool::DirtySource;
enum Stage : unsigned { Budget, Burst, Cube, Base, Pose, Stages };
enum Kind : unsigned { Point, Wide, Narrow, Kinds };

struct Totals
{
    uint64_t frames=0, boxes=0, global=0, hits=0, repeats=0, failed=0, timed=0, missed=0;
    uint64_t active=0, retained=0, promoted=0, under=0, extra=0, stale=0, fallback=0;
    std::array<uint64_t,Stages> calls{}, gpuNs{};
    std::array<uint64_t,Kinds> fixed{}, poses{}, base{};
    std::array<uint64_t,llprojectorpool::kCauseCount> causes{};
    std::array<uint64_t,size_t(DirtySource::Count)> sources{};
    std::array<double,Stages> cpuMs{};

    void draw(Stage stage, Kind kind, Cause cause, DirtySource source, bool repeat, double ms)
    {
        ++calls[stage];
        cpuMs[stage]+=ms;
        if (stage==Pose) { ++poses[kind]; return; }
        ++fixed[kind];
        if (stage==Base) ++base[kind];
        ++causes[size_t(cause)];
        ++sources[size_t(source)];
        repeats+=repeat;
    }

    void timing(const std::array<uint64_t,Stages+1>& t)
    {
        if (!std::is_sorted(t.begin(),t.end())) { ++missed; return; }
        ++timed;
        for (unsigned j=0;j<Stages;++j) gpuNs[j]+=t[j+1]-t[j];
    }

    std::string line() const
    {
        std::ostringstream s;
        s.imbue(std::locale::classic());
        s << "ShadowWorkV1 frames=" << frames << " boxes=" << boxes << " global=" << global
          << " hits=" << hits << " repeats=" << repeats << " failed=" << failed
          << " timed=" << timed << " missed=" << missed << " active=" << active
          << " retained=" << retained << " promoted=" << promoted << " under=" << under
          << " extra=" << extra << " stale=" << stale << " fallback=" << fallback;
        auto fields = [&](const char* name, const auto& values) {
            s << ' ' << name << '=';
            for (size_t j=0; j<values.size(); ++j) s << (j ? "," : "") << values[j];
        };
        fields("calls",calls); fields("fixed",fixed); fields("poses",poses); fields("base",base);
        fields("causes",causes); fields("sources",sources); fields("cpuMs",cpuMs); fields("gpuNs",gpuNs);
        return s.str();
    }
};

// Each slot owns one display. A delayed result must stay attached to
// the counters of the corresponding block. Discard rather than wait at
// a block boundary or when the pool is released.
struct Meter
{
    struct Slot { unsigned id[Stages+1]{}; bool pending=false; };
    std::array<Slot,8> ring{};
    Totals totals;
    unsigned cursor=0;
    bool started=false;

    void collect(Slot& slot);
    void start();
    void stamp(Stage completed);
    void flush(bool release);
};
}
