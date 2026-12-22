// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmemoryledger.h"
#include "llmeshrecords.h"
#include "llmeshstore.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

// Persistent device-local Placement, Look, and PrivateUV slabs updated once per outer
// display before whichever view runs first via retired UploadRing -> glCopyNamedBufferSubData.
// Includes a bounded CurrentReserve staging path so resident draws survive ring saturation (O2.3).
namespace render::slabs
{
using Serial = std::uint64_t;
using Index = std::uint32_t;

struct RowSlot
{
    Index page{};
    Index row{};
    Serial generation{};

    explicit constexpr operator bool() const noexcept { return generation != 0; }
    auto operator<=>(const RowSlot&) const = default;
};

struct CopySpan
{
    std::uint32_t srcBuffer{};
    std::uint32_t dstBuffer{};
    std::size_t srcOffset{};
    std::size_t dstOffset{};
    std::size_t byteLength{};
    bool usedReserve{};
};

struct FlushMetrics
{
    std::size_t dirtyRows{};
    std::size_t contiguousSpans{};
    std::size_t copiedBytes{};
    std::size_t reserveBytes{};
    std::size_t spillBytes{};
    double issueMilliseconds{};
    bool usedCurrentReserve{};
    bool usedDirectSpill{};
};

struct NullSlabCallbacks
{
    std::uint32_t createDeviceBuffer(std::size_t) noexcept { return 1u; }
    void destroyDeviceBuffer(std::uint32_t) noexcept {}
    void uploadDeviceRange(std::uint32_t, std::size_t, const void*, std::size_t) noexcept {}
    void copyBufferRange(const CopySpan&) noexcept {}
};

// Abstract staging sink implemented by GL 4.6 persistent UploadRing + CurrentReserve
// (and by deterministic CPU test harnesses).
class StagingAllocator
{
public:
    struct Slice
    {
        std::uint32_t buffer{};
        std::byte* cpuPtr{};
        std::size_t offset{};
        bool fromReserve{};
    };

    virtual ~StagingAllocator() = default;
    virtual std::optional<Slice> allocate(std::size_t bytes, std::size_t alignment, bool allowReserve) noexcept = 0;
    virtual void flushExplicit(const Slice& slice, std::size_t bytes) noexcept = 0;
};

// CPU-backed 3-slot staging + CurrentReserve model for unit/fixture tests and non-GL validation.
class CpuStagingRing final : public StagingAllocator
{
    static constexpr std::size_t kSlots = 3;
    MemoryLedger& mLedger;
    std::size_t mSlotCapacity{};
    std::size_t mReserveCapacity{};
    std::vector<std::byte> mPrimary;
    std::vector<std::byte> mReserve;
    Serial mSlotRetire[kSlots]{};
    std::size_t mActiveSlot{0};
    std::size_t mPrimaryUsed{0};
    std::size_t mReserveUsed{0};
    bool mPrimaryWritable{true};
    bool mCoherent{true};
    std::size_t mExplicitFlushes{0};

public:
    CpuStagingRing(MemoryLedger& ledger,
                   std::size_t slotCapacityBytes,
                   std::size_t reserveCapacityBytes,
                   bool coherent = true)
        : mLedger(ledger),
          mSlotCapacity(slotCapacityBytes),
          mReserveCapacity(reserveCapacityBytes),
          mPrimary(slotCapacityBytes * kSlots),
          mReserve(reserveCapacityBytes),
          mCoherent(coherent)
    {
        auto r1 = mLedger.tryReserve(MemoryDomain::StagingRings, mPrimary.size());
        auto r2 = mLedger.tryReserve(MemoryDomain::CurrentReserve, mReserve.size());
        if (!r1 || !r2)
        {
            throw std::runtime_error("CpuStagingRing exceeded MemoryLedger budget");
        }
        r1.commit();
        r2.commit();
    }

    ~CpuStagingRing() override
    {
        mLedger.retire(MemoryDomain::StagingRings, mPrimary.size(), 0);
        mLedger.retire(MemoryDomain::CurrentReserve, mReserve.size(), 0);
    }

