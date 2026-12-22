// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmemoryledger.h"
#include "llmeshcounters.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <type_traits>
#include <vector>

// Persistent device-local record tables (Placement, Look) and the staging ring that fills them.
//
// A row table keeps no CPU copy of its rows. The owner of a row says when it changed (markDirty) and, at the
// one publication point of a display, supplies the current row straight into the staging memory (fill).
// The dirty rows are copied in contiguous spans with glCopyNamedBufferSubData-style copies before whichever
// view runs first. When the ring cannot take them all, the rest stay dirty and are published on a later
// frame: a row is "published" only once its content has been copied, and consumers ask the table, never
// keep their own flag (A5).
namespace render::slabs
{
using Serial = std::uint64_t;
using Index = std::uint32_t;
using render::mesh::Counter;
using render::mesh::Counters;

struct RowRef
{
    Index slab{};
    Index row{};
    Index gen{};

    explicit constexpr operator bool() const noexcept { return gen != 0; }
    auto operator<=>(const RowRef&) const = default;
};

struct CopySpan
{
    std::uint32_t srcBuffer{};
    std::uint32_t dstBuffer{};
    std::size_t srcOffset{};
    std::size_t dstOffset{};
    std::size_t bytes{};
};

// The GPU side of the timeline: the last completed serial, and a bounded wait on a serial's fence.
class FenceSource
{
public:
    virtual ~FenceSource() = default;
    virtual Serial completed() noexcept = 0;
    // The serial the current display's fence will carry: a release made now was last read by that frame.
    virtual Serial pending() noexcept = 0;
    virtual bool wait(Serial serial, std::chrono::nanoseconds timeout) noexcept = 0;
};

inline constexpr std::chrono::nanoseconds kAdmissionWait = std::chrono::milliseconds(5);

// Memory of one persistently mapped ring: three slots, written by the CPU, read by copies.
struct RingMemory
{
    std::byte* base{};
    std::size_t slotBytes{};
    std::uint32_t buffer{};
    // Non-coherent mappings need an explicit flush of every written range (OpenGL 4.6 section 6.2).
    void (*flush)(void* user, std::size_t offset, std::size_t bytes) noexcept {};
    void* user{};
};

class UploadRing final
{
public:
    static constexpr std::size_t kSlots = 3;

    struct Slice
    {
        std::byte* cpu{};
        std::uint32_t buffer{};
        std::size_t offset{};
    };

private:
    RingMemory mMemory{};
    Counters* mCounters{};
    FenceSource* mFences{};
    Serial mLastUse[kSlots]{};
    std::size_t mSlot{kSlots - 1};
    std::size_t mUsed{};
    bool mChecked{};
    bool mWritable{};
    bool mWrote{};

public:
    void open(const RingMemory& memory, Counters& counters) noexcept
    {
        mMemory = memory;
        mCounters = &counters;
        mSlot = kSlots - 1;
        std::fill_n(mLastUse, kSlots, Serial{0});
    }

    bool isOpen() const noexcept { return mMemory.base != nullptr; }
    std::size_t slotBytes() const noexcept { return mMemory.slotBytes; }

    // Selects this frame's slot. Whether it is free is only checked, and waited for, when something needs it.
    void beginFrame(FenceSource& fences) noexcept
    {
        mFences = &fences;
        mSlot = (mSlot + 1) % kSlots;
        mUsed = 0;
        mChecked = false;
        mWritable = false;
        mWrote = false;
    }

    // A6: when the slot is still read by a frame in flight, wait on its fence for at most 5 ms and count it.
    // On timeout the caller carries its work to the next frame.
    bool ensureWritable(bool mayWait = true) noexcept
    {
        if (!isOpen() || !mFences)
        {
            return false;
        }
        if (mChecked)
        {
            return mWritable;
        }
        const Serial need = mLastUse[mSlot];
        if (need <= mFences->completed())
        {
            mChecked = true;
            mWritable = true;
        }
        else if (mayWait)
        {
            mChecked = true;
            mCounters->bump(Counter::ringWaited);
            mWritable = mFences->wait(need, kAdmissionWait) && need <= mFences->completed();
            if (!mWritable)
            {
                mCounters->bump(Counter::ringWaitTimedOut);
            }
        }
        return mWritable;
    }

    std::size_t largestFree(std::size_t alignment) const noexcept
    {
        if (!mWritable)
        {
            return 0;
        }
        const std::size_t a = std::max<std::size_t>(alignment, 1);
        const std::size_t aligned = (mUsed + a - 1) / a * a;
        return aligned >= mMemory.slotBytes ? 0 : mMemory.slotBytes - aligned;
    }

