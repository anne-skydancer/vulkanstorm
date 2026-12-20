// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "m5_stall.h"
#include <psapi.h>
#include <sstream>

namespace render_extract::m5
{
// Owned by the display. Collect no GL queries or worker-thread state.
// Thread times are approximate scheduler accounting, not CPU zone timings.
inline std::uint64_t threadMicros() noexcept
{
    FILETIME creation{}, end{}, kernel{}, user{};
    if (!GetThreadTimes(GetCurrentThread(),&creation,&end,&kernel,&user)) return 0;
    auto ticks=[](FILETIME t) {
        return (std::uint64_t(t.dwHighDateTime)<<32) | t.dwLowDateTime;
    };
    return (ticks(kernel)+ticks(user))/10;
}

struct StallMemory
{
    StallTick time{};
    std::uint64_t available{}, limit{}, physical{}, committed{}, working{}, faults{};

    void read(StallTick now) noexcept
    {
        MEMORYSTATUSEX status{};
        status.dwLength=sizeof(status);
        PROCESS_MEMORY_COUNTERS_EX proc{};
        proc.cb=sizeof(proc);
        if (!GlobalMemoryStatusEx(&status) ||
            !GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&proc),sizeof(proc)))
        {
            *this={};
            return;
        }
        *this={now,status.ullAvailPageFile/1024,status.ullTotalPageFile/1024,status.ullAvailPhys/1024,
               proc.PrivateUsage/1024,proc.WorkingSetSize/1024,proc.PageFaultCount};
    }
};

struct StallLog
{
    struct Entry
    {
        StallSample sample;
        std::uint64_t id{}, cpu{};
    };
    std::array<Entry,3> history{};
    StallCounts counts;
    StallMemory memory;
    StallTick end{}, overhead{};
    std::uint64_t printed{};
    bool following{};

    void emit(const Entry& row, const char* role)
    {
        if (row.id<=printed) return;
        static constexpr const char* phases[]={
            "other","events","idle","display","snapshot","background","textureThreads","mesh","limiter",
            "acquire","geometry","cull","images","shadows","opaque","extract","lighting","localLights",
            "alphaTotal","alphaDepth","alphaAccum","alphaComposite","measure","post","ui","swap",
            "present","arena","platformSwap","paletteWait","occlusionWait","clusterWait","sculptRead",
            "network","objects","cleanup","movement","lod","visibility","admission","drawableBuild",
            "priorityBuild","meshNotify","glUpdate","textureCreate","downscale","visibleBuild"};
        static_assert(std::size(phases)==StallSample::size);
        const auto& s=row.sample;
        std::ostringstream line;
        line << "M5 interval id=" << row.id << " role=" << role << " world=" << s.world
             << " focus=" << s.focus << " presented=" << s.presented << " display=" << s.display
             << " wall_us=" << s.wall()/1000 << " gap_us=" << s.gap/1000 << " cpu_us=" << row.cpu
             << " pending=" << s.backlog << " draws=" << s.draws << " indices=" << s.indices
             << " lights=" << s.lights << " packets=" << s.packets << " network_budget_us=" << s.budgetUs
             << " network_limit=" << s.networkLimited << " new_objects=" << s.newObjects << " candidates=" << s.candidates
             << " roots=" << s.roots << " past_throttle=" << s.pastThrottle << " partitions=" << s.partitions
             << " drawables=" << s.drawables << " groups=" << s.groups << " loaded_meshes=" << s.loadedMeshes
             << " gl_updates=" << s.glUpdates << " texture_queue=" << s.textureQueue << " texture_pops=" << s.texturePops
             << " down_queue=" << s.downQueue << " down_pops=" << s.downPops << " phases_us=";
        for (unsigned i=0;i<StallSample::size;++i)
            if (s.elapsed[i] || s.calls[i])
                line << phases[i] << '/' << s.elapsed[i]/1000 << '/' << s.calls[i] << ',';
        LL_INFOS("Window") << line.str() << LL_ENDL;
        printed=row.id;
    }

    void summary() const
    {
        LL_INFOS("Window") << "M5 stalls frames=" << counts.frames << " slow=" << counts.slow
            << " severe=" << counts.severe << " triggers=" << counts.triggers
            << " max_wall_us=" << counts.maxWall/1000 << " max_gap_us=" << counts.maxGap/1000
            << " max_reporting_us=" << overhead/1000 << LL_ENDL;
    }

    void begin(StallSample& s)
    {
        const auto now=stallNow();
        s.gap=end ? now-end : 0;
        s.previous=s.start=now;
        if (!memory.time || now-memory.time>=500000000) memory.read(now);
    }

    void finish(const StallSample& s, std::uint64_t cpu)
    {
        const bool trigger=counts.record(s);
        const Entry row{s,counts.frames,cpu};
        const auto slot=(row.id-1)%history.size();
        if (trigger)
        {
            StallMemory after;
            after.read(stallNow());
            LL_INFOS("Window") << "M5 pressure id=" << row.id
                << " age_us=" << (memory.time ? (s.start-memory.time)/1000 : -1)
                << " commit_free_kib=" << memory.available << "/" << after.available
                << " commit_limit_kib=" << memory.limit << "/" << after.limit
                << " phys_free_kib=" << memory.physical << "/" << after.physical
                << " private_kib=" << memory.committed << "/" << after.committed
                << " working_kib=" << memory.working << "/" << after.working
                << " faults=" << memory.faults << "/" << after.faults << LL_ENDL;
            memory=after;
            for (std::size_t i=0;i<history.size();++i)
                emit(history[(slot+i)%history.size()],"before");
            emit(row,"trigger");
        }
        else if (following) emit(row,"after");
        following=trigger;
        history[slot]=row;
        if (counts.frames%300==0) summary();
    }
};
}
