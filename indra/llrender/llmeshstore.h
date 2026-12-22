// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmemoryledger.h"
#include "llmeshrecords.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

// Immutable object-space MeshStore backed by 16 MiB DSA pages and charged to render::MemoryLedger.
// Vertex streams share one page-local baseVertex while keeping narrow stream buffers sized to
// pageVertexCapacity * streamStride (H9). Retired slices wait on Timeline fence serials.
namespace render::mesh
{
using Serial = std::uint64_t;
using Index = std::uint32_t;
using AssetId = std::array<std::uint8_t, 16>;

inline constexpr Index kDefaultPageBytes = 16u * 1024u * 1024u;
// 6 MiB largest-stream limit yields ~131,072 vertices/page and ~14-16 MiB total device bytes per page.
inline constexpr Index kDefaultStreamBytes = 6u * 1024u * 1024u;

struct Handle
{
    Serial epoch{};
    Serial id{};
    explicit constexpr operator bool() const noexcept { return epoch != 0 && id != 0; }
    auto operator<=>(const Handle&) const = default;
};

struct Key
{
    AssetId asset{};
    AssetId bindShape{}; // Zero when static/unrigged; 128-bit digest of mBindShapeMatrix when bind-baked
    Index lod{};
    Index face{};
    auto operator<=>(const Key&) const = default;
};

struct Schema
{
    Index indexBytes{2}; // 2 (U16) or 4 (U32)
    bool weighted{false};
    bool original{false};
    bool positionsOnly{false};
    auto operator<=>(const Schema&) const = default;

    // Largest active vertex stream stride determines page vertex capacity (H9).
    constexpr Index vertexCapacity(Index maxStreamBytes) const noexcept
    {
        return maxStreamBytes / (positionsOnly ? 16u : 48u);
    }

    constexpr Index indexCapacity(Index maxStreamBytes) const noexcept
    {
        return indexBytes ? (maxStreamBytes / indexBytes) : 0u;
    }

    constexpr Serial pageAllocationBytes(Index maxStreamBytes) const noexcept
    {
        const Serial vCap = vertexCapacity(maxStreamBytes);
        const Serial iCap = indexCapacity(maxStreamBytes);
        const Serial vBytes = positionsOnly
            ? (vCap * 16ull)
            : (vCap * (16ull + 48ull + (weighted ? 16ull : 0ull) + (original ? 32ull : 0ull)));
        return vBytes + iCap * indexBytes;
    }
};

struct Source
{
    std::span<const float> positions{}; // 4 floats/vert (xyz, 1.0f)
    std::span<const float> shading{};   // 12 floats/vert (normal4, tangent4, uv4)
    std::span<const float> weights{};   // 4 floats/vert (packed joint.weight)
    std::span<const std::uint16_t> narrow{};
    std::span<const std::uint32_t> wide{};
    std::span<const float> original{};  // 8 floats/vert (pre-bind position4, normal4)
};

struct IndirectCommand
{
    Index count{};
    Index instances{};
    Index firstIndex{};
    std::int32_t baseVertex{};
    Index baseInstance{};
};
static_assert(sizeof(IndirectCommand) == 20 && offsetof(IndirectCommand, baseVertex) == 12);

// Only adjacent commands in the same externally validated BatchKey may
// coalesce. Each instance still consumes its own divisor-one order record.
inline std::size_t packInstances(std::span<IndirectCommand> commands, Index firstOrder) noexcept
{
    std::size_t out = 0;
    for (auto cmd : commands)
    {
        cmd.baseInstance = firstOrder++;
        if (out && commands[out - 1].count == cmd.count &&
            commands[out - 1].firstIndex == cmd.firstIndex &&
            commands[out - 1].baseVertex == cmd.baseVertex)
        {
            ++commands[out - 1].instances;
            continue;
        }
        cmd.instances = 1;
        commands[out++] = cmd;
    }
    return out;
}

struct Slice
{
    Handle handle{};
    Serial revision{};
    Schema schema{};
    Index page{};
    Index vertex{};
    Index index{};
    Index vertices{};
    Index indices{};
    std::array<float, 3> low{};
    std::array<float, 3> high{};

