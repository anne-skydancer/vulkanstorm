// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llmeshoptimizer.h"

// The nearby wearer needs closer contact between its visible surface
// and its shadow than a coarse body shell can give. Cache a separate
// reduced mesh per loaded asset face. No posed data survives the frame.
namespace llproxy
{
class Fitted
{
    using Key=std::tuple<LLUUID,S32,S32,S32,S32,std::uintptr_t,std::uintptr_t>;
    struct Part
    {
        std::vector<U16> chosen,indices;
        U32 stamp=0;
        size_t bytes() const { return (chosen.capacity()+indices.capacity())*sizeof(U16); }
    };
    static constexpr size_t memoryLimit=24u<<20;
    static constexpr U32 inputPerFrame=24576, triangleCap=49152, divisor=16;
    std::map<Key,Part> parts;
    size_t bytes=0;
    U32 stamp=0,source=0,emitted=0;

    static Part reduce(const LLVolumeFace& f)
    {
        const U32 size=U32(f.mNumIndices);
        for (U32 j=0;j<size;++j)
            if (f.mIndices[j]>=f.mNumVertices) return {};
        for (S32 i=0;i<f.mNumVertices;++i)
        {
            const float* p=f.mPositions[i].getF32ptr();
            if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2])) return {};
        }

        // Prefer the topology-aware reducer. A heavily seamed surface
        // can prevent collapse. In that case use the spatial reducer,
        // discarding results that could still submit half the source.
        std::vector<U16> reduced(size);
        const U32 target=3u*std::max(8u,size/3u/divisor);
        const auto simplify=[&](bool spatial) {
            return LLMeshOptimizer::simplify(reduced.data(),f.mIndices,size,
                f.mPositions,f.mNumVertices,sizeof(LLVector4a),target,1.f,spatial,nullptr);
        };
        auto n=simplify(false);
        if (n*2>=size) n=simplify(true);
        if (n<=3 || n*2>=size || n%3) return {};
        Part part;
        part.indices.reserve(size_t(n));
        std::vector<S32> local(f.mNumVertices,-1);
        for (size_t j=0;j<n;++j)
        {
            const U16 vertex=reduced[j];
            if (vertex>=f.mNumVertices) return {};
            if (local[vertex]<0)
            {
                local[vertex]=S32(part.chosen.size());
                part.chosen.push_back(vertex);
            }
            part.indices.push_back(U16(local[vertex]));
        }
        return part;
    }
public:
    void clear()
    {
        parts.clear();
        bytes=0;
    }
    void begin()
    {
        ++stamp;
        source=emitted=0;
        if (parts.size()>=4096 || bytes>=memoryLimit/2)
        {
            std::erase_if(parts,[&](const auto& entry) {
                if (stamp-entry.second.stamp<=2) return false;
                bytes-=entry.second.bytes();
                return true;
            });
        }
    }

    template<class Pose,class Metrics>
    bool append(const LLVolume& mesh,S32 face,const LLVolumeFace& f,Positions& positions,
                Indices& indices,Pose pose,Metrics& stats)
    {
        const auto& id=mesh.getParams().getSculptID();
        if (id.isNull() || f.mNumIndices<=24 || f.mNumIndices%3) return false;
        const Key key{id,mesh.getSculptLevel(),face,f.mNumVertices,f.mNumIndices,
                      reinterpret_cast<std::uintptr_t>(f.mPositions),
                      reinterpret_cast<std::uintptr_t>(f.mIndices)};
        auto it=parts.find(key);
        if (it==parts.end())
        {
            const auto cost=U32(f.mNumIndices/3);
            // Admit one larger face on its own. Cold builds are bounded
            // independently from the number of lamps and other wearers.
            if ((source && source+cost>inputPerFrame) || parts.size()>=8192)
            {
                ++stats.deferred;
                return false;
            }
            source+=cost;
            auto result=reduce(f);
            if (bytes+result.bytes()>memoryLimit) { ++stats.deferred; return false; }
            bytes+=result.bytes();
            it=parts.emplace(key,std::move(result)).first;
        }
        Part& part=it->second;
        part.stamp=stamp;
        if (part.indices.empty()) return false;
        const U32 count=U32(part.indices.size()/3);
        if (emitted+count>triangleCap) { ++stats.deferred; return false; }
        const U32 first=U32(positions.size());
        for (U16 j:part.chosen)
        {
            Point out;
            if (!pose(j,out) || !bounded(out[0]) || !bounded(out[1]) || !bounded(out[2]))
            {
                positions.resize(first);
                return false;
            }
            positions.push_back(out);
        }
        for (U16 i:part.indices) indices.push_back(first+i);
        emitted+=count;
        ++stats.fitted;
        stats.fittedTriangles+=count;
        return true;
    }
};
}
