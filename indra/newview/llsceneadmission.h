// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <chrono>
#include <cstdint>

namespace llscene
{
// Stack-owned by the caller of every region in an update. A failed
// creation costs the same slot as a successful one. No tokens carry over
// a login, teleport or transfer of a local ID to another object.
class Admission final
{
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    Admission(int count, Time deadline) : mRemaining(count), mDeadline(deadline) {}
    Admission(const Admission&) = delete;
    Admission& operator=(const Admission&) = delete;

    bool unlimited() const noexcept { return mRemaining < 0; }
    bool open(Time now = Clock::now()) const noexcept
    {
        return unlimited() || (mRemaining > 0 && now < mDeadline);
    }
    bool take(Time now = Clock::now()) noexcept
    {
        if (!open(now)) return false;
        if (!unlimited()) --mRemaining;
        return true;
    }

    // Spend at most a third of the remaining window gathering candidates.
    // Always retain a creation window even when a group has many children.
    Time scanEnd(Time now = Clock::now()) const noexcept
    {
        return unlimited() ? Time::max() : now + (mDeadline - now) / 3;
    }

    bool full(std::size_t candidates) const noexcept
    {
        return !unlimited() && candidates >= static_cast<std::size_t>(mRemaining);
    }

    static bool neighbourFirst(std::uint32_t frame) noexcept { return frame % 4 == 3; }

private:
    int mRemaining;
    const Time mDeadline;
};

// New, initially invisible geometry may wait for a later display. Pose,
// removals and replacements of visible geometry cannot be deferred. Rotate
// blocked work after one visit and leave reentrant appends for next time.
template<class List, class Urgent, class Ready, class Update>
void deliver(List& queue, Urgent urgent, Ready ready, Update update)
{
    List blocked;
    auto next = queue.begin();
    for (auto left = queue.size(); left != 0 && next != queue.end(); --left)
    {
        const auto current = next++;
        if (!urgent(*current) && !ready()) continue;
        if (update(*current))
        {
            queue.erase(current);
        }
        else
        {
            blocked.splice(blocked.end(), queue, current);
        }
    }
    queue.splice(queue.end(), blocked);
}
}
