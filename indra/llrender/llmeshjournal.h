// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmeshcounters.h"
#include "llmeshstore.h"
#include "llmeshslabs.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The pure parts of the Area 5 scene journal, free of viewer types so that they can be tested on their own.
namespace render::mesh
{
enum Dirty : std::uint32_t
{
    kDirtyPlacement = 1u << 0,
    kDirtyLook      = 1u << 1,
    kDirtyMesh      = 1u << 2,
    kDirtyFace      = 1u << 3, // one face's Look only (texture animation): the face index is kept by the owner
};

struct MeshWork
{
    // Refused: tried and failed (retried behind the others, counted). Deferred: not tried yet (the drawable has not
    // finished its rebuild); costs no attempt and is retried at once.
    // Full: the store has no room; the entry is parked until the store frees something or its own content changes (F4).
    enum Result : std::uint8_t { Done, Refused, Deferred, Full } result{Done};
    std::uint64_t bytes{}; // device bytes the upload used, charged against the frame's budget
};

struct DrainBudget
{
    std::size_t uploads{8};
    std::uint64_t bytes{4ull << 20};
    std::size_t visits{512}; // asset visits per frame, including the cheap ones that only take a reference
    std::uint64_t generation{}; // the store's free generation: parked entries wake only when it changes
};

struct DrainStats
{
    std::size_t changed{};     // entries whose rows were brought up to date
    std::size_t uploads{};     // asset uploads done
    std::size_t refused{};     // asset uploads refused (retried on a later frame)
    std::size_t deferredRebuild{}; // asset visits that waited for the drawable to finish its rebuild
    std::size_t deferred{};    // asset uploads left waiting by the budget
    std::size_t waiting{};     // asset uploads still waiting at the end (parked ones included)
    std::size_t parked{};      // of those, parked because the store is full
    std::size_t parkedNow{};   // entries newly parked in this drain
};

// What changed since the last display, and in what order the assets wait.
//
// Work is proportional to what changed: mark() adds an entry once, and drain() visits only the entries
// that were marked since the last drain plus at most `uploads` waiting assets. Placement and look rows of
// every changed entry are brought up to date at once, whatever the asset backlog is (H13): the budget limits
// asset uploads only, never the freshness of a transform, a visibility change or a death.
template<class Id>
class Journal final
{
    struct Entry
    {
        std::uint32_t bits{};
        bool queued{};
        bool waiting{};
        bool parked{};
    };

    std::unordered_map<Id, Entry> mEntries;
    std::vector<Id> mChanged;
    std::deque<Id> mWaiting;
    std::vector<Id> mParked;
    std::uint64_t mParkGeneration{};
    std::size_t mParkedCount{};
    Counters& mCounters;

public:
    explicit Journal(Counters& counters) : mCounters(counters) {}

    void mark(Id id, std::uint32_t bits)
    {
        Entry& e = mEntries[id];
        e.bits |= bits;
        if (!e.queued)
        {
            e.queued = true;
            mChanged.push_back(id);
        }
    }

    // The object is gone: its entry leaves at once; stale queue slots are skipped when they come up.
    void forget(Id id)
    {
        const auto it = mEntries.find(id);
        if (it != mEntries.end())
        {
            if (it->second.parked)
            {
                --mParkedCount;
            }
            mEntries.erase(it);
        }
    }

    bool known(Id id) const { return mEntries.find(id) != mEntries.end(); }
    std::size_t waitingCount() const noexcept { return mWaiting.size() + mParkedCount; }
    std::size_t parkedCount() const noexcept { return mParkedCount; }
    std::size_t pendingCount() const noexcept { return mChanged.size(); }

