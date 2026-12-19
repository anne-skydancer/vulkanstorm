// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "resources.h"
#include "scene_lists.h"
#include <cstring>
#include <deque>
#include <thread>

namespace render::texture
{
using Key = scene::Key;
enum class Space { linear, srgb };

// Width and height describe mip zero. One revision is one immutable
// contiguous mip range. A refinement gets a new revision, even if it
// reuses decoded levels. Workers return this entire stamped request.
struct Request
{
    Key recipient;
    uint64_t revision;
    uint32_t width, height, firstMip, levels;
    Space space;
    bool operator==(const Request&) const = default;
};
struct Binding
{
    Request request;
    Handle image;
};

inline uint32_t extent(uint32_t base, uint32_t mip)
{
    return mip >= 32 ? 1 : std::max(1u,base >> mip);
}

// Display-owner state on one ordered device timeline. Calls to complete()
// and changes of recipients occur between frame freezes. Pin the chosen
// binding through the last submission that can reference the frozen frame.
class Stream final
{
    struct Version
    {
        Binding binding;
        uint64_t bytes, serial;
    };
    struct Slot
    {
        uint32_t generation = 0;
        uint64_t revision = 0;
        std::optional<Version> current;
        std::optional<Request> wanted;
        std::vector<std::vector<uint8_t>> decoded;
        uint64_t reserved = 0;
    };
    const std::thread::id thread = std::this_thread::get_id();
    const uint64_t epoch, limit;
    uint64_t charged = 0, done = 0;
    std::map<uint32_t,Slot> slots;
    std::deque<Version> pending;
    std::multimap<uint64_t,Version> retired;
    std::set<uint64_t> allocated;

    void owner() const
    {
        if (std::this_thread::get_id()!=thread) throw std::logic_error("wrong texture owner");
    }
    Slot* find(Key k)
    {
        owner();
        auto it=slots.find(k.slot);
        return it!=slots.end() && it->second.generation==k.generation ? &it->second : nullptr;
    }
    void discard(Slot& s)
    {
        charged-=s.reserved;
        s.reserved=0;
        s.decoded.clear();
        s.wanted.reset(); // submitted allocations stay charged through their fences
    }
    void retire(Slot& s)
    {
        if (s.current) retired.emplace(s.current->serial,*s.current);
        s.current.reset();
    }

public:
    Stream(uint64_t deviceEpoch, uint64_t byteBudget) : epoch(deviceEpoch), limit(byteBudget)
    {
        if (!epoch || !limit) throw std::invalid_argument("invalid texture stream");
    }
    Stream(const Stream&)=delete;
    Stream& operator=(const Stream&)=delete;
    uint64_t bytes() const { owner(); return charged; }

    // Reserve the entire destination up front. The separate staging ring
    // has its own fixed bound. Rejecting admission never cancels prior work.
    bool request(Request r)
    {
        owner();
        const auto n=uint32_t(std::bit_width(std::max(r.width,r.height)));
        if (!r.width || !r.height || !r.revision || !r.recipient.generation ||
            !r.levels || r.firstMip>=n || r.levels>n-r.firstMip ||
            (r.space!=Space::linear && r.space!=Space::srgb)) return false;
        uint64_t bytes=0;
        for (auto m=r.firstMip; m<r.firstMip+r.levels; ++m)
        {
            const uint64_t pixels=uint64_t(extent(r.width,m))*extent(r.height,m);
            if (pixels>(std::min<uint64_t>(limit,SIZE_MAX)-bytes)/4) return false;
            bytes+=4*pixels;
        }
        auto it=slots.find(r.recipient.slot);
        if (it!=slots.end() &&
            std::tie(r.recipient.generation,r.revision)<=std::tie(it->second.generation,it->second.revision))
            return false;
        if (bytes>limit-charged+(it==slots.end()?0:it->second.reserved)) return false;
        std::vector<std::vector<uint8_t>> decoded(r.levels);
        auto& s=slots[r.recipient.slot];
        if (s.generation!=r.recipient.generation) retire(s);
        discard(s);
        s.generation=r.recipient.generation;
        s.revision=r.revision;
        s.wanted=r;
        s.decoded.swap(decoded);
        s.reserved=bytes;
        charged+=bytes;
        return true;
    }

