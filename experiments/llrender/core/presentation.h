// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Output requests are resolved by the viewer on the display thread. The
// transfer target belongs to the device until consume() or retire(). A
// policy change after submission must still prevent delivery to the client.
#include "resources.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>

namespace render::output
{
using Word = std::uint32_t;
using Id = std::uint64_t;
enum class Tap : Word { world, hud, display, pick, depth, preview, bake, probe, diagnostic };
constexpr Word allow(Tap tap)
{
    if (Word(tap)>Word(Tap::diagnostic)) throw std::invalid_argument("unknown output tap");
    return 1u<<Word(tap);
}

struct Authority
{
    Id device, world, surface, policy, recipient, generation;
    Word allowed;
    bool operator==(const Authority&) const = default;
};

struct Source
{
    Handle texture;
    Tap tap;
    Word width, height, components; // GL pack route currently produces float or float4
};

struct Request
{
    Id id;
    Word source; // index into the graph owner's export table
    Word x,y,width,height; // lower-left in source pixels
    bool topDown;
};

struct Packed
{
    Readback ticket;
    Handle texture;
    Word width,height,components;
};

struct Result
{
    Id id;
    Tap tap;
    Word width,height,components;
    bool topDown;
    std::vector<float> pixels; // tightly packed
};

class Batch
{
    struct Item
    {
        Request request;
        Source source;
        std::size_t floats;
        Readback ticket{};
        bool done{};
    };
    Authority owner;
    Receipt target;
    std::vector<Item> items;
    std::vector<Handle> sources;
    bool submitted=false;
    std::size_t remaining=0;

public:
    // One batch belongs to one generation of one recipient. Admission
    // charges the entire copied surface, even for a single-pixel crop.
    Batch(Authority authority, Receipt submission, std::span<const Source> exports,
          std::span<const Request> requests, Id byteBudget):owner(authority),target(submission)
    {
        if (!owner.device || !owner.world || !owner.surface || !owner.policy || !owner.recipient ||
            !owner.generation || target.epoch!=owner.device || !target.serial ||
            requests.empty() || requests.size()>256)
            throw std::invalid_argument("invalid recipient or batch size");
        for (const auto& q:requests)
        {
            if (q.source>=exports.size()) throw std::invalid_argument("missing output");
            const auto& s=exports[q.source];
            if (!q.id || s.texture.epoch!=owner.device || !s.texture.id || !(owner.allowed&allow(s.tap)) ||
                (s.components!=1 && s.components!=4) || !q.width || !q.height ||
                q.x>s.width || q.width>s.width-q.x || q.y>s.height || q.height>s.height-q.y ||
                std::any_of(items.begin(),items.end(),[&](const Item& i){return i.request.id==q.id;}))
                throw std::invalid_argument("invalid or forbidden readback");
            const Id pixels=Id(s.width)*s.height;
            if (pixels>std::min<Id>(byteBudget,std::numeric_limits<std::size_t>::max())/sizeof(float)/s.components)
                throw std::length_error("output budget exceeded");
            const auto count=std::size_t(pixels*s.components);
            byteBudget-=count*sizeof(float);
            items.push_back({q,s,count});
            sources.push_back(s.texture);
        }
        remaining=items.size();
    }
    Batch(const Batch&)=delete;
    Batch& operator=(const Batch&)=delete;
    std::span<const Handle> images() const { return sources; }
    bool complete() const { return !remaining; }

    // The device returns one pack per selected source in request order.
    // On failure the caller retains all tickets. Never accept half a frame.
    void attach(std::span<const Packed> tickets)
    {
        if (submitted || tickets.size()!=items.size()) throw std::logic_error("wrong ticket count or double submit");
        for (std::size_t i=0;i<tickets.size();++i)
        {
            const auto& p=tickets[i];
            const auto& t=p.ticket;
            const auto& s=items[i].source;
            if (t.buffer.epoch!=owner.device || !t.buffer.id || t.completion.epoch!=owner.device ||
                t.completion.serial!=target.serial || p.texture!=s.texture || p.width!=s.width ||
                p.height!=s.height || p.components!=s.components ||
                std::find(sources.begin(),sources.end(),t.buffer)!=sources.end())
                throw std::invalid_argument("mismatched output receipt");
            for (std::size_t j=0;j<i;++j)
                if (tickets[j].ticket.buffer==t.buffer) throw std::invalid_argument("repeated pack");
        }
        for (std::size_t i=0;i<tickets.size();++i) items[i].ticket=tickets[i].ticket;
        submitted=true;
    }

    // Query the live authority at each delivery. A cancelled read never
    // maps storage. A destroyed device owns teardown of its entire epoch.
    template<class Device,class Authorize,class Deliver>
    void poll(Device& device, Authorize current, Deliver deliver)
    {
        if (!submitted) throw std::logic_error("missing output receipt");
        if (complete()) return;
        // A live foreign device is a caller error. Only teardown can
        // abandon the old epoch's outstanding allocations.
        if (device.identity()!=owner.device) throw std::logic_error("foreign output device");
        device.poll();
        for (auto& i:items)
        {
            if (i.done) continue;
            const auto& q=i.request;
            if (!(owner==current(q.id)))
            {
                device.retire(i.ticket.buffer);
                i.done=true;
                --remaining;
                continue;
            }
            if (device.completed()<i.ticket.completion.serial) continue;
            std::vector<float> full(i.floats);
            if (!device.consume(i.ticket,full)) continue;
            i.done=true;
            --remaining;
            const auto& s=i.source;
            Result result{q.id,s.tap,q.width,q.height,s.components,q.topDown,{}};
            if (!q.topDown && q.width==s.width && q.height==s.height)
                result.pixels=std::move(full);
            else
            {
                const auto pitch=std::size_t(q.width)*s.components;
                result.pixels.resize(pitch*q.height);
                for (Word y=0;y<q.height;++y)
                {
                    const auto src=q.y+(q.topDown?q.height-1-y:y);
                    std::copy_n(full.data()+(std::size_t(src)*s.width+q.x)*s.components,
                                pitch,result.pixels.data()+pitch*y);
                }
            }
            if (owner==current(q.id)) deliver(std::move(result));
        }
    }

    void abandonDestroyedEpoch(Id destroyed)
    {
        if (!submitted || destroyed!=owner.device) throw std::logic_error("wrong destroyed epoch");
        remaining=0;
    }
};
}
