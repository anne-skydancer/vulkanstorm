// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <iterator>
#include <list>
#include <unordered_map>
#include <utility>

// Least recently used first when trimming. The owner serializes access, including reads.
template <class Key, class Value>
class LLMeshMetadataCache
{
    using Entries = std::list<std::pair<Key, Value>>;

public:
    using iterator = typename Entries::iterator;
    using const_iterator = iterator;

    LLMeshMetadataCache() = default;
    LLMeshMetadataCache(const LLMeshMetadataCache&) = delete;
    LLMeshMetadataCache& operator=(const LLMeshMetadataCache&) = delete;

    iterator end() const { return mEntries.end(); }
    std::size_t size() const { return mIndex.size(); }

    iterator find(const Key& key) const
    {
        const auto it = mIndex.find(key);
        if (it == mIndex.end()) return end();
        mEntries.splice(mEntries.begin(), mEntries, it->second);
        return it->second;
    }

    iterator tryEmplace(const Key& key, Value value)
    {
        auto [index, inserted] = mIndex.try_emplace(key, mEntries.end());
        if (!inserted)
        {
            mEntries.splice(mEntries.begin(), mEntries, index->second);
            return index->second;
        }
        try
        {
            mEntries.emplace_front(key, std::move(value));
        }
        catch (...)
        {
            mIndex.erase(index);
            throw;
        }
        return index->second = mEntries.begin();
    }

    void clear()
    {
        mIndex.clear();
        mEntries.clear();
    }

    template <class OverBudget, class IsPinned, class OnEvict>
    void trim(std::size_t scan_limit, OverBudget over_budget, IsPinned is_pinned, OnEvict on_evict)
    {
        // Put pins aside so one long-lived object can't prevent progress. Bound
        // the total work, including checks of pins, regardless of cache size.
        Entries pinned;
        while (scan_limit && !mEntries.empty() && over_budget())
        {
            --scan_limit;
            const auto it = std::prev(mEntries.end());
            if (is_pinned(it->first, it->second))
            {
                pinned.splice(pinned.begin(), mEntries, it);
                continue;
            }
            on_evict(it->second);
            mIndex.erase(it->first);
            mEntries.erase(it);
        }
        mEntries.splice(mEntries.begin(), pinned);
    }

private:
    mutable Entries mEntries;
    std::unordered_map<Key, iterator> mIndex;
};
