// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llmeshoptimizer.h"
#include "llproxyshape.h"
#include "llproxyworn.h"

#include <map>
#include <tuple>
#include <utility>

// The display thread pins the best successful reduction of each worn
// mesh asset face. Its bind coordinates and joint slots are independent
// of the wearer's current pose, object transform and camera LOD.
namespace llproxy
{
class Fitted
{
public:
    struct Bind
    {
        Point position{};
        std::array<U32,4> joints{};
        std::array<float,4> weights{1.f,0.f,0.f,0.f};
        UV uv{std::numeric_limits<float>::quiet_NaN(),0.f};
    };
private:
    // Copies of an immutable asset share only local data. Zero slots
    // means rigid. Joint mappings and all matrices belong to the caller.
    using Key=std::tuple<LLUUID,U32,S32,bool,U32>;
    using Source=std::tuple<S32,S32,std::uintptr_t,std::uintptr_t>;
    struct Part
    {
        std::vector<U16> chosen,indices;
        std::vector<Bind> bind;
        Source source{};
        float detail=0.f,declined=0.f;
        U32 stamp=0;
        bool valid=false,malformed=false;
        size_t bytes() const
        {
            return (chosen.capacity()+indices.capacity())*sizeof(U16)+bind.capacity()*sizeof(Bind);
        }
    };
    static constexpr size_t memoryLimit=24u<<20;
    static constexpr U32 inputPerFrame=24576, triangleCap=49152, divisor=16;
    static constexpr U32 largeFaceIndices=3u*(triangleCap/4u);
    std::map<Key,Part> parts;
    size_t bytes=0;
    U32 stamp=0,source=0,emitted=0;

