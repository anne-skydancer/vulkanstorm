// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llprojectorshadowpool.h"
#include <cstring>
#include <map>

class LLViewerObject;

namespace llshadowmotion
{
// Provenance only. Never change which drawables or octrees are updated.
struct SeatScope
{
    static inline thread_local const LLViewerObject* forced=nullptr;
    const LLViewerObject* old=forced;
    explicit SeatScope(const LLViewerObject* root) { forced=root; }
    ~SeatScope() { forced=old; }
};

struct ParentScope
{
    static inline thread_local bool fromAvatar=false;
    const bool old=fromAvatar;
    explicit ParentScope(bool avatar) { fromAvatar=old || avatar; }
    ~ParentScope() { fromAvatar=old; }
};

using llprojectorpool::Aabb;
using llprojectorpool::Cause;
using llprojectorpool::DirtySource;
using llprojectorpool::DirtyBox;
using llprojectorpool::DirtyList;

struct Sample
{
    std::vector<DirtyBox> discarded;
    unsigned examined=0, paired=0, inspected=0, unchanged=0, stable=0;
    unsigned ordinary=0, ordinaryStable=0, largeStable=0, capacity=0;
};
const Sample& applied();

inline bool identical(const Aabb& a,const Aabb& b)
{
    return !std::memcmp(a.lo,b.lo,sizeof(a.lo)) && !std::memcmp(a.hi,b.hi,sizeof(a.hi));
}

// For an ordinary rigid opaque draw, compare the actual position float4s
// and U16 indices too. The caller records both range lengths and bases.
inline bool opaqueStream(std::vector<std::uint8_t>& out, size_t limit,
                         const std::uint8_t* vertices, size_t bytes, size_t offset,
                         const std::uint8_t* indices, size_t indexBytes,
                         size_t v0, size_t nv, size_t i0, size_t ni)
{
    if (!vertices || !indices || !nv || !ni || ni%3 || offset>bytes || out.size()>limit) return false;
    const size_t vcap=(bytes-offset)/16, icap=indexBytes/2;
    if (v0>vcap || nv>vcap-v0 || i0>icap || ni>icap-i0 ||
        nv>(limit-out.size())/16 || ni>(limit-out.size()-nv*16)/2) return false;
    const auto* v=vertices+offset+16*v0;
    const auto* first=indices+2*i0;
    for (size_t j=0;j<ni;++j)
    {
        std::uint16_t index;
        std::memcpy(&index,first+2*j,2);
        if (index<v0 || index-v0>=nv) return false;
    }
    out.insert(out.end(),v,v+nv*16);
    out.insert(out.end(),first,first+ni*2);
    return true;
}

// The two proofs are disjoint. An avatar-driven seat and a plain bridge
// move must never vouch for each other. Preserve independent notifications
// even if the dirty-list coalescer would merge their identical boxes.
template<class Id>
class Journal
{
    struct Version
    {
        std::vector<std::uint8_t> state;
        Aabb bounds;
        const LLViewerObject* root=nullptr;
        bool ordinary=false;
    };
    struct Candidate
    {
        const LLViewerObject* root=nullptr; // identity only
        std::vector<DirtyBox> events;
        bool forced=false, partition=false, ambiguous=false, ordinary=false;
    };
    std::map<Id,Candidate> candidates;
    std::map<Id,Version> previous;
    size_t pending=0;
    bool certain=true;

public:
    // Large rigid linksets can exceed 64 KiB of face metadata. Limit
    // aggregate retained storage too, including vector spare capacity.
    static constexpr size_t maxSnapshot=1u<<20, maxRetained=8u<<20;
    Sample sample;
    bool defer(const Id& id, const LLViewerObject* root, const Aabb& box,
               DirtySource source, bool bridge, bool forced, bool parent, bool ordinary=false)
    {
        if (!certain || !root) return false;
        const auto existing=candidates.find(id);
        if (source==DirtySource::Partition)
        {
            if (!bridge || existing==candidates.end() || existing->second.partition ||
                !(existing->second.forced || existing->second.ordinary))
                return false;
        }
        else if (ordinary)
        {
            if (source!=DirtySource::Move || !bridge || forced || parent) return false;
            // Multiple/mixed notifications are not a lone bridge update.
            if (existing!=candidates.end())
            {
                existing->second.ambiguous=true;
                return false;
            }
        }
        else if (source!=DirtySource::Move || !(parent || (bridge && forced))) return false;
        if (pending>=DirtyList::kMaxPending || candidates.size()>=1024)
        {
            certain=false;
            return false;
        }
        auto& c=candidates[id];
        if (c.root && c.root!=root) c.ambiguous=true;
        if (c.ordinary && source==DirtySource::Move) c.ambiguous=true;
        c.root=root;
        c.ordinary|=ordinary && source==DirtySource::Move;
        c.forced|=bridge && forced && source==DirtySource::Move;
        c.partition|=bridge && source==DirtySource::Partition;
        c.events.push_back({box,Cause::Edit,source});
        ++pending;
        return true;
    }

