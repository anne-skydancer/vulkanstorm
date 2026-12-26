// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>

namespace llmeshdelivery
{
// Independent limits. A large copy may consume one frame's admission budget,
// but cannot prevent outstanding instance notifications from progressing.
struct Budget
{
    static constexpr std::size_t bytesPerFrame = 8 * 1024 * 1024;
    static constexpr std::size_t assetsPerFrame = 64;
    static constexpr std::size_t waitersPerFrame = 256;
    static constexpr std::size_t scoresPerFrame = 4096;
    static constexpr std::size_t requestsPerFrame = 2048;
    static constexpr std::size_t scoresPerRequest = 64;

    std::size_t bytes = bytesPerFrame;
    std::size_t assets = assetsPerFrame;

    bool admit(std::size_t cost)
    {
        // A single indivisible oversize asset must eventually get through.
        if (!assets || (cost > bytes && assets != assetsPerFrame)) return false;
        bytes -= std::min(cost, bytes);
        --assets;
        return true;
    }
};

// Preserve the repository's success-before-failure rule across a yield.
// Snapshot counts, not containers. New successes cannot indefinitely hold
// back failures that were already waiting when the batch started.
struct Batch
{
    std::size_t ready = 0;
    std::size_t missing = 0;

    void begin(std::size_t successes, std::size_t failures)
    {
        if (ready || missing) return;
        ready = successes;
        missing = failures;
    }
};

using Serial = std::uint64_t;

// A completion covers exactly the registrations outstanding when the result
// was accepted. A later request, including reuse of a destroyed object or
// recreation of the asset entry itself, receives a new repository serial.
struct Range
{
    Serial first = 0;
    Serial last = 0;
    explicit operator bool() const { return first != 0; }
};

// The reverse index allows removal on detach without a walk. The serial
// index provides FIFO progress without retaining iterators across frames.
// LOD waiters are main-thread only. The header worker can start a skin
// prefetch under the same repository mutex used by skin registration.
template<class Handle>
class Waiters
{
public:
    // A success for an immutable asset is reusable. A failed transfer can
    // only release the registrations sharing that transfer, including when
    // the entire entry was erased and recreated while the reply was queued.
    Serial demand() const { return mDemand; }
    bool acceptsFailure(Serial demand) const { return demand && demand == mDemand; }
    Serial prefetch(Serial& counter)
    {
        if (!mDemand) mDemand = ++counter;
        return mDemand;
    }

    bool add(const Handle& handle, Serial& counter)
    {
        auto entry = mByHandle.try_emplace(handle, 0);
        if (!entry.second) return false;
        entry.first->second = ++counter;
        mBySerial.emplace(counter, handle);
        if (!mDemand) mDemand = counter;
        return true;
    }

    void erase(const Handle& handle)
    {
        const auto pos = mByHandle.find(handle);
        if (pos == mByHandle.end()) return;
        mBySerial.erase(pos->second);
        mByHandle.erase(pos);
        if (!pending()) mDemand = 0;
    }

    bool empty() const { return mBySerial.empty(); }

    bool contains(const Handle& handle) const { return mByHandle.find(handle) != mByHandle.end(); }

    bool awaiting(const Handle& handle) const
    {
        const auto pos = mByHandle.find(handle);
        return pos != mByHandle.end() && pos->second <= mPublished;
    }

    bool pending() const
    {
        return !empty() && mBySerial.rbegin()->first > mPublished;
    }

    Range publish()
    {
        mDemand = 0;
        const auto pos = mBySerial.upper_bound(mPublished);
        if (pos == mBySerial.end()) return {};
        mPublished = mBySerial.rbegin()->first;
        return {pos->first, mPublished};
    }

    // Consume before calling out. False includes cancellation of this entire
    // generation between visits. A newer generation cannot extend the range.
    bool take(Range& range, Handle& out)
    {
        auto pos = mBySerial.lower_bound(range.first);
        if (pos == mBySerial.end() || pos->first > range.last)
        {
            range = {};
            return false;
        }
        out = pos->second;
        mByHandle.erase(out);
        pos = mBySerial.erase(pos);
        if (pos == mBySerial.end() || pos->first > range.last) range = {};
        else range.first = pos->first;
        return true;
    }

    // Score only a bounded prefix. Additions get larger serials, so a busy
    // asset cannot force a restart at its first instance each frame.
    template<class Visit>
    bool visitPending(Serial& cursor, std::size_t& remaining, Visit visit) const
    {
        auto pos = mBySerial.upper_bound(std::max(cursor, mPublished));
        while (pos != mBySerial.end() && remaining)
        {
            --remaining;
            cursor = pos->first;
            visit(pos->second);
            ++pos;
        }
        return pos == mBySerial.end();
    }

private:
    std::map<Handle, Serial> mByHandle;
    std::map<Serial, Handle> mBySerial;
    Serial mPublished = 0;
    Serial mDemand = 0;
};

// Bound both the number of requests inspected and the score work inside
// each request. Preserve FIFO when everything fits, and the original score
// comparator for the admitted window otherwise. No vector front erasures.
template<class Queue, class Compare, class Expired, class Cancel>
std::size_t prioritize(Queue& requests, std::size_t slots, Compare compare, Expired expired, Cancel cancel)
{
    if (!slots || requests.empty()) return 0;
    if (requests.size() <= slots) return requests.size();
    const auto limit = std::min(requests.size(), Budget::requestsPerFrame);
    std::size_t remaining = Budget::scoresPerFrame;
    std::size_t window = 0;
    for (std::size_t n = 0; n < limit && remaining && (!n || !expired()); ++n)
    {
        auto& request = requests[window];
        if (!request->hasTrackedData())
        {
            cancel(*request);
            if (window) std::swap(requests.front(), request);
            requests.pop_front();
            continue;
        }
        // A very popular mesh still contributes its best score so far,
        // without monopolizing this interval's entire scoring budget.
        const auto allowance = std::min(remaining, Budget::scoresPerRequest);
        auto left = allowance;
        request->checkScore(left);
        remaining -= allowance - left;
        ++window;
    }
    const auto count = std::min(slots, window);
    std::partial_sort(requests.begin(), requests.begin() + count, requests.begin() + window, compare);
    return count;
}
}