    void beginDisplay(Serial completedFence) noexcept
    {
        mActiveSlot = (mActiveSlot + 1) % kSlots;
        mPrimaryWritable = (mSlotRetire[mActiveSlot] <= completedFence);
        mPrimaryUsed = mPrimaryWritable ? 0 : mSlotCapacity;
        mReserveUsed = 0;
    }

    void sealDisplay(Serial nextFence) noexcept
    {
        if (mPrimaryWritable && mPrimaryUsed > 0)
        {
            mSlotRetire[mActiveSlot] = nextFence;
        }
    }

    void forcePrimaryExhausted() noexcept
    {
        mPrimaryWritable = false;
        mPrimaryUsed = mSlotCapacity;
    }

    std::optional<Slice> allocate(std::size_t bytes, std::size_t alignment, bool allowReserve) noexcept override
    {
        if (!bytes)
        {
            return Slice{1u, nullptr, 0, false};
        }
        const std::size_t align = std::max<std::size_t>(alignment, 1);
        if (mPrimaryWritable)
        {
            const std::size_t aligned = (mPrimaryUsed + align - 1) & ~(align - 1);
            if (aligned <= mSlotCapacity && bytes <= mSlotCapacity - aligned)
            {
                const std::size_t base = mActiveSlot * mSlotCapacity + aligned;
                mPrimaryUsed = aligned + bytes;
                return Slice{1u, mPrimary.data() + base, base, false};
            }
        }
        if (allowReserve)
        {
            const std::size_t aligned = (mReserveUsed + align - 1) & ~(align - 1);
            if (aligned <= mReserveCapacity && bytes <= mReserveCapacity - aligned)
            {
                mReserveUsed = aligned + bytes;
                return Slice{2u, mReserve.data() + aligned, aligned, true};
            }
        }
        return std::nullopt;
    }

    void flushExplicit(const Slice&, std::size_t bytes) noexcept override
    {
        if (!mCoherent && bytes > 0)
        {
            ++mExplicitFlushes;
        }
    }

    const std::byte* bufferData(std::uint32_t id) const noexcept
    {
        return id == 2u ? mReserve.data() : mPrimary.data();
    }

    std::size_t explicitFlushes() const noexcept { return mExplicitFlushes; }
};

template<class Row, MemoryDomain Domain, class Callbacks = NullSlabCallbacks>
class PersistentSlabTable final
{
    static_assert(std::is_standard_layout_v<Row> && (sizeof(Row) % 16) == 0);

    struct RetiredRow
    {
        Index row{};
        Serial fenceSerial{};
    };

    struct Slab
    {
        static constexpr Index kCpuGrowStep = 4096u;

        std::uint32_t gpuBuffer{};
        Index capacity{};
        Index highWater{0};
        Index liveCount{};
        std::vector<Index> freeRows;
        std::vector<RetiredRow> retiringRows;
        std::vector<Row> shadow;
        std::vector<Row> staged;
        std::vector<Serial> generations;
        std::vector<std::uint8_t> dirtyFlag;
        std::vector<std::uint8_t> publishedOnce;
        std::vector<Index> dirtyList;

        explicit Slab(Index rowsPerSlab, std::uint32_t buffer)
            : gpuBuffer(buffer),
              capacity(rowsPerSlab)
        {
            const Index initCap = std::min(rowsPerSlab, kCpuGrowStep);
            growCpuVectors(initCap);
        }

        void growCpuVectors(Index minSize)
        {
            if (minSize <= generations.size())
            {
                return;
            }
            const Index target = std::min(capacity, std::max<Index>(minSize, Index(generations.size()) + kCpuGrowStep));
            shadow.resize(target);
            staged.resize(target);
            generations.resize(target, 0);
            dirtyFlag.resize(target, 0);
            publishedOnce.resize(target, 0);
        }

        bool hasAvailableRow() const noexcept
        {
            return !freeRows.empty() || highWater < capacity;
        }

        Index takeRow()
        {
            if (!freeRows.empty())
            {
                const Index r = freeRows.back();
                freeRows.pop_back();
                return r;
            }
            const Index r = highWater++;
            if (r >= generations.size())
            {
                growCpuVectors(r + 1u);
            }
            return r;
        }
    };

