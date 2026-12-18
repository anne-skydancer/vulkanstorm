// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "scene.h"
#include <tuple>
#include <utility>

namespace render_extract
{
// Order the copy work only. Every admitted object still gets a record,
// including omitted geometry, and the census stays in its original order.
// Each job supplies const Object* o and Key control (also for rigid children).
template<class Work>
void orderMeshes(std::vector<Work>& work, const Real3& eye)
{
    const auto finite=[](float x) {
        return (std::bit_cast<Word>(x)&0x7f800000u)!=0x7f800000u;
    };
    if (!std::all_of(eye.begin(),eye.end(),finite))
        throw std::domain_error("nonfinite mesh eye");

    struct Rank
    {
        size_t owner;
        double surface, pivot;
        bool visible;
    };
    struct Bounds { std::array<float,6> box; size_t index; };
    std::vector<Rank> ranks;
    std::vector<Bounds> boxes;
    std::map<Word,size_t> controls;
    ranks.reserve(work.size());
    boxes.reserve(work.size());
    for (size_t i=0;i<work.size();++i)
    {
        const Object& o=*work[i].o;
        if (o.flags&Control) controls.emplace(o.key.slot,i);
        bool valid=!(o.flags&BoundsUnknown);
        double pivot=0, surface=0;
        for (size_t k=0;k<3;++k)
        {
            if (!finite(o.trs.position[k]))
                throw std::domain_error("nonfinite mesh position");
            const double d=double(o.trs.position[k])-eye[k];
            pivot+=d*d;
            valid=valid && finite(o.low[k]) && finite(o.high[k]) && o.low[k]<=o.high[k];
            if (valid)
            {
                const double gap=double(std::clamp(eye[k],o.low[k],o.high[k]))-eye[k];
                surface+=gap*gap;
            }
        }
        ranks.push_back({i,valid?surface:pivot,pivot,o.visibleStamp!=0});
        if (valid)
            boxes.push_back({{o.low[0],o.low[1],o.low[2],o.high[0],o.high[1],o.high[2]},i});
    }

    // A bridge can publish the same large enclosing box for hundreds of
    // children. Limit the proximity advantage of a shared box to a factor
    // of two in linear distance. Unique floors and walls keep their true
    // closest point even with a far-away pivot.
    std::sort(boxes.begin(),boxes.end(),[](auto& a,auto& b){return a.box<b.box;});
    for (size_t i=0;i<boxes.size();++i)
    {
        if ((i && boxes[i-1].box==boxes[i].box) ||
            (i+1<boxes.size() && boxes[i+1].box==boxes[i].box))
        {
            auto& r=ranks[boxes[i].index];
            r.surface=std::max(r.surface,r.pivot*.25);
        }
    }

    // A controller has no drawable body. Give it and its linked members
    // a single rank, including visibility and range from any member.
    // A stale generation or ordinary avatar cannot create a linkset.
    for (size_t i=0;i<work.size();++i)
    {
        const Object& o=*work[i].o;
        if (o.flags&Avatar) continue;
        const Key key=work[i].control.slot ? work[i].control : o.skeleton;
        if (!key.slot) continue;
        const auto it=controls.find(key.slot);
        if (it==controls.end() || work[it->second].o->key!=key) continue;
        auto& member=ranks[i];
        member.owner=it->second;
        auto& group=ranks[member.owner];
        group.surface=std::min(group.surface,member.surface);
        group.pivot=std::min(group.pivot,member.pivot);
        group.visible|=member.visible;
    }

    // Double the range bands from 8 m. A visible stamp breaks ties within
    // a band only, except that a visible animated linkset within 32 m goes
    // just after the immediate visible surfaces. The complete linkset is
    // contiguous even if a member is distant or currently off camera.
    const auto priority=[&](size_t i) {
        const auto owner=ranks[i].owner;
        const auto& group=ranks[owner];
        const auto& root=*work[owner].o;
        unsigned band=0;
        for (double edge=8.*8.;group.surface>edge;edge*=4.) ++band;
        unsigned tier=group.visible ? 1u : 3u;
        if (root.flags&Control)
        {
            if (!band) tier=0;
            else if (group.visible && group.surface<=32.*32.) { band=0; tier=2; }
        }
        return std::tuple{band,tier,group.surface,group.pivot,root.key.slot,
                          owner!=i,work[i].o->key.slot};
    };
    using Priority=decltype(priority(0));
    std::vector<std::pair<Priority,size_t>> order;
    order.reserve(work.size());
    for (size_t i=0;i<work.size();++i) order.emplace_back(priority(i),i);
    std::sort(order.begin(),order.end());
    std::vector<Work> sorted;
    sorted.reserve(work.size());
    for (const auto& entry:order) sorted.push_back(std::move(work[entry.second]));
    work.swap(sorted);
}
} // namespace render_extract
