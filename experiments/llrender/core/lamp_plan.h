// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "view_family.h"
#include <array>
#include <compare>
#include <map>
#include <memory>

namespace render::lamps
{
// One entry per light at a particular policy. Projection revisions include
// the apex, basis and depth range. Cookie animation and changes in direct
// intensity alone leave the projection unchanged. Receiver demand is the
// union over all consumers of this light, including offscreen views.
using Id = std::uint64_t;
using Mask = std::uint32_t;
struct Key
{
    Id lamp, generation;
    auto operator<=>(const Key&) const = default;
};
struct Stamp
{
    // allocation is a virtual tile generation. An exact native-grid move
    // with an unchanged producer can preserve the generation.
    Id projection, allocation, opaque, tint;
    bool operator==(const Stamp&) const = default;
};
struct Demand
{
    Key key;
    Mask faces, moving;
    std::array<Stamp,6> stamps{};
};
struct Group
{
    Demand request;
    Mask redraw;
};

class Frame
{
    friend class Cache;
    struct Submission {};
    std::shared_ptr<const Submission> submission;
    std::vector<Group> groups;
public:
    std::span<const Group> lights() const { return groups; }
    views::Features features(views::Features f) const
    {
        f.updateFixed=std::any_of(groups.begin(),groups.end(),[](const auto& g){return g.redraw!=0;});
        return f;
    }
};

// CPU control for a pinned physical pool. No draw for a clean group.
// A dirty in-place target loses its prior publication before execution.
// Call finish only after all issued draws and visibility barriers. A
// failure drops the whole affected light and forces a complete retry.
class Cache
{
    std::map<Key,Demand> valid;
    Id last=0,epoch=0,policy=0;
    std::shared_ptr<const Frame::Submission> pending;
public:
    Cache()=default;
    Cache(const Cache&)=delete;
    Cache& operator=(const Cache&)=delete;
    void evict(Key key)
    {
        if (pending) throw std::logic_error("eviction during lamp submission");
        valid.erase(key);
    }
    Frame begin(Id tick, Id device, Id visibility, std::span<const Demand> demands)
    {
        if (pending || tick<=last || !device || !visibility) throw std::logic_error("invalid lamp frame");
        std::map<Key,Demand> joined;
        for (const auto& d:demands)
        {
            // Complete authored face set. Rectangular projectors can
            // use just front and the horizontal or vertical pair.
            if (!d.key.lamp || !d.key.generation || (d.moving&~d.faces) ||
                !(d.faces==1 || d.faces==7 || d.faces==25 || d.faces==31 || d.faces==63))
                throw std::invalid_argument("invalid lamp layout");
            for (unsigned i=0;i<6;++i)
            {
                if (!(d.faces&(1u<<i))) continue;
                const auto& s=d.stamps[i];
                if (!s.projection || !s.allocation || !s.opaque || s.projection!=d.stamps[0].projection)
                    throw std::invalid_argument("incomplete lamp version");
            }
            auto [it,inserted]=joined.try_emplace(d.key,d);
            if (!inserted)
            {
                if (d.faces!=it->second.faces || d.stamps!=it->second.stamps)
                    throw std::invalid_argument("incompatible views of one lamp");
                it->second.moving|=d.moving;
            }
        }
        Frame frame;
        frame.submission=std::make_shared<Frame::Submission>();
        frame.groups.reserve(joined.size());
        Id priorLamp=0;
        for (const auto& entry:joined)
        {
            if (priorLamp==entry.first.lamp) throw std::invalid_argument("mixed lamp generations");
            priorLamp=entry.first.lamp;
        }
        if (device!=epoch || visibility!=policy) valid.clear();
        for (const auto& [key,d]:joined)
        {
            auto prior=valid.find(key);
            Mask redraw=0;
            if (prior==valid.end() || d.faces!=prior->second.faces) redraw=d.faces;
            else for (unsigned i=0;i<6;++i)
                if ((d.faces&(1u<<i)) && d.stamps[i]!=prior->second.stamps[i]) redraw|=1u<<i;
            if (redraw) valid.erase(key);
            frame.groups.push_back({d,redraw});
        }
        epoch=device;
        policy=visibility;
        last=tick;
        pending=frame.submission;
        return frame;
    }
    std::vector<Key> finish(const Frame& frame,std::span<const Mask> completed)
    {
        if (!pending || pending!=frame.submission ||
            completed.size()!=frame.groups.size()) throw std::logic_error("foreign lamp result");
        for (std::size_t j=0;j<completed.size();++j)
            if (completed[j]&~frame.groups[j].redraw) throw std::invalid_argument("unexpected face");
        std::vector<Key> published;
        published.reserve(completed.size());
        for (std::size_t j=0;j<completed.size();++j)
        {
            const auto& g=frame.groups[j];
            if (g.redraw!=completed[j]) continue;
            const auto& d=g.request;
            if (g.redraw) valid.insert_or_assign(d.key,d);
            published.push_back(d.key);
        }
        pending.reset();
        return published;
    }
};
}