    MemoryLedger& mLedger;
    Callbacks mCallbacks;
    const Index mRowsPerSlab;
    const Index mMaxSlabs;
    std::vector<std::optional<Slab>> mSlabs;
    Serial mNextGeneration{1};
    Serial mCompletedSerial{0};

public:
    PersistentSlabTable(MemoryLedger& ledger,
                        Index slabByteSize = mesh_records::kSlabBytes,
                        Index maxSlabs = 64,
                        Callbacks callbacks = {})
        : mLedger(ledger),
          mCallbacks(std::forward<Callbacks>(callbacks)),
          mRowsPerSlab(static_cast<Index>(slabByteSize / sizeof(Row))),
          mMaxSlabs(maxSlabs)
    {
        if (mRowsPerSlab == 0 || mMaxSlabs == 0)
        {
            throw std::invalid_argument("invalid PersistentSlabTable dimensions");
        }
    }

    ~PersistentSlabTable()
    {
        close();
    }

    PersistentSlabTable(const PersistentSlabTable&) = delete;
    PersistentSlabTable& operator=(const PersistentSlabTable&) = delete;

    Index rowsPerSlab() const noexcept { return mRowsPerSlab; }
    std::size_t slabCount() const noexcept { return mSlabs.size(); }

    std::uint32_t slabBuffer(Index page) const
    {
        if (page >= mSlabs.size() || !mSlabs[page])
        {
            throw std::out_of_range("invalid PersistentSlabTable page");
        }
        return mSlabs[page]->gpuBuffer;
    }

    const Row& shadowRow(RowSlot slot) const
    {
        if (slot.page >= mSlabs.size() || !mSlabs[slot.page] ||
            slot.row >= mSlabs[slot.page]->generations.size() ||
            mSlabs[slot.page]->generations[slot.row] != slot.generation)
        {
            throw std::logic_error("stale or invalid RowSlot");
        }
        const auto& slab = *mSlabs[slot.page];
        return slab.dirtyFlag[slot.row] ? slab.staged[slot.row] : slab.shadow[slot.row];
    }

    bool isPublished(RowSlot slot) const noexcept
    {
        if (slot.page >= mSlabs.size() || !mSlabs[slot.page])
        {
            return false;
        }
        const auto& slab = *mSlabs[slot.page];
        return slot.row < slab.generations.size() &&
               slab.generations[slot.row] == slot.generation &&
               slab.publishedOnce[slot.row] != 0 &&
               slab.dirtyFlag[slot.row] == 0;
    }

    // Reserve and allocate a stable (page, row) slot.
    // Returns nullopt under budget/capacity pressure without mutating existing rows.
    std::optional<RowSlot> acquire(const Row& initialValue)
    {
        Index targetPage = UINT32_MAX;
        Index emptyPage = UINT32_MAX;
        for (Index p = 0; p < mSlabs.size(); ++p)
        {
            if (!mSlabs[p])
            {
                emptyPage = std::min(emptyPage, p);
            }
            else if (mSlabs[p]->hasAvailableRow())
            {
                targetPage = p;
                break;
            }
        }

        if (targetPage == UINT32_MAX)
        {
            if (emptyPage == UINT32_MAX)
            {
                if (mSlabs.size() >= mMaxSlabs)
                {
                    return std::nullopt;
                }
                emptyPage = static_cast<Index>(mSlabs.size());
                mSlabs.emplace_back();
            }
            const std::uint64_t slabBytes = std::uint64_t(mRowsPerSlab) * sizeof(Row);
            auto res = mLedger.tryReserve(Domain, slabBytes);
            if (!res)
            {
                return std::nullopt;
            }
            const std::uint32_t gpu = mCallbacks.createDeviceBuffer(static_cast<std::size_t>(slabBytes));
            if (!gpu)
            {
                return std::nullopt;
            }
            res.commit();
            mSlabs[emptyPage].emplace(mRowsPerSlab, gpu);
            targetPage = emptyPage;
        }

        auto& slab = *mSlabs[targetPage];
        const Index row = slab.takeRow();
        ++slab.liveCount;
        const Serial gen = mNextGeneration++;
        slab.generations[row] = gen;
        slab.publishedOnce[row] = 0;
        slab.staged[row] = initialValue;
        if (!slab.dirtyFlag[row])
        {
            slab.dirtyFlag[row] = 1;
            slab.dirtyList.push_back(row);
        }
        return RowSlot{targetPage, row, gen};
    }