    // rows(id, bits): bring the placement/look rows of `id` up to date. mesh(id): upload the asset, returns MeshWork.
    template<class Rows, class Mesh>
    DrainStats drain(const DrainBudget& budget, Rows&& rows, Mesh&& mesh)
    {
        DrainStats stats;
        if (mParkedCount && budget.generation != mParkGeneration)
        {
            for (const Id id : mParked)
            {
                auto pit = mEntries.find(id);
                if (pit != mEntries.end() && pit->second.parked)
                {
                    pit->second.parked = false;
                    mWaiting.push_back(id);
                }
            }
            mParked.clear();
            mParkedCount = 0;
        }
        std::vector<Id> changed;
        changed.swap(mChanged);
        for (const Id id : changed)
        {
            auto it = mEntries.find(id);
            if (it == mEntries.end())
            {
                continue;
            }
            Entry& e = it->second;
            e.queued = false;
            const std::uint32_t rowBits = e.bits & (kDirtyPlacement | kDirtyLook | kDirtyFace);
            e.bits &= ~(kDirtyPlacement | kDirtyLook | kDirtyFace);
            if (e.bits & kDirtyMesh && e.parked)
            {
                e.parked = false; // its own content changed: try it again at once
                --mParkedCount;
                mWaiting.push_back(id);
            }
            if (e.bits & kDirtyMesh && !e.waiting)
            {
                e.waiting = true;
                mWaiting.push_back(id);
            }
            if (rowBits)
            {
                ++stats.changed;
                rows(id, rowBits);
            }
        }
        changed.clear();
        mChanged.swap(changed); // keep the capacity

        std::size_t attempts = 0; // visits that built or tried to build a slice
        std::size_t visits = 0;
        std::uint64_t bytes = 0;
        std::size_t rounds = mWaiting.size();
        while (rounds-- && !mWaiting.empty())
        {
            if (attempts >= budget.uploads || visits >= budget.visits || (attempts > 0 && bytes >= budget.bytes))
            {
                break; // the first upload of a frame is always allowed, so a huge asset cannot starve
            }
            const Id id = mWaiting.front();
            mWaiting.pop_front();
            auto it = mEntries.find(id);
            if (it == mEntries.end() || !it->second.waiting)
            {
                continue; // stale slot
            }
            ++visits;
            const MeshWork work = mesh(id);
            bytes += work.bytes;
            if (work.result == MeshWork::Full)
            {
                it = mEntries.find(id);
                if (it != mEntries.end())
                {
                    it->second.parked = true;
                    mParked.push_back(id);
                    ++mParkedCount;
                    ++stats.parkedNow;
                    mCounters.bump(Counter::arrivalRefused);
                }
                mParkGeneration = budget.generation;
                ++stats.refused;
                break; // no room: no further uploads this frame
            }
            if (work.result == MeshWork::Deferred)
            {
                mWaiting.push_back(id);
                ++stats.deferredRebuild;
                mCounters.bump(Counter::arrivalWaitsForRebuild);
                continue;
            }
            // A visit that only took a reference on a resident slice is cheap and does not use the upload budget (F5).
            if (work.bytes > 0 || work.result == MeshWork::Refused)
            {
                ++attempts;
            }
            it = mEntries.find(id); // the callback may have forgotten the entry
            if (work.result == MeshWork::Done)
            {
                if (it != mEntries.end())
                {
                    it->second.waiting = false;
                    it->second.bits &= ~kDirtyMesh;
                }
                ++stats.uploads;
            }
            else
            {
                mWaiting.push_back(id); // retried on a later frame, behind the others
                ++stats.refused;
                mCounters.bump(Counter::arrivalRefused);
            }
        }
        stats.parked = mParkedCount;
        stats.waiting = mWaiting.size() + mParkedCount;
        stats.deferred = mWaiting.size() > stats.refused + stats.deferredRebuild ? mWaiting.size() - stats.refused - stats.deferredRebuild : 0;
        mCounters.bump(Counter::arrivalDeferred, stats.deferred);
        return stats;
    }
};

// Reverse subscribers by key (H15): which ids depend on a shared asset (a glTF base material, a media
// texture). Resolving the asset dirties every subscriber, and a dead id leaves every list it was in.
template<class Key, class Id, class Hash = std::hash<Key>>
class SubscriberIndex final
{
    std::unordered_map<Key, std::unordered_set<Id>, Hash> mByKey;
    std::unordered_map<Id, std::vector<Key>> mKeys;

public:
    // Replaces the subscriptions of `id`.
    void set(Id id, std::span<const Key> keys)
    {
        remove(id);
        if (keys.empty())
        {
            return;
        }
        auto& mine = mKeys[id];
        for (const Key& k : keys)
        {
            if (mByKey[k].insert(id).second)
            {
                mine.push_back(k);
            }
        }
    }