    void reset()
    {
        candidates.clear();
        previous.clear();
        sample={};
        pending=0;
        certain=true;
    }

    void cancel(DirtyList& out)
    {
        for (auto& pair:candidates)
        {
            const auto prior=previous.find(pair.first);
            if (prior!=previous.end()) out.push(prior->second.bounds,Cause::Edit,DirtySource::Move);
            for (const auto& event:pair.second.events)
                out.push(event.box,event.cause,event.source);
        }
        reset();
        certain=false;
    }

    template<class Inspect>
    void finish(DirtyList& out, Inspect inspect)
    {
        std::map<Id,Version> next;
        sample.discarded.clear();
        sample.examined=unsigned(candidates.size());
        sample.paired=sample.inspected=sample.unchanged=sample.stable=0;
        sample.ordinary=sample.ordinaryStable=sample.largeStable=sample.capacity=0;
        size_t retained=0;
        for (const auto& [id,c]:candidates)
        {
            Version current;
            current.root=c.root;
            current.ordinary=c.ordinary;
            sample.ordinary+=c.ordinary;
            const bool paired=certain && (c.forced || c.ordinary) && c.partition && !c.ambiguous;
            const bool valid=paired &&
                inspect(id,c.root,current.state,current.bounds,c.ordinary) && !current.state.empty();
            const bool trusted=valid && current.state.size()<=maxSnapshot &&
                current.state.capacity()<=maxRetained-retained;
            sample.capacity+=valid && !trusted;
            const auto prior=previous.find(id);
            const bool unchanged=trusted && prior!=previous.end() && prior->second.root==c.root &&
                prior->second.ordinary==c.ordinary && prior->second.state==current.state;
            sample.paired+=paired;
            sample.inspected+=trusted;
            sample.unchanged+=unchanged;
            const bool stable=unchanged && identical(prior->second.bounds,current.bounds) &&
                std::all_of(c.events.begin(),c.events.end(),[&](const auto& e) {
                    return identical(e.box,current.bounds);
                });
            if (stable)
            {
                ++sample.stable;
                sample.ordinaryStable+=c.ordinary;
                sample.largeStable+=current.state.size()>65536;
                sample.discarded.push_back(c.events.front());
            }
            else
            {
                // Both footprints matter when a moving object reveals a wall.
                if (prior!=previous.end()) out.push(prior->second.bounds,Cause::Edit,DirtySource::Move);
                for (const auto& e:c.events) out.push(e.box,e.cause,e.source);
                if (valid) out.push(current.bounds,Cause::Edit,DirtySource::Partition);
            }
            if (trusted)
            {
                retained+=current.state.capacity();
                next.emplace(id,std::move(current));
            }
        }
        previous.swap(next);
        candidates.clear();
        pending=0;
        certain=true;
    }
};
}