    // Coalesces multiple updates to the same row in one frame; skips unchanged rows.
    bool update(RowSlot slot, const Row& nextValue)
    {
        if (slot.page >= mSlabs.size() || !mSlabs[slot.page])
        {
            return false;
        }
        auto& slab = *mSlabs[slot.page];
        if (slot.row >= slab.generations.size() || slab.generations[slot.row] != slot.generation)
        {
            return false;
        }
        if (slab.dirtyFlag[slot.row])
        {
            slab.staged[slot.row] = nextValue;
            // If edited back to already-published shadow bytes, cancel the dirty mark!
            if (slab.publishedOnce[slot.row] &&
                std::memcmp(&slab.shadow[slot.row], &nextValue, sizeof(Row)) == 0)
            {
                slab.dirtyFlag[slot.row] = 0;
            }
            return true;
        }
        if (slab.publishedOnce[slot.row] &&
            std::memcmp(&slab.shadow[slot.row], &nextValue, sizeof(Row)) == 0)
        {
            return false;
        }
        slab.staged[slot.row] = nextValue;
        slab.dirtyFlag[slot.row] = 1;
        slab.dirtyList.push_back(slot.row);
        return true;
    }

    void release(RowSlot slot, Serial lastReaderFence)
    {
        if (slot.page >= mSlabs.size() || !mSlabs[slot.page])
        {
            return;
        }
        auto& slab = *mSlabs[slot.page];
        if (slot.row >= slab.generations.size() || slab.generations[slot.row] != slot.generation)
        {
            return;
        }
        slab.generations[slot.row] = 0;
        slab.dirtyFlag[slot.row] = 0;
        slab.publishedOnce[slot.row] = 0;
        --slab.liveCount;
        if (lastReaderFence > mCompletedSerial)
        {
            slab.retiringRows.push_back(RetiredRow{slot.row, lastReaderFence});
        }
        else
        {
            slab.freeRows.push_back(slot.row);
        }
    }

    void collect(Serial completedFence) noexcept
    {
        if (completedFence < mCompletedSerial)
        {
            return;
        }
        mCompletedSerial = completedFence;
        for (auto& opt : mSlabs)
        {
            if (!opt)
            {
                continue;
            }
            auto& slab = *opt;
            std::size_t write = 0;
            for (std::size_t i = 0; i < slab.retiringRows.size(); ++i)
            {
                if (slab.retiringRows[i].fenceSerial <= completedFence)
                {
                    slab.freeRows.push_back(slab.retiringRows[i].row);
                }
                else
                {
                    slab.retiringRows[write++] = slab.retiringRows[i];
                }
            }
            slab.retiringRows.resize(write);
        }
    }