    constexpr bool usesPullingRoute() const noexcept
    {
        return vertices < mesh_records::kInstanceThreshold;
    }

    constexpr Serial bytes() const noexcept
    {
        const Serial stride = schema.positionsOnly
            ? 16ull
            : (64ull + (schema.weighted ? 16ull : 0ull) + (schema.original ? 32ull : 0ull));
        return Serial(vertices) * stride + Serial(indices) * schema.indexBytes;
    }

    IndirectCommand makeCommand(Index baseInstance, Index instanceCount = 1, bool pulled = false) const
    {
        if (!instanceCount || instanceCount - 1 > UINT32_MAX - baseInstance)
        {
            throw std::invalid_argument("invalid MeshStore command instance range");
        }
        return IndirectCommand{
            indices,
            instanceCount,
            index,
            pulled ? 0 : static_cast<std::int32_t>(vertex),
            baseInstance};
    }
};

struct Stats
{
    Serial live{};
    Serial retired{};
    Serial totalReferences{};
    Serial usedSliceBytes{};
    Serial pageAllocatedBytes{};
    Serial pages{};
    Serial peakSliceBytes{};
    Serial uploads{};
    Serial hits{};
    Serial denials{};
};

// Sorted, coalesced free list. With n live or retiring allocations at most n+1 gaps exist.
// Pre-reserving count+2 gaps guarantees non-throwing retirement and rollback.
class Ranges final
{
    struct Gap
    {
        Index begin{};
        Index size{};
    };
    std::vector<Gap> mGaps;

public:
    explicit Ranges(Index capacity) : mGaps{{0, capacity}} {}

    auto fit(Index count) noexcept
    {
        return std::find_if(mGaps.begin(), mGaps.end(),
                            [count](Gap g) { return g.size >= count; });
    }

    bool fits(Index count) noexcept { return fit(count) != mGaps.end(); }

    void reserve(std::size_t n)
    {
        if (mGaps.capacity() < n)
        {
            mGaps.reserve(std::max(n, mGaps.capacity() * 2));
        }
    }

    Index take(Index count) noexcept
    {
        auto g = fit(count);
        const Index pos = g->begin;
        g->begin += count;
        g->size -= count;
        if (!g->size)
        {
            mGaps.erase(g);
        }
        return pos;
    }

    void give(Index start, Index size) noexcept
    {
        auto next = std::lower_bound(mGaps.begin(), mGaps.end(), start,
                                     [](Gap g, Index n) { return g.begin < n; });
        if (next != mGaps.end() && start + size == next->begin)
        {
            size += next->size;
            next = mGaps.erase(next);
        }
        if (next != mGaps.begin() && next[-1].begin + next[-1].size == start)
        {
            next[-1].size += size;
        }
        else
        {
            mGaps.insert(next, Gap{start, size});
        }
    }
};

struct PageBuffers
{
    std::uint32_t positions{};
    std::uint32_t shading{};
    std::uint32_t weights{};
    std::uint32_t original{};
    std::uint32_t indices{};
};

struct NullPageCallbacks
{
    bool createPage(Index, const Schema&, Index, Index, PageBuffers&) noexcept { return true; }
    void destroyPage(Index, PageBuffers&) noexcept {}
};

template<class PageBackend = NullPageCallbacks>
class Store final
{
    struct Page
    {
        Schema schema{};
        Index vertexCapacity{};
        Index indexCapacity{};
        Serial allocatedBytes{};
        Ranges vertices;
        Ranges indices;
        Index count{};
        PageBuffers gpu{};

        Page(Schema s, Index limit)
            : schema(s),
              vertexCapacity(s.vertexCapacity(limit)),
              indexCapacity(s.indexCapacity(limit)),
              allocatedBytes(s.pageAllocationBytes(limit)),
              vertices(vertexCapacity),
              indices(indexCapacity)
        {
        }

        bool fits(const Slice& s) noexcept
        {
            return schema == s.schema && vertices.fits(s.vertices) && indices.fits(s.indices);
        }

