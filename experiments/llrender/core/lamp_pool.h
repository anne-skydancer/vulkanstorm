// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lamp_plan.h"
#include <algorithm>

namespace render::lamps
{
struct Job
{
    Group group;
    unsigned slot;
};

// One slot holds all faces of a lamp. Submit jobs in order. All consumers
// of a slot must finish reading it before its next write. A backend may
// batch adjacent jobs up to, but never across, a repeated slot.
class Pool
{
    struct Slot
    {
        Demand owner{};
        Id used=0; // zero means invalid
    };
    std::vector<Slot> slots;
    unsigned spill;
    Id last=0,attempt=0,epoch=0,policy=0;
    bool pending=false;
    std::vector<Mask> expected;
    std::vector<std::size_t> writer;

    // Same authored layouts and versions as Cache, after view union.
    static void validate(const Demand& d)
    {
        if (!d.key.lamp || !d.key.generation || (d.moving&~d.faces) ||
            !(d.faces==1 || d.faces==7 || d.faces==25 || d.faces==31 || d.faces==63))
            throw std::invalid_argument("invalid pool demand");
        for (unsigned i=0;i<6;++i) if (d.faces&(1u<<i))
        {
            const auto& s=d.stamps[i];
            if (!s.projection || !s.allocation || !s.opaque || s.projection!=d.stamps[0].projection)
                throw std::invalid_argument("incomplete pool version");
        }
    }

    static Mask dirty(const Slot& slot,const Demand& d)
    {
        const auto& prior=slot.owner;
        if (!slot.used || prior.key!=d.key || prior.faces!=d.faces) return d.faces;
        Mask changed=0;
        for (unsigned i=0;i<6;++i)
            if ((d.faces&(1u<<i)) && prior.stamps[i]!=d.stamps[i]) changed|=1u<<i;
        return changed;
    }
public:
    explicit Pool(unsigned capacity,unsigned spillWidth=1)
        :slots(capacity),spill(std::min(capacity,spillWidth)),writer(capacity)
    {
        if (!spill) throw std::invalid_argument("empty lamp pool or spill width");
    }
    Pool(const Pool&)=delete;
    Pool& operator=(const Pool&)=delete;

    std::vector<Job> begin(Id serial,Id device,Id visibility,std::span<const Demand> ordered)
    {
        if (pending || serial<=last || serial<attempt || !device || !visibility)
            throw std::logic_error("invalid pool submission");
        const auto n=ordered.size();
        const auto capacity=static_cast<unsigned>(slots.size());
        const auto keep=n>capacity ? capacity-spill : capacity;
        std::map<Id,std::size_t> index;
        std::vector<Job> jobs;
        jobs.reserve(n);
        for (const auto& d:ordered)
        {
            validate(d);
            if (!index.emplace(d.key.lamp,jobs.size()).second)
                throw std::invalid_argument("expected unique ordered lamps");
            jobs.push_back({{d,0},capacity});
        }

        // Protect every requested resident before assigning a single miss.
        // Spare slots take newcomers in order, empty then least recently used.
        std::vector<unsigned> spare;
        spare.reserve(keep);
        expected.resize(n);
        std::fill(writer.begin(),writer.end(),n);
        if (device!=epoch || visibility!=policy)
            for (auto& s:slots) s.used=0;
        for (unsigned j=0;j<capacity;++j)
        {
            auto& s=slots[j];
            const auto found=index.find(s.owner.key.lamp);
            if (found!=index.end() && s.owner.key!=ordered[found->second].key) s.used=0;
            if (j>=keep) continue;
            if (s.used && found!=index.end()) jobs[found->second].slot=j;
            else spare.push_back(j);
        }
        std::sort(spare.begin(),spare.end(),[&](unsigned a,unsigned b) {
            return slots[a].used!=slots[b].used ? slots[a].used<slots[b].used : a<b;
        });
        std::size_t next=0,stream=0;
        for (std::size_t i=0;i<n;++i)
        {
            auto& job=jobs[i];
            if (job.slot==capacity)
                job.slot=next<spare.size() ? spare[next++] : keep+unsigned(stream++%spill);
            auto& s=slots[job.slot];
            expected[i]=job.group.redraw=dirty(s,ordered[i]);
            // A later job sharing the slot sees this write, never a hit on
            // the previous display. Unique keys force a complete overwrite.
            s={ordered[i],serial};
            writer[job.slot]=i;
        }
        // Keep the previous completed serial until the backend commits.
        // A cancelled attempt still sets the lower bound across serial gaps.
        attempt=serial;
        epoch=device;
        policy=visibility;
        pending=true;
        return jobs;
    }

    // Pre-publication only. No job reached the device and the receipt
    // remains available for retry. Discard all speculative ownership.
    void abort()
    {
        if (!pending) throw std::logic_error("no pool submission to cancel");
        for (auto& s:slots) s.used=0;
        pending=false;
    }

    // Only the last occupant of each slot can survive. Any incomplete
    // group fails the display. Retry damaged slots from full depth even
    // when the original change touched a single face.
    bool finish(std::span<const Mask> completed)
    {
        if (!pending || completed.size()!=expected.size())
            throw std::logic_error("unexpected pool result");
        bool success=true;
        for (std::size_t i=0;i<expected.size();++i)
        {
            if (completed[i]&~expected[i]) throw std::invalid_argument("unexpected pool face");
            if (completed[i]!=expected[i]) success=false;
        }
        for (std::size_t j=0;j<slots.size();++j)
        {
            const auto i=writer[j];
            if (i<expected.size() && completed[i]!=expected[i]) slots[j].used=0;
        }
        last=attempt;
        pending=false;
        return success;
    }
};
}