    // Stages dirty rows in bounded chunks into retired UploadRing (or CurrentReserve when
    // allowReserve=true), spilling any overflow runs via uploadDeviceRange when allowDirectSpill=true
    // so arbitrarily large arrival bursts (>10k rows) publish completely in one pass (S3).
    bool flushBeforeFirstView(StagingAllocator& staging,
                              bool allowReserve,
                              FlushMetrics& outMetrics,
                              std::vector<CopySpan>* recordedSpans = nullptr,
                              bool allowDirectSpill = true)
    {
        struct PendingRun
        {
            Index page{};
            Index firstRow{};
            Index rowCount{};
        };

        std::vector<PendingRun> runs;
        std::size_t totalDirtyRows = 0;
        constexpr Index kMaxChunkRows = static_cast<Index>(std::max<std::size_t>(1, (256u * 1024u) / sizeof(Row)));

        for (Index p = 0; p < mSlabs.size(); ++p)
        {
            if (!mSlabs[p] || mSlabs[p]->dirtyList.empty())
            {
                continue;
            }
            auto& slab = *mSlabs[p];
            std::sort(slab.dirtyList.begin(), slab.dirtyList.end());
            slab.dirtyList.erase(std::unique(slab.dirtyList.begin(), slab.dirtyList.end()),
                                 slab.dirtyList.end());
            const Index validBound = static_cast<Index>(slab.generations.size());

            Index i = 0;
            while (i < slab.dirtyList.size())
            {
                const Index r = slab.dirtyList[i];
                if (r >= validBound || !slab.dirtyFlag[r] || slab.generations[r] == 0)
                {
                    ++i;
                    continue;
                }
                Index count = 1;
                while (i + count < slab.dirtyList.size())
                {
                    const Index nextRow = slab.dirtyList[i + count];
                    if (nextRow != r + count || nextRow >= validBound ||
                        !slab.dirtyFlag[nextRow] || slab.generations[nextRow] == 0)
                    {
                        break;
                    }
                    ++count;
                }
                // Split huge contiguous runs into <= 256 KiB sub-runs so chunk allocation always fits small ring slots.
                Index subOffset = 0;
                while (subOffset < count)
                {
                    const Index subCount = std::min(kMaxChunkRows, count - subOffset);
                    runs.push_back(PendingRun{p, r + subOffset, subCount});
                    totalDirtyRows += subCount;
                    subOffset += subCount;
                }
                i += count;
            }
            slab.dirtyList.clear();
        }

        if (totalDirtyRows == 0)
        {
            return true;
        }

        std::size_t idx = 0;
        bool allPublished = true;
        while (idx < runs.size())
        {
            // Greedily batch consecutive sub-runs up to 256 KiB per ring allocation.
            std::size_t batchEnd = idx;
            std::size_t batchRows = 0;
            while (batchEnd < runs.size())
            {
                const std::size_t nextRows = batchRows + runs[batchEnd].rowCount;
                if (batchEnd > idx && nextRows > kMaxChunkRows)
                {
                    break;
                }
                batchRows = nextRows;
                ++batchEnd;
            }

            const std::size_t batchBytes = batchRows * sizeof(Row);
            auto slice = staging.allocate(batchBytes, 16, allowReserve);
            if (!slice && batchEnd > idx + 1)
            {
                // Retry with just the single sub-run at idx in case remaining ring tail is smaller than 256 KiB.
                batchEnd = idx + 1;
                batchRows = runs[idx].rowCount;
                slice = staging.allocate(batchRows * sizeof(Row), 16, allowReserve);
            }

            if (slice)
            {
                const std::size_t allocBytes = batchRows * sizeof(Row);
                std::size_t cursor = 0;
                for (std::size_t r = idx; r < batchEnd; ++r)
                {
                    auto& slab = *mSlabs[runs[r].page];
                    const std::size_t spanBytes = std::size_t(runs[r].rowCount) * sizeof(Row);
                    std::memcpy(slice->cpuPtr + cursor, &slab.staged[runs[r].firstRow], spanBytes);
                    cursor += spanBytes;
                }
                staging.flushExplicit(*slice, allocBytes);

                cursor = 0;
                for (std::size_t r = idx; r < batchEnd; ++r)
                {
                    auto& slab = *mSlabs[runs[r].page];
                    const std::size_t spanBytes = std::size_t(runs[r].rowCount) * sizeof(Row);
                    const CopySpan span{
                        slice->buffer,
                        slab.gpuBuffer,
                        slice->offset + cursor,
                        std::size_t(runs[r].firstRow) * sizeof(Row),
                        spanBytes,
                        slice->fromReserve};
                    mCallbacks.copyBufferRange(span);
                    if (recordedSpans)
                    {
                        recordedSpans->push_back(span);
                    }
                    std::memcpy(&slab.shadow[runs[r].firstRow], &slab.staged[runs[r].firstRow], spanBytes);
                    for (Index k = 0; k < runs[r].rowCount; ++k)
                    {
                        slab.dirtyFlag[runs[r].firstRow + k] = 0;
                        slab.publishedOnce[runs[r].firstRow + k] = 1;
                    }
                    cursor += spanBytes;
                }

                outMetrics.dirtyRows += batchRows;
                outMetrics.contiguousSpans += (batchEnd - idx);
                outMetrics.copiedBytes += allocBytes;
                if (slice->fromReserve)
                {
                    outMetrics.reserveBytes += allocBytes;
                    outMetrics.usedCurrentReserve = true;
                }
                idx = batchEnd;
                continue;
            }

            if (allowDirectSpill)
            {
                const auto& run = runs[idx];
                auto& slab = *mSlabs[run.page];
                const std::size_t spanBytes = std::size_t(run.rowCount) * sizeof(Row);
                mCallbacks.uploadDeviceRange(slab.gpuBuffer,
                                             std::size_t(run.firstRow) * sizeof(Row),
                                             &slab.staged[run.firstRow],
                                             spanBytes);
                std::memcpy(&slab.shadow[run.firstRow], &slab.staged[run.firstRow], spanBytes);
                for (Index k = 0; k < run.rowCount; ++k)
                {
                    slab.dirtyFlag[run.firstRow + k] = 0;
                    slab.publishedOnce[run.firstRow + k] = 1;
                }
                outMetrics.dirtyRows += run.rowCount;
                outMetrics.contiguousSpans += 1;
                outMetrics.copiedBytes += spanBytes;
                outMetrics.spillBytes += spanBytes;
                outMetrics.usedDirectSpill = true;
                ++idx;
            }
            else
            {
                // Preserve remaining runs in dirtyList when direct spill is disabled (unit tests).
                for (std::size_t r = idx; r < runs.size(); ++r)
                {
                    auto& slab = *mSlabs[runs[r].page];
                    for (Index k = 0; k < runs[r].rowCount; ++k)
                    {
                        slab.dirtyList.push_back(runs[r].firstRow + k);
                    }
                }
                allPublished = false;
                break;
            }
        }

        return allPublished;
    }

