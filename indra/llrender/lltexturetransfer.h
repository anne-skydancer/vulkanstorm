// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <utility>

namespace render::texture
{
// The display owns every packet, including its payload and any GL objects.
// The worker borrows a stable address only until its task returns. It never
// has to post a second job to a possibly closed main queue to release a ref.
struct Bytes
{
    std::uint64_t cpu;
    std::uint64_t gpu;
};

enum class Admission { submitted, busy, fallback };

template<class Packet>
class Transfers
{
    struct Entry
    {
        Bytes cost;
        std::future<bool> completion;
        bool ok = false;
        Packet packet;

        template<class... Args>
        Entry(Bytes bytes, Args&&... args)
            : cost(bytes), packet(std::forward<Args>(args)...) {}
    };

    const std::size_t mLimit;
    const Bytes mCapacity;
    Bytes mUsed{};
    std::deque<Entry> mPending;

public:
    Transfers(std::size_t slots, Bytes capacity) : mLimit(slots), mCapacity(capacity) {}
    Transfers(const Transfers&) = delete;
    Transfers& operator=(const Transfers&) = delete;
    ~Transfers() { shutdown(); }

    std::size_t size() const { return mPending.size(); }
    Bytes reserved() const { return mUsed; }
    bool full() const { return size() == mLimit; }

    // Reserve before materializing the packet. A request bigger than the
    // entire staging pool needs the existing single-image display route.
    template<class Queue, class... Args>
    Admission submit(Queue* queue, Bytes bytes, Args&&... args)
    {
        if (!queue || !mLimit || bytes.cpu > mCapacity.cpu || bytes.gpu > mCapacity.gpu)
            return Admission::fallback;
        if (full() || bytes.cpu > mCapacity.cpu - mUsed.cpu || bytes.gpu > mCapacity.gpu - mUsed.gpu)
            return Admission::busy;

        auto& item = mPending.emplace_back(bytes, std::forward<Args>(args)...);
        try
        {
            auto task = std::make_shared<std::packaged_task<bool()>>(
                [packet = &item.packet]() { return packet->run(); });
            item.completion = task->get_future();
            if (!queue->tryPost([task]() { (*task)(); }))
            {
                mPending.pop_back();
                return Admission::fallback;
            }
        }
        catch (...)
        {
            mPending.pop_back();
            throw;
        }
        mUsed.cpu += bytes.cpu;
        mUsed.gpu += bytes.gpu;
        return Admission::submitted;
    }

    // FIFO presentation. An unfinished GPU fence or partially consumed
    // batch keeps both reservations. No waiting in the display loop.
    template<class Accept>
    bool consume(Accept&& accept)
    {
        if (mPending.empty()) return false;
        auto& item = mPending.front();
        if (item.completion.valid())
        {
            if (item.completion.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return false;
            try { item.ok = item.completion.get(); }
            catch (...) { item.ok = false; } // failed work or a dropped job
        }
        if (!accept(item.packet, item.ok)) return false;
        mUsed.cpu -= item.cost.cpu;
        mUsed.gpu -= item.cost.gpu;
        mPending.pop_front();
        return true;
    }

    // Only the owner may drain. Called before destroying the cache or GL
    // context. No task depends on a reply or on display-thread progress.
    template<class Cancel>
    void shutdown(Cancel&& cancel)
    {
        for (auto& item : mPending)
        {
            if (item.completion.valid()) item.completion.wait();
            cancel(item.packet);
        }
        mPending.clear();
        mUsed = {};
    }
    void shutdown() { shutdown([](Packet&) {}); }
};

// Each stage borrows unused time from earlier work. An exhausted stage
// gets one indivisible operation, never another percentage of the frame.
class Slice
{
    const float mSeconds;
public:
    explicit Slice(float seconds) : mSeconds(seconds > 0.f ? seconds : 0.f) {}
    float remaining(float elapsed, float fraction = 1.f) const
    {
        const float left = mSeconds * fraction - elapsed;
        return left > 0.f ? left : 0.f;
    }
    static std::size_t reclaimMinimum(std::size_t pending)
    {
        // Keep emergency relief even after expiry, bounded on a large burst.
        return 5 + (pending > 540 ? 540 : pending) / 20;
    }
};
}