    // RGBA8 rows in texture order. The caller retains no lease after
    // return. Check last-row reach without unchecked pitch multiplication.
    bool accept(Request r, uint32_t mip, size_t pitch, std::span<const uint8_t> source)
    {
        auto* s=find(r.recipient);
        const auto index=mip-r.firstMip;
        if (!s || s->wanted!=r || index>=s->decoded.size() || !s->decoded[index].empty()) return false;
        const auto rows=extent(r.height,mip);
        const auto row=size_t(extent(r.width,mip))*4;
        if (pitch<row || source.size()<row || rows-1>(source.size()-row)/pitch) return false;
        auto& out=s->decoded[index];
        out.resize(rows*row);
        for (size_t y=0; y<rows; ++y)
            std::memcpy(out.data()+y*row,source.data()+y*pitch,row);
        return true;
    }

    // Borrowed only until submit/cancellation. The backend copies these
    // bytes into fence-protected staging before returning its receipt.
    std::span<const std::vector<uint8_t>> ready(Request r)
    {
        auto* s=find(r.recipient);
        if (!s || s->wanted!=r || !s->reserved ||
            std::any_of(s->decoded.begin(),s->decoded.end(),[](auto& v){ return v.empty(); })) return {};
        return s->decoded;
    }
    bool submit(Request r, Handle image, Receipt fence)
    {
        if (ready(r).empty() || !image.id || image.epoch!=epoch || fence.epoch!=epoch ||
            fence.serial<=done || (!pending.empty() && fence.serial<pending.back().serial) ||
            !allocated.insert(image.id).second) return false;
        auto& s=slots.at(r.recipient.slot);
        try { pending.push_back({{r,image},s.reserved,fence.serial}); }
        catch (...) { allocated.erase(image.id); throw; }
        s.reserved=0;
        s.decoded.clear();
        return true;
    }
    bool cancel(Request r)
    {
        auto* s=find(r.recipient);
        if (!s || s->wanted!=r) return false;
        discard(*s);
        return true;
    }
    bool evict(Key k)
    {
        auto* s=find(k);
        if (!s) return false;
        retire(*s);
        discard(*s);
        return true;
    }
    std::optional<Binding> lookup(Key k)
    {
        auto* s=find(k);
        if (!s || !s->current) return {};
        return s->current->binding;
    }
    std::optional<Binding> pin(Key k, Receipt lastReader)
    {
        auto* s=find(k);
        if (!s || !s->current || lastReader.epoch!=epoch || lastReader.serial<=done) return {};
        auto& v=*s->current;
        v.serial=std::max(v.serial,lastReader.serial);
        return v.binding;
    }

    // The returned handles now belong to the backend for destruction.
    // A replacement may have completed before an older frame's last use.
    std::vector<Handle> complete(Receipt fence)
    {
        owner();
        if (fence.epoch!=epoch || fence.serial<done) throw std::logic_error("invalid progress");
        done=fence.serial;
        while (!pending.empty() && pending.front().serial<=done)
        {
            const auto v=pending.front();
            auto& s=slots.at(v.binding.request.recipient.slot);
            if (s.wanted==v.binding.request)
            {
                retire(s);
                s.current=v;
                s.wanted.reset();
            }
            else retired.emplace(v.serial,v);
            pending.pop_front();
        }
        std::vector<Handle> released;
        auto end=retired.upper_bound(done);
        for (auto it=retired.begin(); it!=end; ++it) released.push_back(it->second.binding.image);
        for (auto it=retired.begin(); it!=end; ++it)
        {
            charged-=it->second.bytes;
            allocated.erase(it->second.binding.image.id);
        }
        retired.erase(retired.begin(),end);
        return released;
    }
};
} // namespace render::texture