    static Part reduce(const LLVolumeFace& f)
    {
        const U32 size=U32(f.mNumIndices);
        Part part;
        part.malformed=true;
        for (U32 j=0;j<size;++j)
            if (f.mIndices[j]>=f.mNumVertices) return part;
        for (S32 i=0;i<f.mNumVertices;++i)
        {
            const float* p=f.mPositions[i].getF32ptr();
            if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2])) return part;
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
        else if (n>largeFaceIndices && !(n%3))
        {
            // A legal reduction can still take most of the outfit budget.
            // Retry once in bind space. Use a fixed share, independent of
            // traversal order, current pose and which other fits are warm.
            // The optimizer can miss its goal, so keep the original fit
            // until the alternate has passed the same vertex checks.
            std::vector<U16> alternate(size);
            const auto retry=LLMeshOptimizer::simplify(alternate.data(),f.mIndices,size,
                f.mPositions,f.mNumVertices,sizeof(LLVector4a),largeFaceIndices,1.f,true,nullptr);
            if (retry<=largeFaceIndices)
            {
                auto result=compact(f,alternate,retry);
                if (!result.indices.empty()) return result;
            }
        }
        return compact(f,reduced,n);
    }

    static Part compact(const LLVolumeFace& f,const std::vector<U16>& reduced,U64 n)
    {
        Part part;
        part.malformed=true;
        const auto size=reduced.size();
        if (n<=3 || n*2>=size || n%3) return {};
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
        if (part.chosen.size()==size_t(f.mNumVertices)) return {};
        part.malformed=false;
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
        // Expire even without pressure. No traversal of a detached or
        // hidden face means no emission, then removal on the next begin.
        std::erase_if(parts,[&](const auto& entry) {
            if (stamp-entry.second.stamp<=1) return false;
            bytes-=entry.second.bytes();
            return true;
        });
    }

    template<class Read,class Transform>
    bool append(const LLVolume& mesh,S32 face,const LLVolumeFace& f,bool stable,U32 slots,
                Positions& positions,Indices& indices,Read read,Transform transform,
                WornStream* worn=nullptr,const WornSurface& surface={})
    {
        const auto& id=mesh.getParams().getSculptID();
        const float detail=mesh.getDetail();
        if (id.isNull() || !bounded(detail) || detail<=0.f || f.mNumIndices<3 || f.mNumIndices%3)
            return false;
        const Key key{id,mesh.getParams().getSculptType(),face,stable,slots};
        const Source current{f.mNumVertices,f.mNumIndices,
                             stable ? 0u : reinterpret_cast<std::uintptr_t>(f.mPositions),
                             stable ? 0u : reinterpret_cast<std::uintptr_t>(f.mIndices)};
        auto it=parts.find(key);
        // getSculptLevel() is zero for every decoded SL mesh. getDetail()
        // identifies the actual loaded LOD, unlike the requested viewer LOD.
        // Never index a different LOD using vertex numbers from the fit.
        bool pinned=it!=parts.end() && stable && it->second.valid && it->second.detail!=detail;
        if (!pinned && it!=parts.end() &&
            (it->second.detail!=detail || it->second.source!=current))
        {
            bytes-=it->second.bytes();
            parts.erase(it);
            it=parts.end();
        }
        // A better asset LOD can arrive after login. Promote it once,
        // subject to the same cold-work, memory and submission limits.
        // While waiting, the lower fit still needs today's live pose.
        const bool promote=pinned && it->second.detail<detail && it->second.declined!=detail;
        if (it==parts.end() || promote)
        {
            if (f.mNumIndices<=24 && !promote) return false;
            const auto cost=U32(f.mNumIndices/3);
            // Admit one larger face on its own. Cold builds are bounded
            // independently from the number of lamps and other wearers.
            if ((source && source+cost>inputPerFrame) || (!promote && parts.size()>=8192))
            {
                if (!promote) return false;
            }
            else
            {
                source+=cost;
                auto result=f.mNumIndices>24 ? reduce(f) : Part{};
                result.detail=detail;
                result.source=current;
                if (stable) result.bind.resize(result.chosen.size());
                const size_t retained=bytes-(promote ? it->second.bytes() : 0);
                if (promote && result.indices.empty() && !result.malformed) it->second.declined=detail;
                else if (retained+result.bytes()>memoryLimit ||
                         (promote && emitted+result.indices.size()/3>triangleCap))
                {
                    if (!promote) return false;
                    // This reduction is too large for the active outfit.
                    // Avoid re-running the simplifier on every display.
                    it->second.declined=detail;
                }
                else
                {
                    bytes=retained+result.bytes();
                    it=parts.insert_or_assign(key,std::move(result)).first;
                    pinned=false;
                }
            }
        }
        Part& part=it->second;
        part.stamp=stamp;
        if (part.indices.empty()) return false;
        const U32 count=U32(part.indices.size()/3);
        if (emitted+count>triangleCap) return false;
        const U32 first=U32(positions.size());
        // Refresh selected vertices on the source LOD. Local, editable
        // meshes always follow live geometry and never retain bind data.
        if (!pinned) part.valid=false;
        std::vector<UV> editable;
        if (!stable && worn && surface.texture) editable.reserve(part.chosen.size());
        for (size_t j=0;j<part.chosen.size();++j)
        {
            Bind local;
            auto& v=stable ? part.bind[j] : local;
            Point out;
            if ((!pinned && !read(part.chosen[j],v)) ||
                !bounded(v.position[0]) || !bounded(v.position[1]) || !bounded(v.position[2]) ||
                !skin(v.position.data(),v,transform,out) ||
                !bounded(out[0]) || !bounded(out[1]) || !bounded(out[2]))
            {
                positions.resize(first);
                return false;
            }
            positions.push_back(out);
            if (!stable && worn && surface.texture) editable.push_back(v.uv);
        }
        part.valid=stable;
        if (worn && surface.texture)
            worn->append(first,part.chosen.size(),indices.size(),surface,
                [&](size_t j) { return stable ? part.bind[j].uv : editable[j]; });
        for (U16 i:part.indices) indices.push_back(first+i);
        emitted+=count;
        return true;
    }
};
}