    std::optional<Slice> allocate(std::size_t bytes, std::size_t alignment) noexcept
    {
        if (!bytes || bytes > largestFree(alignment))
        {
            return std::nullopt;
        }
        const std::size_t a = std::max<std::size_t>(alignment, 1);
        const std::size_t aligned = (mUsed + a - 1) / a * a;
        mUsed = aligned + bytes;
        mWrote = true;
        const std::size_t offset = mSlot * mMemory.slotBytes + aligned;
        return Slice{mMemory.base + offset, mMemory.buffer, offset};
    }

    void flush(const Slice& slice, std::size_t bytes) noexcept
    {
        if (mMemory.flush && bytes)
        {
            mMemory.flush(mMemory.user, slice.offset, bytes);
        }
    }

    // The frame's last GPU read of this slot ends with the fence `serial`.
    void sealFrame(Serial serial) noexcept
    {
        if (mWrote)
        {
            mLastUse[mSlot] = serial;
        }
    }
};

struct PublishStats
{
    std::size_t rows{};
    std::size_t spans{};
    std::size_t bytes{};
    std::size_t carried{};
    std::size_t fromReserve{};
};

struct TableStats
{
    std::size_t slabs{};
    std::size_t liveRows{};
    std::size_t dirtyRows{};
    std::size_t retiringRows{};
};

struct NullSlabBackend
{
    std::uint32_t createBuffer(std::size_t) noexcept { return 1u; }
    void destroyBuffer(std::uint32_t) noexcept {}
    void copy(const CopySpan&) noexcept {}
};

template<class Row, MemoryDomain Domain, class Backend = NullSlabBackend>
class RowTable final
{
    static_assert(std::is_trivially_copyable_v<Row> && (sizeof(Row) % 16) == 0);

    static constexpr std::uint8_t kLive = 1, kDirty = 2, kPublished = 4, kQueued = 8;

    struct Slab
    {
        std::uint32_t buffer{};
        Index created{}; // rows handed out at least once (the high-water mark)
        std::vector<std::uint8_t> state;
        std::vector<Index> gen;
    };

    struct Pos
    {
        Index slab{};
        Index row{};
    };

    struct Retiring
    {
        Pos pos{};
        Serial last{};
    };

    MemoryLedger& mLedger;
    Counters& mCounters;
    Backend mBackend;
    const Index mRowsPerSlab;
    const Index mMaxSlabs;
    std::vector<Slab> mSlabs;
    std::vector<Pos> mFree;
    std::vector<Retiring> mRetiring;
    std::vector<Pos> mQueue;
    std::size_t mSorted{}; // the leading entries of mQueue are the rows carried over, already in (slab, row) order
    Serial mCompleted{};
    std::size_t mLive{};
    std::size_t mCreated{};