    void close() noexcept
    {
        for (auto& opt : mSlabs)
        {
            if (opt)
            {
                const std::uint64_t bytes = std::uint64_t(opt->capacity) * sizeof(Row);
                mCallbacks.destroyDeviceBuffer(opt->gpuBuffer);
                opt.reset();
                mLedger.retire(Domain, bytes, 0);
            }
        }
        mSlabs.clear();
    }

    void abandon() noexcept
    {
        for (auto& opt : mSlabs)
        {
            if (opt)
            {
                const std::uint64_t bytes = std::uint64_t(opt->capacity) * sizeof(Row);
                opt->gpuBuffer = 0;
                opt.reset();
                mLedger.retire(Domain, bytes, 0);
            }
        }
        mSlabs.clear();
    }
};

// Device-local 8 B/vert float2 private bump UV1 slabs with fence-retired range recycling (H6).
template<class Callbacks = NullSlabCallbacks>
class PrivateUvPool final
{
    struct RetiredRange
    {
        Index page{};
        Index start{};
        Index count{};
        Serial fenceSerial{};
    };

    struct Page
    {
        std::uint32_t gpuBuffer{};
        Index capacity{};
        Index activeAllocs{};
        mesh::Ranges ranges;

        Page(std::uint32_t buf, Index cap)
            : gpuBuffer(buf), capacity(cap), ranges(cap)
        {
        }
    };

public:
    struct Allocation
    {
        Index page{};
        Index offset{};
        Index count{};
        Serial generation{};
        explicit constexpr operator bool() const noexcept { return generation != 0 && count != 0; }
    };

private:
    MemoryLedger& mLedger;
    Callbacks mCallbacks;
    const Index mElementsPerPage;
    const Index mMaxPages;
    std::vector<std::optional<Page>> mPages;
    std::vector<RetiredRange> mRetired;
    Serial mNextGen{1};
    Serial mCompleted{0};

public:
    PrivateUvPool(MemoryLedger& ledger,
                  Index pageBytes = mesh_records::kSlabBytes,
                  Index maxPages = 16,
                  Callbacks callbacks = {})
        : mLedger(ledger),
          mCallbacks(std::forward<Callbacks>(callbacks)),
          mElementsPerPage(static_cast<Index>(pageBytes / (2u * sizeof(float)))),
          mMaxPages(maxPages)
    {
    }

    ~PrivateUvPool()
    {
        close();
    }

    std::uint32_t pageBuffer(Index page) const noexcept
    {
        if (page >= mPages.size() || !mPages[page])
        {
            return 0u;
        }
        return mPages[page]->gpuBuffer;
    }