        void reserveClaim()
        {
            vertices.reserve(count + 2);
            indices.reserve(count + 2);
        }

        void claim(Slice& s) noexcept
        {
            s.vertex = vertices.take(s.vertices);
            s.index = indices.take(s.indices);
            ++count;
        }
    };

    struct Block
    {
        Slice slice{};
        Serial last{};
        Index refs{1};
        std::vector<std::byte> comparison;
    };

    struct Retirement
    {
        Slice slice{};
        Serial last{};
    };

    using Table = std::map<std::pair<Key, Schema>, Block>;

    MemoryLedger& mLedger;
    PageBackend mBackend;
    Table mTable;
    std::map<Serial, typename Table::iterator> mHandles;
    std::vector<Retirement> mRetired;
    std::vector<std::optional<Page>> mPages;
    std::thread::id mThread{std::this_thread::get_id()};
    const Serial mEpoch;
    const Index mMaxPages;
    const Index mStreamLimit;
    const bool mVerifyBytes;
    Serial mIssued{};
    Serial mLatest{};
    Serial mCompleted{};
    Stats mCounters{};
    bool mPublishing{};

    void verifyOwner() const
    {
        if (std::this_thread::get_id() != mThread || mPublishing)
        {
            throw std::logic_error("wrong MeshStore owner thread or reentrant publication");
        }
    }

    typename Table::iterator lookup(Handle handle)
    {
        verifyOwner();
        auto it = mHandles.find(handle.id);
        if (handle.epoch != mEpoch || it == mHandles.end())
        {
            throw std::logic_error("nonresident MeshStore handle");
        }
        return it->second;
    }

    typename Table::const_iterator lookup(Handle handle) const
    {
        verifyOwner();
        auto it = mHandles.find(handle.id);
        if (handle.epoch != mEpoch || it == mHandles.end())
        {
            throw std::logic_error("nonresident MeshStore handle");
        }
        return it->second;
    }

    static bool validate(const Source& src, Slice& s) noexcept
    {
        const auto finite = [](float f) { return std::isfinite(f); };
        for (auto stream : {src.positions, src.shading, src.weights, src.original})
        {
            if (!std::all_of(stream.begin(), stream.end(), finite))
            {
                return false;
            }
        }
        const auto outside = [&](Index i) { return i >= s.vertices; };
        if (std::any_of(src.narrow.begin(), src.narrow.end(), outside) ||
            std::any_of(src.wide.begin(), src.wide.end(), outside))
        {
            return false;
        }
        for (Index i = 0; i < s.vertices; ++i)
        {
            for (Index k = 0; k < 3; ++k)
            {
                const float p = src.positions[4 * i + k];
                s.low[k] = i ? std::min(p, s.low[k]) : p;
                s.high[k] = i ? std::max(p, s.high[k]) : p;
            }
            if (s.schema.weighted)
            {
                bool active = false;
                for (float f : src.weights.subspan(i * 4, 4))
                {
                    if (f < 0.f || f >= 256.f)
                    {
                        return false;
                    }
                    active |= (f != std::floor(f));
                }
                if (!active)
                {
                    return false;
                }
            }
        }
        return true;
    }

    static bool checkBytes(Block& block, const Source& s, bool copy)
    {
        if (copy)
        {
            block.comparison.resize(static_cast<std::size_t>(block.slice.bytes()));
        }
        auto* ptr = block.comparison.data();
        for (auto stream : {std::as_bytes(s.positions), std::as_bytes(s.shading),
                            std::as_bytes(s.weights), std::as_bytes(s.narrow),
                            std::as_bytes(s.wide), std::as_bytes(s.original)})
        {
            if (!stream.empty())
            {
                if (copy)
                {
                    std::memcpy(ptr, stream.data(), stream.size());
                }
                else if (std::memcmp(ptr, stream.data(), stream.size()) != 0)
                {
                    return false;
                }
                ptr += stream.size();
            }
        }
        return true;
    }