    void remove(Id id)
    {
        auto it = mKeys.find(id);
        if (it == mKeys.end())
        {
            return;
        }
        for (const Key& k : it->second)
        {
            auto b = mByKey.find(k);
            if (b != mByKey.end())
            {
                b->second.erase(id);
                if (b->second.empty())
                {
                    mByKey.erase(b);
                }
            }
        }
        mKeys.erase(it);
    }

    template<class F>
    std::size_t forEach(const Key& key, F&& fn) const
    {
        auto b = mByKey.find(key);
        if (b == mByKey.end())
        {
            return 0;
        }
        for (const Id& id : b->second)
        {
            fn(id);
        }
        return b->second.size();
    }

    std::size_t keyCount() const noexcept { return mByKey.size(); }
    std::size_t idCount() const noexcept { return mKeys.size(); }
};

// H18: a fixed caster that moved or changed leaves a lamp shadow behind unless the box it left is dirtied
// as well as the box it entered; a retired caster dirties the box it left.
template<class Box, class Push>
bool invalidateCasterBounds(const std::optional<Box>& before, const std::optional<Box>& after, bool changed, Push&& push)
{
    if (!changed && after.has_value() == before.has_value())
    {
        return false;
    }
    if (before)
    {
        push(*before);
    }
    if (after)
    {
        push(*after);
    }
    return before || after;
}

// One binding per consuming face: the slice it draws and the rows it reads. Readiness is not stored here
// or anywhere else: it is a question put to the tables that own the rows (A5). Consumers keep an Id, never a copy.
struct Binding
{
    Handle slice{};
    slabs::RowRef placement{};
    slabs::RowRef look{};
};

class BindingTable final
{
public:
    struct Id
    {
        std::uint32_t index{};
        std::uint32_t gen{};
        explicit constexpr operator bool() const noexcept { return gen != 0; }
        auto operator<=>(const Id&) const = default;
    };

private:
    struct Slot
    {
        Binding binding{};
        std::uint32_t gen{};
        bool used{};
    };
    std::vector<Slot> mSlots;
    std::vector<std::uint32_t> mFree;

public:
    Id add(const Binding& b)
    {
        if (!mFree.empty())
        {
            const std::uint32_t i = mFree.back();
            mFree.pop_back();
            mSlots[i].binding = b;
            mSlots[i].used = true;
            return {i, mSlots[i].gen};
        }
        mFree.reserve(mSlots.size() + 1); // remove() must not allocate
        mSlots.push_back({b, 1, true});
        return {static_cast<std::uint32_t>(mSlots.size() - 1), 1};
    }

    void remove(Id id) noexcept
    {
        if (Slot* s = slot(id))
        {
            s->used = false;
            if (++s->gen == 0) s->gen = 1;
            mFree.push_back(id.index); // capacity: the slot vector never exceeds what was added
        }
    }

    const Binding* get(Id id) const noexcept
    {
        const Slot* s = id.index < mSlots.size() ? &mSlots[id.index] : nullptr;
        return (s && s->used && s->gen == id.gen) ? &s->binding : nullptr;
    }

    Binding* get(Id id) noexcept
    {
        return slot(id) ? &slot(id)->binding : nullptr;
    }

    // A binding is ready only when its slice is resident and both rows have been copied.
    template<class StoreT, class PlacementTable, class LookTable>
    bool ready(Id id, const StoreT& store, const PlacementTable& placements, const LookTable& looks) const noexcept
    {
        const Binding* b = get(id);
        return b && store.find(b->slice) && placements.published(b->placement) && looks.published(b->look);
    }

    std::size_t size() const noexcept { return mSlots.size() - mFree.size(); }

private:
    Slot* slot(Id id) noexcept
    {
        Slot* s = id.index < mSlots.size() ? &mSlots[id.index] : nullptr;
        return (s && s->used && s->gen == id.gen) ? s : nullptr;
    }
};
} // namespace render::mesh