    // Every vector below is sized for the number of rows ever created, so release() and markDirty() never allocate.
    bool growBookkeeping(std::size_t created) noexcept
    {
        try
        {
            for (auto* v : {&mFree, &mQueue})
            {
                if (v->capacity() < created)
                {
                    v->reserve(std::max(created, v->capacity() * 2));
                }
            }
            if (mRetiring.capacity() < created)
            {
                mRetiring.reserve(std::max(created, mRetiring.capacity() * 2));
            }
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
        return true;
    }

    bool addSlab() noexcept
    {
        if (mSlabs.size() >= mMaxSlabs)
        {
            return false;
        }
        const std::size_t bytes = std::size_t(mRowsPerSlab) * sizeof(Row);
        auto reservation = mLedger.tryReserve(Domain, bytes);
        if (!reservation)
        {
            return false;
        }
        try
        {
            Slab slab;
            slab.state.assign(mRowsPerSlab, 0);
            slab.gen.assign(mRowsPerSlab, 0);
            mSlabs.reserve(mMaxSlabs);
            slab.buffer = mBackend.createBuffer(bytes);
            if (!slab.buffer)
            {
                return false;
            }
            reservation.commit();
            mSlabs.push_back(std::move(slab));
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
        return true;
    }

    bool valid(RowRef r) const noexcept
    {
        return r.gen != 0 && r.slab < mSlabs.size() && r.row < mRowsPerSlab &&
               (mSlabs[r.slab].state[r.row] & kLive) && mSlabs[r.slab].gen[r.row] == r.gen;
    }

    void enqueue(Pos p) noexcept
    {
        auto& st = mSlabs[p.slab].state[p.row];
        if (!(st & kQueued))
        {
            st |= kQueued;
            mQueue.push_back(p); // capacity: one entry per created row at most
        }
    }

public:
    RowTable(MemoryLedger& ledger, Counters& counters, Index rowsPerSlab, Index maxSlabs, Backend backend = {})
        : mLedger(ledger), mCounters(counters), mBackend(std::move(backend)),
          mRowsPerSlab(rowsPerSlab), mMaxSlabs(maxSlabs)
    {
    }

    ~RowTable() { close(); }

    RowTable(const RowTable&) = delete;
    RowTable& operator=(const RowTable&) = delete;

    Index rowsPerSlab() const noexcept { return mRowsPerSlab; }
    std::uint32_t buffer(Index slab) const noexcept { return slab < mSlabs.size() ? mSlabs[slab].buffer : 0u; }
    Backend& backend() noexcept { return mBackend; }

    // A new row is dirty and unpublished: nothing may bind it until publish() has copied it.
    RowRef acquire() noexcept
    {
        Pos p{};
        if (!mFree.empty())
        {
            p = mFree.back();
            mFree.pop_back();
        }
        else
        {
            if (mSlabs.empty() || mSlabs.back().created == mRowsPerSlab)
            {
                if (!addSlab())
                {
                    mCounters.bump(Counter::rowRefusedBudget);
                    return {};
                }
            }
            if (!growBookkeeping(mCreated + 1))
            {
                mCounters.bump(Counter::rowRefusedBudget);
                return {};
            }
            p = {static_cast<Index>(mSlabs.size() - 1), mSlabs.back().created++};
            ++mCreated;
        }
        auto& slab = mSlabs[p.slab];
        ++slab.gen[p.row];
        if (!slab.gen[p.row])
        {
            slab.gen[p.row] = 1;
        }
        slab.state[p.row] = static_cast<std::uint8_t>((slab.state[p.row] & kQueued) | kLive | kDirty);
        ++mLive;
        enqueue(p);
        return {p.slab, p.row, slab.gen[p.row]};
    }

    bool markDirty(RowRef r) noexcept
    {
        if (!valid(r))
        {
            mCounters.bump(Counter::rowStaleRef);
            return false;
        }
        mSlabs[r.slab].state[r.row] |= kDirty;
        enqueue({r.slab, r.row});
        return true;
    }

    // True once the row's content has been copied at least once. A row that is dirty again keeps its last
    // complete content on the device until the new one is copied (the old complete unit stays valid).
    bool published(RowRef r) const noexcept
    {
        return valid(r) && (mSlabs[r.slab].state[r.row] & kPublished);
    }

    bool dirty(RowRef r) const noexcept
    {
        return valid(r) && (mSlabs[r.slab].state[r.row] & kDirty);
    }

    bool alive(RowRef r) const noexcept { return valid(r); }

    // The row may still be read by frames up to `lastUse`; it is reused only after that fence completes.
    void release(RowRef r, Serial lastUse) noexcept
    {
        if (!valid(r))
        {
            mCounters.bump(Counter::rowStaleRef);
            return;
        }
        auto& st = mSlabs[r.slab].state[r.row];
        const bool everRead = (st & kPublished) != 0;
        st = static_cast<std::uint8_t>(st & kQueued); // not live, not dirty; the queue entry is dropped at publish
        --mLive;
        if (!everRead || lastUse <= mCompleted)
        {
            mFree.push_back({r.slab, r.row});
        }
        else
        {
            mRetiring.push_back({{r.slab, r.row}, lastUse});
        }
    }

    void collect(Serial completed) noexcept
    {
        if (completed < mCompleted)
        {
            return;
        }
        mCompleted = completed;
        std::size_t write = 0;
        for (std::size_t i = 0; i < mRetiring.size(); ++i)
        {
            if (mRetiring[i].last <= completed)
            {
                mFree.push_back(mRetiring[i].pos);
            }
            else
            {
                mRetiring[write++] = mRetiring[i];
            }
        }
        mRetiring.resize(write);
    }

    // Copies the dirty rows into `primary` (new rows and current rows) or `reserve` (current rows only, the
    // bounded reserve of already resident geometry). Whatever does not fit stays dirty. fill(slab, row, Row&)
    // must set the whole current row and must not touch this table. Spans are contiguous in both the staging memory and the destination.
    template<class Fill>
    PublishStats publish(Fill&& fill, UploadRing& primary, UploadRing* reserve) noexcept
    {
        PublishStats out;
        if (mQueue.empty())
        {
            return out;
        }
        std::vector<Pos> todo;
        todo.swap(mQueue);
        // Entries of released rows (or of rows already copied) leave the queue here.
        std::size_t keep = 0;
        std::size_t sortedKeep = 0;
        for (std::size_t n = 0; n < todo.size(); ++n)
        {
            const Pos p = todo[n];
            auto& st = mSlabs[p.slab].state[p.row];
            if ((st & kLive) && (st & kDirty))
            {
                todo[keep++] = p;
                if (n < mSorted)
                {
                    sortedKeep = keep;
                }
            }
            else
            {
                st = static_cast<std::uint8_t>(st & ~kQueued);
            }
        }
        todo.resize(keep);
        // The carried prefix is already ordered: sort only the rows added since, then merge (F14).
        const auto before = [](Pos a, Pos b) { return a.slab != b.slab ? a.slab < b.slab : a.row < b.row; };
        std::sort(todo.begin() + static_cast<std::ptrdiff_t>(sortedKeep), todo.end(), before);
        std::inplace_merge(todo.begin(), todo.begin() + static_cast<std::ptrdiff_t>(sortedKeep), todo.end(), before);

        const auto isCurrent = [&](Pos p) { return (mSlabs[p.slab].state[p.row] & kPublished) != 0; };

        std::size_t i = 0;
        std::size_t carriedEnd = 0;
        while (i < todo.size())
        {
            std::size_t j = i + 1;
            while (j < todo.size() && todo[j].slab == todo[i].slab && todo[j].row == todo[j - 1].row + 1 &&
                   isCurrent(todo[j]) == isCurrent(todo[i]))
            {
                ++j;
            }
            const bool current = isCurrent(todo[i]);
            std::size_t pos = i;
            while (pos < j)
            {
                const std::size_t n = j - pos;
                UploadRing* ring = nullptr;
                if (primary.ensureWritable() && primary.largestFree(16) >= sizeof(Row))
                {
                    ring = &primary;
                }
                else if (current && reserve && reserve->ensureWritable(false) && reserve->largestFree(16) >= sizeof(Row))
                {
                    ring = reserve;
                }
                if (!ring)
                {
                    break;
                }
                const std::size_t take = std::min(n, ring->largestFree(16) / sizeof(Row));
                const auto slice = ring->allocate(take * sizeof(Row), 16);
                if (!slice)
                {
                    break;
                }
                const Pos first = todo[pos];
                for (std::size_t r = 0; r < take; ++r)
                {
                    // The owner writes the current row straight into the staging memory.
                    Row* row = new (slice->cpu + r * sizeof(Row)) Row{};
                    fill(todo[pos + r].slab, todo[pos + r].row, *row);
                }
                ring->flush(*slice, take * sizeof(Row));
                mBackend.copy(CopySpan{slice->buffer, mSlabs[first.slab].buffer, slice->offset,
                                       std::size_t(first.row) * sizeof(Row), take * sizeof(Row)});
                for (std::size_t r = 0; r < take; ++r)
                {
                    auto& st = mSlabs[todo[pos + r].slab].state[todo[pos + r].row];
                    st = static_cast<std::uint8_t>((st | kPublished) & ~(kDirty | kQueued));
                }
                ++out.spans;
                out.rows += take;
                out.bytes += take * sizeof(Row);
                if (ring == reserve)
                {
                    out.fromReserve += take;
                }
                pos += take;
            }
            for (std::size_t k = pos; k < j; ++k)
            {
                todo[carriedEnd++] = todo[k]; // carried: still dirty, still queued
            }
            out.carried += j - pos;
            i = j;
        }
        todo.resize(carriedEnd);
        mSorted = carriedEnd;
        mQueue.swap(todo); // the queue gets its reserved capacity back
        mCounters.bump(Counter::rowsCarriedOver, out.carried);
        mCounters.bump(Counter::rowsPublishedFromReserve, out.fromReserve);
        return out;
    }

    TableStats stats() const noexcept
    {
        return {mSlabs.size(), mLive, mQueue.size(), mRetiring.size()};
    }

    void close() noexcept
    {
        for (auto& slab : mSlabs)
        {
            mBackend.destroyBuffer(slab.buffer);
            mLedger.retire(Domain, std::size_t(mRowsPerSlab) * sizeof(Row), 0);
        }
        reset();
    }

    // The GL context is lost or foreign: forget the buffer names without deleting them.
    void abandon() noexcept
    {
        for (std::size_t i = 0; i < mSlabs.size(); ++i)
        {
            mLedger.retire(Domain, std::size_t(mRowsPerSlab) * sizeof(Row), 0);
        }
        reset();
    }

private:
    void reset() noexcept
    {
        mSlabs.clear();
        mFree.clear();
        mRetiring.clear();
        mQueue.clear();
            mSorted = 0;
        mLive = 0;
        mCreated = 0;
    }
};
} // namespace render::slabs
