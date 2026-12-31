// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
#pragma once

#include <chrono>
#include <cstdint>
#include <list>
#include <unordered_map>

// Main-thread cache of returned vertex and index buffers. Each size class
// owns stable list nodes. A second, non-owning FIFO orders those same nodes
// by return time across all classes, even across a hash table rehash.
// Taking a cache hit unlinks it from both orders in constant time.
class LLBufferRetirement
{
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto lifetime = std::chrono::seconds(5);
    static constexpr auto budget = std::chrono::milliseconds(1);
    static constexpr std::uint64_t byteLimit = 16 * 1024 * 1024;

    struct Buffer
    {
        std::uint8_t* data;
        std::uint32_t name;
        std::uint32_t size;
        bool index;
    };

    LLBufferRetirement() = default;
    LLBufferRetirement(const LLBufferRetirement&) = delete;
    LLBufferRetirement& operator=(const LLBufferRetirement&) = delete;

    void put(Buffer buffer, Clock::time_point now)
    {
        auto& bucket = mPools[buffer.index][buffer.size];
        auto& node = bucket.emplace_back(Node{buffer, now, mNewest});
        if (mNewest)
        {
            mNewest->next = &node;
        }
        else
        {
            mOldest = &node;
        }
        mNewest = &node;
        mBytes += buffer.size;
    }

    bool take(bool index, std::uint32_t size, Buffer& result)
    {
        auto& pool = mPools[index];
        auto it = pool.find(size);
        if (it == pool.end())
        {
            return false;
        }
        auto& bucket = it->second;
        auto& node = bucket.front();
        result = node.buffer;
        if (node.prev)
        {
            node.prev->next = node.next;
        }
        else
        {
            mOldest = node.next;
        }
        if (node.next)
        {
            node.next->prev = node.prev;
        }
        else
        {
            mNewest = node.prev;
        }
        mBytes -= size;
        bucket.pop_front();
        if (bucket.empty())
        {
            pool.erase(it);
        }
        return true;
    }

    std::uint64_t bytes() const { return mBytes; }

    Clock::duration oldestAge(Clock::time_point now) const
    {
        return mOldest ? now - mOldest->returned : Clock::duration::zero();
    }

    // One slow free can overrun the deadline. Admit an oversized head on
    // its own so no size class can starve. Unprocessed nodes stay reusable.
    template<class Now, class Release>
    void retire(Now now, Release release)
    {
        const auto start = now();
        std::uint64_t bytes = 0;
        while (oldestAge(start) > lifetime)
        {
            if (bytes && (bytes + mOldest->buffer.size > byteLimit || now() - start >= budget))
            {
                break;
            }
            bytes += mOldest->buffer.size;
            release(popOldest());
        }
    }

    template<class Release>
    void drain(Release release)
    {
        while (mOldest)
        {
            release(popOldest());
        }
    }

private:
    struct Node
    {
        Buffer buffer;
        Clock::time_point returned;
        Node* prev;
        Node* next = nullptr;
    };

    Buffer popOldest()
    {
        // The global head is also the head of its size class.
        Buffer result{};
        take(mOldest->buffer.index, mOldest->buffer.size, result);
        return result;
    }

    std::unordered_map<std::uint32_t, std::list<Node>> mPools[2];
    Node* mOldest = nullptr;
    Node* mNewest = nullptr;
    std::uint64_t mBytes = 0;
};