    bool allocate(Slice& s)
    {
        Index freeSlot = UINT32_MAX;
        for (Index i = 0; i < mPages.size(); ++i)
        {
            if (!mPages[i])
            {
                freeSlot = std::min(freeSlot, i);
            }
            else if (mPages[i]->fits(s))
            {
                mPages[i]->reserveClaim();
                s.page = i;
                mPages[i]->claim(s);
                return true;
            }
        }

        if (freeSlot == UINT32_MAX)
        {
            if (mPages.size() >= mMaxPages)
            {
                ++mCounters.denials;
                return false;
            }
            freeSlot = static_cast<Index>(mPages.size());
            mPages.emplace_back();
        }

        Page page(s.schema, mStreamLimit);
        page.reserveClaim();
        auto reservation = mLedger.tryReserve(MemoryDomain::MeshStore, page.allocatedBytes);
        if (!reservation)
        {
            ++mCounters.denials;
            return false;
        }
        if (!mBackend.createPage(freeSlot, page.schema, page.vertexCapacity, page.indexCapacity, page.gpu))
        {
            ++mCounters.denials;
            return false;
        }
        reservation.commit();
        s.page = freeSlot;
        page.claim(s);
        mCounters.pageAllocatedBytes += page.allocatedBytes;
        mPages[freeSlot].emplace(std::move(page));
        ++mCounters.pages;
        return true;
    }

    void releaseSlice(const Slice& s, Serial dropFenceSerial) noexcept
    {
        auto& page = *mPages[s.page];
        page.vertices.give(s.vertex, s.vertices);
        page.indices.give(s.index, s.indices);
        mCounters.usedSliceBytes -= s.bytes();
        if (--page.count == 0)
        {
            const Serial bytes = page.allocatedBytes;
            mBackend.destroyPage(s.page, page.gpu);
            mPages[s.page].reset();
            --mCounters.pages;
            mCounters.pageAllocatedBytes -= bytes;
            mLedger.retire(MemoryDomain::MeshStore, bytes, dropFenceSerial);
        }
    }

    void reserveRetirement()
    {
        if (mRetired.size() == mRetired.capacity())
        {
            mRetired.reserve(2 * mRetired.size() + 16);
        }
        mLedger.reserveRetirementCapacity(2);
    }

    void retireBlock(const Block& b) noexcept
    {
        mHandles.erase(b.slice.handle.id);
        if (b.last > mCompleted)
        {
            mRetired.push_back(Retirement{b.slice, b.last});
        }
        else
        {
            releaseSlice(b.slice, 0);
        }
    }

public:
    Store(MemoryLedger& ledger,
          Serial deviceEpoch,
          Index maxPageCount,
          bool verifyBytes = false,
          Index bytesPerStream = kDefaultPageBytes,
          PageBackend backend = {})
        : mLedger(ledger),
          mBackend(std::forward<PageBackend>(backend)),
          mEpoch(deviceEpoch),
          mMaxPages(maxPageCount),
          mStreamLimit(bytesPerStream),
          mVerifyBytes(verifyBytes)
    {
        if (!deviceEpoch || !maxPageCount || bytesPerStream < 48 || bytesPerStream > kDefaultPageBytes)
        {
            throw std::invalid_argument("invalid MeshStore configuration");
        }
    }

    ~Store()
    {
        close();
    }

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    void adoptCurrentThread() noexcept
    {
        mThread = std::this_thread::get_id();
    }

    const PageBuffers& pageBuffers(Index pageIndex) const
    {
        verifyOwner();
        if (pageIndex >= mPages.size() || !mPages[pageIndex])
        {
            throw std::out_of_range("invalid MeshStore page index");
        }
        return mPages[pageIndex]->gpu;
    }

    template<class Upload>
    std::optional<Slice> put(Key key, Serial revision, const Source& src, Upload&& upload)
    {
        return publish(key, revision, src, false, upload);
    }

    template<class Upload>
    std::optional<Slice> putPositions(Key key,
                                      Serial revision,
                                      std::span<const float> positions,
                                      std::span<const std::uint16_t> indices,
                                      Upload&& upload)
    {
        return publish(key, revision, Source{positions, {}, {}, indices, {}, {}}, true, upload);
    }

    Slice get(Handle handle) const { return lookup(handle)->second.slice; }