    std::optional<Allocation> publish(std::span<const float> uvPairs,
                                      std::optional<Allocation> previous = std::nullopt,
                                      Serial retireFence = 0)
    {
        if (uvPairs.empty() || (uvPairs.size() % 2) != 0)
        {
            return std::nullopt;
        }
        const Index needed = static_cast<Index>(uvPairs.size() / 2);
        if (needed > mElementsPerPage)
        {
            return std::nullopt;
        }

        Index chosenPage = UINT32_MAX;
        Index emptyPage = UINT32_MAX;
        for (Index p = 0; p < mPages.size(); ++p)
        {
            if (!mPages[p])
            {
                emptyPage = std::min(emptyPage, p);
            }
            else if (mPages[p]->ranges.fits(needed))
            {
                chosenPage = p;
                break;
            }
        }

        if (chosenPage == UINT32_MAX)
        {
            if (emptyPage == UINT32_MAX)
            {
                if (mPages.size() >= mMaxPages)
                {
                    return std::nullopt;
                }
                emptyPage = static_cast<Index>(mPages.size());
                mPages.emplace_back();
            }
            const std::uint64_t bytes = std::uint64_t(mElementsPerPage) * 2ull * sizeof(float);
            auto res = mLedger.tryReserve(MemoryDomain::AuxStreamSlabs, bytes);
            if (!res)
            {
                return std::nullopt;
            }
            const std::uint32_t buf = mCallbacks.createDeviceBuffer(static_cast<std::size_t>(bytes));
            if (!buf)
            {
                return std::nullopt;
            }
            res.commit();
            mPages[emptyPage].emplace(buf, mElementsPerPage);
            chosenPage = emptyPage;
        }

        auto& page = *mPages[chosenPage];
        page.ranges.reserve(page.activeAllocs + 2);
        const Index start = page.ranges.take(needed);
        ++page.activeAllocs;
        mCallbacks.uploadDeviceRange(page.gpuBuffer,
                                     std::size_t(start) * 2u * sizeof(float),
                                     uvPairs.data(),
                                     uvPairs.size_bytes());

        if (previous && *previous)
        {
            retire(*previous, retireFence);
        }
        return Allocation{chosenPage, start, needed, mNextGen++};
    }

    void retire(Allocation alloc, Serial fenceSerial)
    {
        if (!alloc || alloc.page >= mPages.size() || !mPages[alloc.page])
        {
            return;
        }
        if (fenceSerial > mCompleted)
        {
            mRetired.push_back(RetiredRange{alloc.page, alloc.offset, alloc.count, fenceSerial});
        }
        else
        {
            releaseNow(alloc.page, alloc.offset, alloc.count);
        }
    }

    void collect(Serial completedFence) noexcept
    {
        if (completedFence < mCompleted)
        {
            return;
        }
        mCompleted = completedFence;
        std::size_t write = 0;
        for (std::size_t i = 0; i < mRetired.size(); ++i)
        {
            const auto r = mRetired[i];
            if (r.fenceSerial <= completedFence)
            {
                releaseNow(r.page, r.start, r.count);
            }
            else
            {
                mRetired[write++] = r;
            }
        }
        mRetired.resize(write);
    }

    void close() noexcept
    {
        for (auto& opt : mPages)
        {
            if (opt)
            {
                const std::uint64_t bytes = std::uint64_t(opt->capacity) * 2ull * sizeof(float);
                mCallbacks.destroyDeviceBuffer(opt->gpuBuffer);
                opt.reset();
                mLedger.retire(MemoryDomain::AuxStreamSlabs, bytes, 0);
            }
        }
        mPages.clear();
        mRetired.clear();
    }

    void abandon() noexcept
    {
        for (auto& opt : mPages)
        {
            if (opt)
            {
                const std::uint64_t bytes = std::uint64_t(opt->capacity) * 2ull * sizeof(float);
                opt->gpuBuffer = 0;
                opt.reset();
                mLedger.retire(MemoryDomain::AuxStreamSlabs, bytes, 0);
            }
        }
        mPages.clear();
        mRetired.clear();
    }

private:
    void releaseNow(Index pageIdx, Index start, Index count) noexcept
    {
        if (pageIdx >= mPages.size() || !mPages[pageIdx])
        {
            return;
        }
        auto& page = *mPages[pageIdx];
        page.ranges.give(start, count);
        --page.activeAllocs;
    }
};
} // namespace render::slabs
