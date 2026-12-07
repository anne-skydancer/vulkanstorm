// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Single-producer single-consumer ring of stereo float frames. The session thread writes, the SoLoud
// voice (device thread) reads. No locks, no allocation after construction. The two counters grow
// without wrapping (64 bit); the slot is the counter masked with the capacity.

#ifndef LL_MUSICRING_H
#define LL_MUSICRING_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

class LLMusicRing
{
public:
    // The capacity is rounded up to a power of two
    explicit LLMusicRing(size_t min_frames)
    {
        size_t capacity = 16;
        while (capacity < min_frames)
        {
            capacity <<= 1;
        }
        mCapacity = capacity;
        mMask = capacity - 1;
        mData.reset(new float[capacity * 2]());
    }

    LLMusicRing(const LLMusicRing&) = delete;
    LLMusicRing& operator=(const LLMusicRing&) = delete;

    size_t capacityFrames() const { return mCapacity; }

    // Producer side. Writes as many of the frames as fit; returns that count.
    size_t write(const float* interleaved, size_t frames)
    {
        const uint64_t head = mHead.load(std::memory_order_relaxed);
        const uint64_t tail = mTail.load(std::memory_order_acquire);
        const size_t room = mCapacity - static_cast<size_t>(head - tail);
        const size_t count = frames < room ? frames : room;
        if (count)
        {
            const size_t slot = static_cast<size_t>(head & mMask);
            const size_t first = (mCapacity - slot) < count ? (mCapacity - slot) : count;
            std::memcpy(mData.get() + slot * 2, interleaved, first * 2 * sizeof(float));
            if (count > first)
            {
                std::memcpy(mData.get(), interleaved + first * 2, (count - first) * 2 * sizeof(float));
            }
            mHead.store(head + count, std::memory_order_release);
        }
        return count;
    }

    size_t writableFrames() const
    {
        return mCapacity - static_cast<size_t>(mHead.load(std::memory_order_relaxed) - mTail.load(std::memory_order_acquire));
    }

    // Consumer side. Reads up to the requested frames; returns that count.
    size_t read(float* interleaved, size_t frames)
    {
        const uint64_t tail = mTail.load(std::memory_order_relaxed);
        const uint64_t head = mHead.load(std::memory_order_acquire);
        const size_t have = static_cast<size_t>(head - tail);
        const size_t count = frames < have ? frames : have;
        if (count)
        {
            const size_t slot = static_cast<size_t>(tail & mMask);
            const size_t first = (mCapacity - slot) < count ? (mCapacity - slot) : count;
            std::memcpy(interleaved, mData.get() + slot * 2, first * 2 * sizeof(float));
            if (count > first)
            {
                std::memcpy(interleaved + first * 2, mData.get(), (count - first) * 2 * sizeof(float));
            }
            mTail.store(tail + count, std::memory_order_release);
        }
        return count;
    }

    size_t readableFrames() const
    {
        return static_cast<size_t>(mHead.load(std::memory_order_acquire) - mTail.load(std::memory_order_relaxed));
    }

private:
    size_t mCapacity = 0;
    size_t mMask = 0;
    std::unique_ptr<float[]> mData;
    alignas(64) std::atomic<uint64_t> mHead{0};
    alignas(64) std::atomic<uint64_t> mTail{0};
};

#endif // LL_MUSICRING_H