    // The scene has already matched the immutable asset/shape, face, LOD,
    // bind shape and schema. Acquire before building any temporary vertex
    // streams, including when this display has spent its upload allowance.
    std::optional<Slice> acquireResident(const Key& key, const Schema& schema, Serial revision,
                                         Index vertices, Index indices) noexcept
    {
        if (std::this_thread::get_id() != mThread || mPublishing) return std::nullopt;
        auto found = mTable.find(std::pair{key, schema});
        if (found == mTable.end()) return std::nullopt;
        auto& block = found->second;
        if (block.slice.revision != revision || block.slice.vertices != vertices ||
            block.slice.indices != indices || block.refs == UINT32_MAX) return std::nullopt;
        ++block.refs;
        ++mCounters.totalReferences;
        ++mCounters.hits;
        return block.slice;
    }

    Index refCount(Handle handle) const noexcept
    {
        if (std::this_thread::get_id() != mThread || mPublishing || handle.epoch != mEpoch)
        {
            return 0;
        }
        auto it = mHandles.find(handle.id);
        return (it != mHandles.end()) ? it->second->second.refs : 0;
    }

    bool contains(Handle handle) const noexcept
    {
        if (std::this_thread::get_id() != mThread || mPublishing || handle.epoch != mEpoch)
        {
            return false;
        }
        return mHandles.find(handle.id) != mHandles.end();
    }

    void touch(Handle handle, Serial serial) noexcept
    {
        if (std::this_thread::get_id() != mThread || mPublishing || handle.epoch != mEpoch)
        {
            return;
        }
        auto it = mHandles.find(handle.id);
        if (it == mHandles.end())
        {
            return;
        }
        if (serial > mCompleted)
        {
            mLatest = std::max(mLatest, serial);
            it->second->second.last = std::max(it->second->second.last, serial);
        }
    }

    bool remove(Handle handle, Serial retireFence = 0)
    {
        if (std::this_thread::get_id() != mThread || mPublishing || handle.epoch != mEpoch)
        {
            return false;
        }
        auto hit = mHandles.find(handle.id);
        if (hit == mHandles.end())
        {
            return false;
        }
        auto it = hit->second;
        auto& b = it->second;
        if (retireFence > mCompleted)
        {
            b.last = std::max(b.last, retireFence);
        }
        if (mCounters.totalReferences > 0)
        {
            --mCounters.totalReferences;
        }
        if (b.refs > 1)
        {
            --b.refs;
            return true;
        }
        b.refs = 0;
        reserveRetirement();
        retireBlock(b);
        mTable.erase(it);
        return true;
    }

    void collect(Serial done)
    {
        verifyOwner();
        if (done < mCompleted)
        {
            throw std::logic_error("MeshStore completion serial regressed");
        }
        mCompleted = done;
        std::size_t write = 0;
        for (std::size_t i = 0; i < mRetired.size(); ++i)
        {
            if (mRetired[i].last <= done)
            {
                releaseSlice(mRetired[i].slice, done);
            }
            else
            {
                mRetired[write++] = mRetired[i];
            }
        }
        mRetired.resize(write);
        mLedger.collect(done);
    }

    void close() noexcept
    {
        for (Index i = 0; i < mPages.size(); ++i)
        {
            if (mPages[i])
            {
                const Serial bytes = mPages[i]->allocatedBytes;
                mBackend.destroyPage(i, mPages[i]->gpu);
                mPages[i].reset();
                mLedger.retire(MemoryDomain::MeshStore, bytes, 0);
            }
        }
        mPages.clear();
        mHandles.clear();
        mTable.clear();
        mRetired.clear();
        mCounters.pages = 0;
        mCounters.totalReferences = 0;
        mCounters.usedSliceBytes = 0;
        mCounters.pageAllocatedBytes = 0;
    }

