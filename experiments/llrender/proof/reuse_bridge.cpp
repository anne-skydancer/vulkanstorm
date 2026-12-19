// SPDX-License-Identifier: GPL-3.0-or-later
// A single replay call owns a fresh cache and all views of one captured pose.
#include "llshadowranges.h"
#include <chrono>

namespace
{
struct Part
{
    unsigned count, vertices, joints; // joints == 0 for rigid and classic body
    const float* positions;
    const float* weights;
    const std::uint16_t* indices;
    const float* palette;
};
using Command = std::array<unsigned,5>;
}

extern "C" __declspec(dllexport) unsigned blockSize()
{
    return llshadowranges::block;
}

extern "C" __declspec(dllexport) unsigned replayRanges(
    const Part* parts, unsigned size, unsigned n, const float* matrices, unsigned views,
    unsigned runs, std::uint64_t* samples, unsigned* result, unsigned capacity)
{
    if (size!=sizeof(Part) || !n || !views || !runs) return 0;
    using namespace llshadowranges;
    using namespace std::chrono;
    try
    {
        Pool pool;
        std::vector<Command> commands, baseline;
        commands.reserve(capacity);
        for (unsigned run=0; run<runs; ++run)
        {
            commands.clear();
            pool.meter={};
            const auto start=steady_clock::now();
            pool.begin();
            for (unsigned layer=0; layer<views; ++layer)
            {
                const float* view=matrices+layer*32;
                const Face face(view,view+16);
                unsigned first=0;
                for (unsigned i=0; i<n; ++i)
                {
                    const Part& part=parts[i];
                    auto emit=[&](unsigned offset,unsigned count)
                    {
                        commands.push_back({count,1,first+offset,0,layer});
                    };
                    if (part.joints)
                        pool.select(i+1,0,part.count,part.vertices,part.positions,part.weights,
                                    part.indices,part.palette,part.joints,face,emit);
                    else emit(0,part.count);
                    first+=part.count;
                }
            }
            const auto elapsed=duration_cast<nanoseconds>(steady_clock::now()-start);
            const auto& m=pool.meter;
            *samples++=elapsed.count();
            for (const auto value : {m.draws,m.input,m.skipped,m.omitted,m.fallback,
                                     m.builds,m.poses,m.hits,m.deferred,m.spans})
                *samples++=value;
            // These packets fit inside the cold-read limit. The command stream
            // should be identical on the first frame and on every fresh pose.
            if (commands.size()>capacity) return 0;
            if (!run) baseline=commands;
            else if (commands!=baseline) return 0;
        }
        for (const auto& cmd : baseline) result=std::copy(cmd.begin(),cmd.end(),result);
        return unsigned(baseline.size());
    }
    catch (...) { return 0; }
}
