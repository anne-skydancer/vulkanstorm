// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "m5_stall.h"

namespace render_extract::m5::teardown
{
// Only the DisableSimulator handler opens an event. Times partition the
// existing frame, leaving the inclusive network budget and lifetimes alone.
enum class Step : unsigned
{
    dispatch, unlink, notify, water, scan, stale, mark, neighbors, walk,
    compact, land, poll, partitions, cache, release, circuit, count
};

struct Event
{
    std::array<StallTick,static_cast<unsigned>(Step::count)> ns{};
    StallTick start{}, previous{}, wall{}, nested{};
    std::uint64_t mapSize{}, stale{}, residual{}, objects{}, dead{}, remaining{};
    Step current=Step::dispatch;
    bool removed{};
    void change(Step next,StallTick now=stallNow()) noexcept
    {
        ns[static_cast<unsigned>(current)]+=now-previous;
        current=next;
        previous=now;
    }
};

struct Batch
{
    std::array<Event,8> events{};
    Event* active{};
    unsigned size{}, omitted{};
    Event* begin(StallTick now) noexcept
    {
        auto* parent=active;
        if (parent) parent->change(parent->current,now);
        if (size==events.size())
        {
            ++omitted;
            active=nullptr;
        }
        else
        {
            active=&events[size++];
            *active={};
            active->start=active->previous=now;
        }
        return parent;
    }
    void end(Event* parent,StallTick now) noexcept
    {
        if (active)
        {
            active->change(active->current,now);
            active->wall=now-active->start;
        }
        if (parent)
        {
            parent->nested+=now-parent->previous;
            parent->previous=now;
        }
        active=parent;
    }
};

// Owned by the display on its own thread. Null outside an active world frame.
Batch* batch() noexcept;

class Dispatch final
{
    Batch* const log=batch();
    Event* const parent=log ? log->begin(stallNow()) : nullptr;
public:
    Dispatch()=default;
    Dispatch(const Dispatch&)=delete;
    Dispatch& operator=(const Dispatch&)=delete;
    ~Dispatch() { if (log) log->end(parent,stallNow()); }
};

inline Event* step(Step next) noexcept
{
    auto* log=batch();
    auto* event=log ? log->active : nullptr;
    if (event) event->change(next);
    return event;
}
}