    // Drop GL handles without issuing deletes when the owning GL context was lost or replaced (F2).
    void abandon() noexcept
    {
        for (Index i = 0; i < mPages.size(); ++i)
        {
            if (mPages[i])
            {
                const Serial bytes = mPages[i]->allocatedBytes;
                mPages[i]->gpu = {};
                mPages[i].reset();
                mLedger.retire(MemoryDomain::MeshStore, bytes, 0);
            }
        }
        mPages.clear();
        mHandles.clear();
        mTable.clear();
        mRetired.clear();
        mCounters.pages = 0;
        mCounters.totalReferences = 0;
        mCounters.usedSliceBytes = 0;
        mCounters.pageAllocatedBytes = 0;
    }

    Stats stats() const
    {
        verifyOwner();
        auto out = mCounters;
        out.live = mTable.size();
        out.retired = mRetired.size();
        return out;
    }

private:
    template<class Upload>
    std::optional<Slice> publish(Key key, Serial revision, const Source& src, bool positionsOnly, Upload& upload)
    {
        verifyOwner();
        const Schema schema{
            src.wide.empty() ? 2u : 4u,
            !src.weights.empty(),
            !src.original.empty(),
            positionsOnly};
        const auto n = src.positions.size() / 4;
        const auto k = src.wide.empty() ? src.narrow.size() : src.wide.size();
        if (!revision || !n || (src.positions.size() % 4) != 0 ||
            n > schema.vertexCapacity(mStreamLimit) ||
            (positionsOnly ? !src.shading.empty() : (n * 12 != src.shading.size())) ||
            (schema.weighted && n * 4 != src.weights.size()) ||
            (schema.original && (!schema.weighted || n * 8 != src.original.size())) ||
            (src.narrow.empty() == src.wide.empty()) || (k % 3) != 0 ||
            k > schema.indexCapacity(mStreamLimit) ||
            (schema.indexBytes == 2 && n > 65536))
        {
            ++mCounters.denials;
            return std::nullopt;
        }

        const auto id = std::pair{key, schema};
        auto it = mTable.find(id);
        const bool replacing = (it != mTable.end());
        if (replacing)
        {
            auto& prev = it->second;
            if (revision < prev.slice.revision)
            {
                ++mCounters.denials;
                return std::nullopt;
            }
            if (revision == prev.slice.revision)
            {
                if (n != prev.slice.vertices || k != prev.slice.indices)
                {
                    ++mCounters.denials;
                    return std::nullopt;
                }
                if (mVerifyBytes && !checkBytes(prev, src, false))
                {
                    ++mCounters.denials;
                    return std::nullopt;
                }
                ++prev.refs;
                ++mCounters.totalReferences;
                ++mCounters.hits;
                return prev.slice;
            }
        }
        reserveRetirement();
        if (mIssued == UINT64_MAX)
        {
            ++mCounters.denials;
            return std::nullopt;
        }

        const Index inheritedRefs = replacing ? it->second.refs : 1u;
        Block next{Slice{Handle{mEpoch, mIssued + 1}, revision, schema, 0, 0, 0, Index(n), Index(k), {}, {}}, 0, inheritedRefs, {}};
        if (!validate(src, next.slice))
        {
            ++mCounters.denials;
            return std::nullopt;
        }
        if (mVerifyBytes)
        {
            checkBytes(next, src, true);
        }
        if (!allocate(next.slice))
        {
            return std::nullopt;
        }

        ++mIssued;
        mCounters.usedSliceBytes += next.slice.bytes();
        try
        {
            if (!replacing)
            {
                it = mTable.try_emplace(id).first;
            }
            mHandles.emplace(mIssued, it);
            mPublishing = true;
            upload(std::as_const(next.slice), mPages[next.slice.page]->gpu);
            mPublishing = false;
        }
        catch (...)
        {
            mPublishing = false;
            mHandles.erase(mIssued);
            if (!replacing && it != mTable.end())
            {
                mTable.erase(it);
            }
            releaseSlice(next.slice, 0);
            throw;
        }

        mCounters.peakSliceBytes = std::max(mCounters.peakSliceBytes, mCounters.usedSliceBytes);
        if (replacing)
        {
            retireBlock(it->second);
        }
        else
        {
            ++mCounters.totalReferences;
        }
        it->second = std::move(next);
        ++mCounters.uploads;
        return it->second.slice;
    }
};
} // namespace render::mesh
