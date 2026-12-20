// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace render::records
{
using Id = std::array<std::uint8_t,16>;
using Serial = std::uint64_t;
struct Key
{
    Id id;
    Serial life;
    bool operator==(const Key&) const = default;
};

enum class Dirty : std::uint32_t
{
    none=0, placement=1, look=2, material=4, mesh=8, skin=16,
    attachment=32, visibility=64, all=127
};
constexpr Dirty operator|(Dirty a,Dirty b)
{
    return Dirty(std::uint32_t(a) | std::uint32_t(b));
}
constexpr Dirty operator&(Dirty a,Dirty b)
{
    return Dirty(std::uint32_t(a) & std::uint32_t(b));
}
constexpr Dirty& operator|=(Dirty& a,Dirty b) { return a=a|b; }

struct Retired
{
    Key key;
    std::array<float,6> bounds;
    Serial frame;
};
struct Stats
{
    std::size_t objects{}, live{}, pending{}, retired{}, peakPending{};
    Serial age{}, maxAge{}, births{}, deaths{}, events{}, coalesced{}, rejected{}, pressure{};
};
struct Batch
{
    std::size_t processed{}, written{}, unchanged{}, removed{}, absent{}, pending{};
    bool deadline{}, pressure{};
    std::size_t deferred{};
};
enum class Check { match, pending, missing, stale, different };

// A gate belongs to one complete producer unit (a linkset or an actor
// with its attachments). Visibility and caster views share one decision.
// Only the primary collection can open it. Later checks can only close it.
class FrameGate
{
    Serial display;
    std::uint32_t frame;
    bool ready;
public:
    FrameGate(Serial id,std::uint32_t tick):display(id),frame(tick),ready(id!=0) {}
    void require(bool condition) { ready&=condition; }
    bool accepts(Serial id,std::uint32_t tick) const
    {
        return ready && id==display && tick==frame;
    }
};

// Single display owner. Keys belong to one journal lifetime. A slot keeps
// the newest producer lifetime separate from the last published lifetime.
// Thus remove + immediate UUID reuse still invalidates the old footprint.
template<class Row>
class Journal final
{
    struct Slot
    {
        Serial life{}, published{}, queuedAt{}, changed{};
        bool alive{};
        Dirty mask{};
        std::unique_ptr<const Row> row;
    };
    using Table=std::map<Id,Slot>;
    const std::thread::id thread=std::this_thread::get_id();
    const std::size_t maxObjects, maxPending, maxRetired;
    Table slots;
    // At most one node per ID. The map iterators survive inserts and
    // only admission removes an entry, after popping its queue node.
    std::list<typename Table::iterator> fifo;
    std::deque<Retired> old;
    std::optional<Id> cursor;
    Stats counters;
    Serial frame{}, completed{}, display{};
    bool busy{};

    void owner() const
    {
        if (std::this_thread::get_id()!=thread)
            throw std::logic_error("wrong record journal owner");
    }
    struct Visit
    {
        Journal& journal;
        explicit Visit(Journal& j):journal(j)
        {
            j.owner();
            if (j.busy) throw std::logic_error("nested record journal visit");
            j.busy=true;
        }
        ~Visit() { journal.busy=false; }
    };
    [[noreturn]] void pressure(const char* limit)
    {
        ++counters.pressure;
        throw std::length_error(limit);
    }
    void queue(typename Table::iterator it,Dirty bits)
    {
        auto& s=it->second;
        if (s.mask==Dirty::none)
        {
            if (fifo.size()>=maxPending) pressure("record queue full");
            fifo.push_back(it);
            s.queuedAt=display;
            if (fifo.size()>counters.peakPending) counters.peakPending=fifo.size();
        }
        else ++counters.coalesced;
        ++counters.events;
        s.changed=display;
        s.mask|=bits;
    }
    bool notify(Key key,Dirty bits,bool dying)
    {
        auto it=slots.find(key.id);
        if (it==slots.end() || !it->second.alive || it->second.life!=key.life)
        {
            ++counters.rejected;
            return false;
        }
        queue(it,bits);
        if (dying)
        {
            it->second.alive=false;
            ++counters.deaths;
        }
        return true;
    }
    // Age counts missed opportunities, independent of gaps in fence serials.
    Serial age() const
    {
        if (fifo.empty()) return 0;
        const auto elapsed=display-fifo.front()->second.queuedAt;
        return elapsed ? elapsed-1 : 0;
    }
    struct Continue { bool operator()() const { return true; } };
    struct Rewrite { bool operator()(const Row&,const Row&) const { return false; } };

public:
    Journal(std::size_t objects,std::size_t pendingLimit,std::size_t retirementLimit)
        :maxObjects(objects),maxPending(pendingLimit),maxRetired(retirementLimit)
    {
        if (!objects || !pendingLimit || !retirementLimit)
            throw std::invalid_argument("zero record journal limit");
    }
    Journal(const Journal&)=delete;
    Journal& operator=(const Journal&)=delete;

    // Signal birth once per producer lifetime and retain the returned key
    // with that producer. Never recover a delayed event's key by UUID alone.
    Key birth(const Id& id)
    {
        owner();
        auto it=slots.find(id);
        const bool insert=it==slots.end();
        if (!insert && it->second.alive)
        {
            ++counters.rejected;
            throw std::logic_error("duplicate record birth");
        }
        if (counters.births==UINT64_MAX) throw std::overflow_error("record lifetime exhausted");
        if (insert)
        {
            if (slots.size()>=maxObjects) pressure("record table full");
            it=slots.try_emplace(id).first;
        }
        try { queue(it,Dirty::all); }
        catch (...)
        {
            if (insert) slots.erase(it);
            throw;
        }
        auto& s=it->second;
        s.life=++counters.births;
        s.alive=true;
        return {id,s.life};
    }
    bool dirty(Key key,Dirty bits)
    {
        owner();
        if (bits==Dirty::none || (bits&Dirty::all)!=bits)
            throw std::invalid_argument("invalid record dirty bits");
        return notify(key,bits,false);
    }
    bool death(Key key)
    {
        owner();
        return notify(key,Dirty::all,true);
    }
    std::optional<Key> current(const Id& id) const
    {
        owner();
        auto it=slots.find(id);
        if (it==slots.end() || !it->second.alive) return std::nullopt;
        return Key{id,it->second.life};
    }
    // Borrowed until the next admission. A new lifetime cannot read an
    // earlier lifetime's row, even when both share one pending queue node.
    const Row* find(Key key) const
    {
        owner();
        auto it=slots.find(key.id);
        if (it==slots.end() || it->second.published!=key.life) return nullptr;
        return it->second.row.get();
    }
    // Admission may deliberately retain a stale footprint. Only clean
    // resources from this exact live generation can join a current pose.
    const Row* ready(Key key) const
    {
        owner();
        const auto it=slots.find(key.id);
        if (it==slots.end()) return nullptr;
        const auto& s=it->second;
        if (!s.alive || s.life!=key.life || s.published!=key.life || s.mask!=Dirty::none)
            return nullptr;
        return s.row.get();
    }
    bool pending(Key key) const
    {
        owner();
        auto it=slots.find(key.id);
        if (!key.life || it==slots.end()) return false;
        const auto& s=it->second;
        return s.mask!=Dirty::none && (s.life==key.life || s.published==key.life);
    }

    // read(Key,Dirty) rebuilds one complete row. nullopt confirms absence.
    // An exception leaves the current node queued. Earlier complete units
    // remain published. A read that causes another notification must not
    // consume that notification or publish a stale generation.
    template<class Read,class More=Continue,class Equal=Rewrite>
    Batch admit(Serial serial,std::size_t budget,Read&& read,More more={},Equal equal={})
    {
        Visit visit(*this);
        if (serial<=frame || serial<=completed)
            throw std::logic_error("repeated or expired record frame");
        frame=serial;
        ++display;
        if (age()>counters.maxAge) counters.maxAge=age();
        Batch batch;
        const auto count=budget<fifo.size() ? budget : fifo.size();
        while (batch.processed<count)
        {
            if (!more())
            {
                batch.deadline=true;
                break;
            }
            auto it=fifo.front();
            auto& s=it->second;
            const Key key{it->first,s.life};
            const bool readLive=s.alive && s.changed!=display;
            const auto mask=s.mask;
            auto next=readLive ? std::optional<Row>{read(key,mask)} : std::nullopt;
            const bool unchanged=next && s.changed!=display && s.row &&
                s.published==key.life && equal(*s.row,std::as_const(*next));
            if (s.changed==display)
            {
                // Late edits join the tail for next display. Also handles
                // edits to a later node while reading an earlier one.
                s.queuedAt=display;
                fifo.splice(fifo.end(),fifo,fifo.begin());
                ++batch.deferred;
            }
            else if (unchanged)
            {
                ++batch.unchanged;
                s.mask=Dirty::none;
                fifo.pop_front();
            }
            else
            {
                if (s.row && old.size()>=maxRetired)
                {
                    ++counters.pressure;
                    batch.pressure=true;
                    break;
                }
                auto row=next ? std::make_unique<const Row>(std::move(*next)) : nullptr;
                if (s.row)
                {
                    old.push_back({{key.id,s.published},s.row->bounds,frame});
                    --counters.live;
                    if (!row || s.published!=key.life) ++batch.removed;
                }
                fifo.pop_front();
                if (row)
                {
                    s.row=std::move(row);
                    s.published=key.life;
                    s.mask=Dirty::none;
                    ++counters.live;
                    ++batch.written;
                }
                else
                {
                    if (readLive) ++batch.absent;
                    slots.erase(it);
                }
            }
            ++batch.processed;
        }
        batch.pending=fifo.size();
        return batch;
    }

    // The owner supplies completion only after all views have consumed
    // changed footprints. Fence-ordered retirement requires no table walk.
    const std::deque<Retired>& retired() const { owner(); return old; }
    void collect(Serial done)
    {
        Visit visit(*this);
        if (done<completed) throw std::logic_error("record completion regressed");
        completed=done;
        while (!old.empty() && old.front().frame<=done) old.pop_front();
    }
    Stats stats() const
    {
        owner();
        auto out=counters;
        out.objects=slots.size();
        out.pending=fifo.size();
        out.retired=old.size();
        out.age=age();
        return out;
    }

    // Compare against a separately rebuilt producer row. Never repair or
    // enqueue here. Known pending work is not evidence of a missed setter.
    template<class Equal>
    Check check(Key key,const Row& expected,Equal&& equal) const
    {
        owner();
        auto it=slots.find(key.id);
        if (it==slots.end()) return Check::missing;
        const auto& s=it->second;
        if (!s.alive || s.life!=key.life) return Check::stale;
        if (s.mask!=Dirty::none) return Check::pending;
        return equal(*s.row,expected) ? Check::match : Check::different;
    }

    // A forward sweep cannot discover silent destruction. Scan the inverse
    // direction with a persistent key cursor. Even pending slots cost one
    // visit, and a disappearing cursor never invalidates the traversal.
    template<class Callback>
    std::size_t reverse(std::size_t budget,Callback&& compare)
    {
        Visit visit(*this);
        const auto count=budget<slots.size() ? budget : slots.size();
        auto it=cursor ? slots.upper_bound(*cursor) : slots.begin();
        for (std::size_t i=0;i<count;++i)
        {
            if (it==slots.end()) it=slots.begin();
            const auto& s=it->second;
            if (s.mask==Dirty::none) compare(Key{it->first,s.published},*s.row);
            cursor=it->first;
            ++it;
        }
        return count;
    }
};
} // namespace render::records
