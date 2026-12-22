// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmemoryledger.h"
#include "llmeshcounters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// Content-addressed object-space MeshStore backed by device pages of about 16 MiB in total.
//
// * The key is the content alone (A1): asset or shape digest, LOD, face, stream schema, bind-shape digest.
//   Two volumes with the same shape reach the same slice; an edit is a new key. There is no per-object
//   revision and no exception for an expected case: every outcome is a return value.
// * Each consuming face holds one reference (A2). A replacement acquires the new slice before it releases
//   the old one. The ranges retire at zero, after the fence serial of the last frame that could draw them.
// * Each stream of a page is sized capacity x stride (H9), so a narrow stream never pays for a wide one.
namespace render::mesh
{
using Serial = std::uint64_t;
using Index = std::uint32_t;
using AssetId = std::array<std::uint8_t, 16>;

inline constexpr Index kDefaultPageBytes = 16u * 1024u * 1024u;
// A closed mesh has about two triangles per vertex. The index stream of a page is sized for that.
inline constexpr Index kIndicesPerVertex = 6u;

struct Handle
{
    Serial epoch{};
    Serial id{};
    explicit constexpr operator bool() const noexcept { return epoch != 0 && id != 0; }
    auto operator<=>(const Handle&) const = default;
};

struct Key
{
    AssetId asset{};     // digest of the asset or of the full shape, including the decoded detail
    AssetId bindShape{}; // zero when static; digest of the bind shape matrix when bind-baked
    Index lod{};
    Index face{};
    auto operator<=>(const Key&) const = default;
};

struct Schema
{
    Index indexBytes{2}; // 2 (U16) or 4 (U32)
    bool weighted{false};
    bool original{false}; // pre-bind position and normal, only on weighted pages
    auto operator<=>(const Schema&) const = default;

    constexpr Index vertexStride() const noexcept
    {
        return 16u + 48u + (weighted ? 16u : 0u) + (original ? 32u : 0u);
    }

    constexpr Index vertexCapacity(Index pageBytes) const noexcept
    {
        return pageBytes / (vertexStride() + kIndicesPerVertex * indexBytes);
    }

    constexpr Index indexCapacity(Index pageBytes) const noexcept
    {
        return vertexCapacity(pageBytes) * kIndicesPerVertex;
    }

    // The device bytes of one page: every stream is capacity x stride and the total stays near pageBytes.
    constexpr Serial pageAllocationBytes(Index pageBytes) const noexcept
    {
        return Serial(vertexCapacity(pageBytes)) * vertexStride() +
               Serial(indexCapacity(pageBytes)) * indexBytes;
    }
};

struct Source
{
    std::span<const float> positions{}; // 4 floats per vertex (xyz, 1.0f)
    std::span<const float> shading{};   // 12 floats per vertex (normal4, tangent4, uv4)
    std::span<const float> weights{};   // 4 floats per vertex (joint.weight)
    std::span<const std::uint16_t> narrow{};
    std::span<const std::uint32_t> wide{};
    std::span<const float> original{};  // 8 floats per vertex (pre-bind position4, normal4)
};

struct Slice
{
    Handle handle{};
    Schema schema{};
    Index page{};
    Index vertex{};
    Index index{};
    Index vertices{};
    Index indices{};
    std::array<float, 3> low{};
    std::array<float, 3> high{};

    constexpr Serial bytes() const noexcept
    {
        return Serial(vertices) * schema.vertexStride() + Serial(indices) * schema.indexBytes;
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

enum class Outcome : std::uint8_t
{
    Ok,
    Invalid,
    Full,
    UploadFailed,
    WrongThread
};

// Why a source was refused as invalid (the first thing wrong with it).
enum class InvalidReason : std::uint8_t
{
    Clean,
    Position,  // a NaN or infinite position
    Normal,    // a NaN or infinite normal
    Tangent,   // a NaN or infinite tangent
    Uv,        // a NaN or infinite texture coordinate
    Weights,   // non-finite or out-of-range skin data
    Index,     // an index at or beyond the vertex count
    Shape,     // wrong stream sizes, an empty or over-capacity shape, an index count that is not whole triangles
};

inline constexpr const char* invalidReasonName(InvalidReason r) noexcept
{
    switch (r)
    {
    case InvalidReason::Position: return "non-finite position";
    case InvalidReason::Normal: return "non-finite normal";
    case InvalidReason::Tangent: return "non-finite tangent";
    case InvalidReason::Uv: return "non-finite uv";
    case InvalidReason::Weights: return "bad weights";
    case InvalidReason::Index: return "index out of range";
    case InvalidReason::Shape: return "bad shape";
    case InvalidReason::Clean: break;
    }
    return "none";
}

struct Acquired
{
    Outcome outcome{Outcome::Invalid};
    InvalidReason reason{InvalidReason::Clean}; // set when the outcome is Invalid
    Slice slice{};
    bool created{}; // a new slice was uploaded (false: an existing one gained a reference)
    explicit operator bool() const noexcept { return outcome == Outcome::Ok; }
};

struct Stats
{
    Serial live{};            // resident slices
    Serial references{};      // sum of the references of the live slices
    Serial retiring{};        // slices waiting for a fence
    Serial pages{};
    Serial pageBytes{};
    Serial sliceBytes{};      // bytes of the live and retiring slices
    Serial uploads{};
    Serial hits{};
};

// Sorted, coalesced free list. With n allocations at most n + 1 gaps exist, so a reserve of n + 2 makes
// give() (and so every release) non-throwing.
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

    bool fits(Index count) const noexcept
    {
        return std::any_of(mGaps.begin(), mGaps.end(), [count](Gap g) { return g.size >= count; });
    }

    void reserve(std::size_t n)
    {
        if (mGaps.capacity() < n)
        {
            mGaps.reserve(std::max(n, mGaps.capacity() * 2));
        }
    }

    // fits(count) must hold.
    Index take(Index count) noexcept
    {
        auto g = std::find_if(mGaps.begin(), mGaps.end(), [count](Gap v) { return v.size >= count; });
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

    Index freeTotal() const noexcept
    {
        Index n = 0;
        for (auto g : mGaps) n += g.size;
        return n;
    }
};

struct NullPageBackend
{
    bool createPage(Index, const Schema&, Index, Index, PageBuffers& out) noexcept
    {
        out = {};
        return true;
    }
    void destroyPage(Index, PageBuffers&) noexcept {}
};

template<class Backend = NullPageBackend>
class Store final
{
    struct Page
    {
        Schema schema{};
        Index vertexCapacity{};
        Index indexCapacity{};
        Serial bytes{};
        Ranges vertices;
        Ranges indices;
        Index count{};
        PageBuffers gpu{};

        Page(Schema s, Index pageBytes)
            : schema(s),
              vertexCapacity(s.vertexCapacity(pageBytes)),
              indexCapacity(s.indexCapacity(pageBytes)),
              bytes(s.pageAllocationBytes(pageBytes)),
              vertices(vertexCapacity),
              indices(indexCapacity)
        {
        }
    };

    struct Block
    {
        Slice slice{};
        Index refs{1};
    };

    struct Retirement
    {
        Slice slice{};
        Serial last{};
    };

    using Table = std::map<std::pair<Key, Schema>, Block>;

    MemoryLedger& mLedger;
    Counters& mCounters;
    Backend mBackend;
    Table mTable;
    std::unordered_map<Serial, typename Table::iterator> mHandles;
    std::vector<Retirement> mRetired;
    std::vector<std::optional<Page>> mPages;
    std::thread::id mThread{std::this_thread::get_id()};
    const Serial mEpoch;
    const Index mMaxPages;
    const Index mPageBytes;
    Serial mIssued{};
    Serial mCompleted{};
    Serial mFreeGeneration{};
    Stats mStats{};

    bool onOwner() const noexcept { return std::this_thread::get_id() == mThread; }

    static InvalidReason validate(const Source& src, Slice& s) noexcept
    {
        const auto finite = [](float f) { return std::isfinite(f); };
        if (!std::all_of(src.positions.begin(), src.positions.end(), finite))
        {
            return InvalidReason::Position;
        }
        // The shading stream is normal4, tangent4, uv4 per vertex.
        for (std::size_t i = 0; i < src.shading.size(); ++i)
        {
            if (!finite(src.shading[i]))
            {
                const std::size_t lane = i % 12;
                return lane < 4 ? InvalidReason::Normal : (lane < 8 ? InvalidReason::Tangent : InvalidReason::Uv);
            }
        }
        for (auto stream : {src.weights, src.original})
        {
            if (!std::all_of(stream.begin(), stream.end(), finite))
            {
                return InvalidReason::Weights;
            }
        }
        const auto outside = [&](Index i) { return i >= s.vertices; };
        if (std::any_of(src.narrow.begin(), src.narrow.end(), outside) ||
            std::any_of(src.wide.begin(), src.wide.end(), outside))
        {
            return InvalidReason::Index;
        }
        for (Index i = 0; i < s.vertices; ++i)
        {
            for (Index k = 0; k < 3; ++k)
            {
                const float p = src.positions[4 * std::size_t(i) + k];
                s.low[k] = i ? std::min(p, s.low[k]) : p;
                s.high[k] = i ? std::max(p, s.high[k]) : p;
            }
        }
        if (s.schema.weighted)
        {
            for (float f : src.weights)
            {
                if (f < 0.f || f >= 256.f)
                {
                    return InvalidReason::Weights;
                }
            }
        }
        return InvalidReason::Clean;
    }

    void countInvalid(InvalidReason reason) noexcept
    {
        mCounters.bump(Counter::storeRefusedInvalid);
        switch (reason)
        {
        case InvalidReason::Position: mCounters.bump(Counter::invalidPosition); break;
        case InvalidReason::Normal: mCounters.bump(Counter::invalidNormal); break;
        case InvalidReason::Tangent: mCounters.bump(Counter::invalidTangent); break;
        case InvalidReason::Uv: mCounters.bump(Counter::invalidUv); break;
        case InvalidReason::Weights: mCounters.bump(Counter::invalidWeights); break;
        case InvalidReason::Index: mCounters.bump(Counter::invalidIndex); break;
        case InvalidReason::Shape: mCounters.bump(Counter::invalidShape); break;
        case InvalidReason::Clean: break;
        }
    }

    bool pageFits(const Page& p, const Slice& s) const noexcept
    {
        return p.schema == s.schema && p.vertices.fits(s.vertices) && p.indices.fits(s.indices);
    }

    // Finds room in a resident page or builds a page. Returns Ok, or Full when the page count, the ledger
    // budget or the backend refused. May throw std::bad_alloc only before anything has changed.
    Outcome allocate(Slice& s)
    {
        Index freeSlot = UINT32_MAX;
        for (Index i = 0; i < mPages.size(); ++i)
        {
            if (!mPages[i])
            {
                freeSlot = std::min(freeSlot, i);
            }
            else if (pageFits(*mPages[i], s))
            {
                mPages[i]->vertices.reserve(mPages[i]->count + 3);
                mPages[i]->indices.reserve(mPages[i]->count + 3);
                s.page = i;
                s.vertex = mPages[i]->vertices.take(s.vertices);
                s.index = mPages[i]->indices.take(s.indices);
                ++mPages[i]->count;
                return Outcome::Ok;
            }
        }

        if (freeSlot == UINT32_MAX)
        {
            if (mPages.size() >= mMaxPages)
            {
                return Outcome::Full;
            }
            freeSlot = static_cast<Index>(mPages.size());
            mPages.emplace_back();
        }

        Page page(s.schema, mPageBytes);
        page.vertices.reserve(4);
        page.indices.reserve(4);
        auto reservation = mLedger.tryReserve(MemoryDomain::MeshStore, page.bytes);
        if (!reservation || !mBackend.createPage(freeSlot, page.schema, page.vertexCapacity, page.indexCapacity, page.gpu))
        {
            return Outcome::Full;
        }
        reservation.commit();
        s.page = freeSlot;
        s.vertex = page.vertices.take(s.vertices);
        s.index = page.indices.take(s.indices);
        page.count = 1;
        mStats.pageBytes += page.bytes;
        ++mStats.pages;
        mPages[freeSlot].emplace(std::move(page));
        return Outcome::Ok;
    }

    void destroyPage(Index slot) noexcept
    {
        auto& page = *mPages[slot];
        mBackend.destroyPage(slot, page.gpu);
        mStats.pageBytes -= page.bytes;
        --mStats.pages;
        mLedger.retire(MemoryDomain::MeshStore, page.bytes, 0);
        mPages[slot].reset();
    }

    void freeRanges(const Slice& s) noexcept
    {
        auto& page = *mPages[s.page];
        page.vertices.give(s.vertex, s.vertices);
        page.indices.give(s.index, s.indices);
        ++mFreeGeneration;
        mStats.sliceBytes -= s.bytes();
        if (--page.count == 0)
        {
            // Keep one empty page per schema so a face that comes and goes does not rebuild 16 MiB.
            const bool another = std::any_of(mPages.begin(), mPages.end(), [&](const auto& p) {
                return p && &*p != &page && p->schema == page.schema;
            });
            if (another)
            {
                destroyPage(s.page);
            }
        }
    }

    void detach(const Slice& s, Serial lastUse) noexcept
    {
        if (lastUse <= mCompleted)
        {
            freeRanges(s);
        }
        else
        {
            // Capacity was reserved when the block was created: this does not allocate.
            mRetired.push_back(Retirement{s, lastUse});
        }
    }

public:
    Store(MemoryLedger& ledger,
          Counters& counters,
          Serial deviceEpoch,
          Index maxPageCount,
          Index pageBytes = kDefaultPageBytes,
          Backend backend = {})
        : mLedger(ledger),
          mCounters(counters),
          mBackend(std::move(backend)),
          mEpoch(deviceEpoch ? deviceEpoch : 1),
          mMaxPages(maxPageCount),
          mPageBytes(pageBytes)
    {
    }

    ~Store() { close(); }

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    void adoptCurrentThread() noexcept { mThread = std::this_thread::get_id(); }

    const PageBuffers& pageBuffers(Index page) const noexcept
    {
        static const PageBuffers none{};
        return (page < mPages.size() && mPages[page]) ? mPages[page]->gpu : none;
    }

    // A face that already shows this content takes one more reference without building any source data.
    std::optional<Slice> acquireExisting(const Key& key, const Schema& schema)
    {
        if (!onOwner())
        {
            mCounters.bump(Counter::storeWrongThread);
            return std::nullopt;
        }
        auto it = mTable.find({key, schema});
        if (it == mTable.end())
        {
            return std::nullopt;
        }
        ++it->second.refs;
        ++mStats.references;
        ++mStats.hits;
        return it->second.slice;
    }

    // Cheap test before any source data is built: would a slice of this shape find room (a gap in a resident page,
    // or a page the count and the ledger allow)? Does not change the store.
    bool canFit(const Schema& schema, Index vertices, Index indices) noexcept
    {
        if (vertices > schema.vertexCapacity(mPageBytes) || indices > schema.indexCapacity(mPageBytes))
        {
            return false;
        }
        bool freeSlot = false;
        for (const auto& p : mPages)
        {
            if (!p)
            {
                freeSlot = true;
            }
            else if (p->schema == schema && p->vertices.fits(vertices) && p->indices.fits(indices))
            {
                return true;
            }
        }
        if (!freeSlot && mPages.size() >= mMaxPages)
        {
            return false;
        }
        return static_cast<bool>(mLedger.tryReserve(MemoryDomain::MeshStore, schema.pageAllocationBytes(mPageBytes)));
    }

    // Bumped whenever ranges are given back: a store that refused a slice can be asked again only after it changes.
    Serial freeGeneration() const noexcept { return mFreeGeneration; }

    // Takes one reference: on a hit the existing slice, otherwise a new one is uploaded through upload(slice, gpu),
    // which returns false on failure.
    template<class Upload>
    Acquired acquire(const Key& key, const Source& src, Upload&& upload)
    {
        if (!onOwner())
        {
            mCounters.bump(Counter::storeWrongThread);
            return {Outcome::WrongThread, InvalidReason::Clean, {}, false};
        }
        const Schema schema{src.wide.empty() ? 2u : 4u, !src.weights.empty(), !src.original.empty()};
        if (auto hit = acquireExisting(key, schema))
        {
            return {Outcome::Ok, InvalidReason::Clean, *hit, false};
        }

        const std::size_t n = src.positions.size() / 4;
        const std::size_t k = src.wide.empty() ? src.narrow.size() : src.wide.size();
        if (!n || (src.positions.size() % 4) != 0 || n > schema.vertexCapacity(mPageBytes) ||
            n * 12 != src.shading.size() ||
            (schema.weighted && n * 4 != src.weights.size()) ||
            (schema.original && (!schema.weighted || n * 8 != src.original.size())) ||
            (src.narrow.empty() == src.wide.empty()) || !k || (k % 3) != 0 ||
            k > schema.indexCapacity(mPageBytes) ||
            (schema.indexBytes == 2 && n > 65536))
        {
            countInvalid(InvalidReason::Shape);
            return {Outcome::Invalid, InvalidReason::Shape, {}, false};
        }

        Slice slice{Handle{mEpoch, mIssued + 1}, schema, 0, 0, 0, Index(n), Index(k), {}, {}};
        if (const InvalidReason why = validate(src, slice); why != InvalidReason::Clean)
        {
            countInvalid(why);
            return {Outcome::Invalid, why, {}, false};
        }

        try
        {
            // Everything that can throw happens before any state changes.
            const std::size_t need = mRetired.size() + mTable.size() + 1;
            if (mRetired.capacity() < need)
            {
                mRetired.reserve(std::max(need, mRetired.capacity() * 2));
            }
            mLedger.reserveRetirementCapacity(2);
            if (allocate(slice) != Outcome::Ok)
            {
                mCounters.bump(Counter::storeRefusedFull);
                return {Outcome::Full, InvalidReason::Clean, {}, false};
            }
        }
        catch (const std::bad_alloc&)
        {
            mCounters.bump(Counter::storeRefusedFull);
            return {Outcome::Full, InvalidReason::Clean, {}, false};
        }

        if (!upload(std::as_const(slice), mPages[slice.page]->gpu))
        {
            auto& page = *mPages[slice.page];
            page.vertices.give(slice.vertex, slice.vertices);
            page.indices.give(slice.index, slice.indices);
            --page.count;
            mCounters.bump(Counter::storeUploadFailed);
            return {Outcome::UploadFailed, InvalidReason::Clean, {}, false};
        }

        ++mIssued;
        mStats.sliceBytes += slice.bytes();
        ++mStats.uploads;
        ++mStats.references;
        try
        {
            auto it = mTable.try_emplace({key, schema}, Block{slice, 1}).first;
            mHandles.emplace(slice.handle.id, it);
        }
        catch (const std::bad_alloc&)
        {
            // The map could not take the entry: undo without leaving a half-registered slice.
            auto& page = *mPages[slice.page];
            page.vertices.give(slice.vertex, slice.vertices);
            page.indices.give(slice.index, slice.indices);
            --page.count;
            mStats.sliceBytes -= slice.bytes();
            --mStats.references;
            mTable.erase({key, schema});
            mCounters.bump(Counter::storeRefusedFull);
            return {Outcome::Full, InvalidReason::Clean, {}, false};
        }
        return {Outcome::Ok, InvalidReason::Clean, slice, true};
    }

    // Adds a reference to a resident slice (a second consumer of the same face data).
    bool addReference(Handle handle) noexcept
    {
        if (!onOwner() || handle.epoch != mEpoch)
        {
            return false;
        }
        auto h = mHandles.find(handle.id);
        if (h == mHandles.end())
        {
            return false;
        }
        ++h->second->second.refs;
        ++mStats.references;
        return true;
    }

    Index references(Handle handle) const noexcept
    {
        if (!onOwner() || handle.epoch != mEpoch)
        {
            return 0;
        }
        auto h = mHandles.find(handle.id);
        return h == mHandles.end() ? 0 : h->second->second.refs;
    }

    std::optional<Slice> find(Handle handle) const noexcept
    {
        if (!onOwner() || handle.epoch != mEpoch)
        {
            return std::nullopt;
        }
        auto h = mHandles.find(handle.id);
        if (h == mHandles.end())
        {
            return std::nullopt;
        }
        return h->second->second.slice;
    }

    // Drops one reference. At zero the ranges retire after `lastUse`, the fence serial of the last frame
    // that could draw them (a serial at or below the completed one frees them now).
    bool release(Handle handle, Serial lastUse) noexcept
    {
        if (!onOwner() || handle.epoch != mEpoch)
        {
            mCounters.bump(Counter::storeStaleRelease);
            return false;
        }
        auto h = mHandles.find(handle.id);
        if (h == mHandles.end())
        {
            mCounters.bump(Counter::storeStaleRelease);
            return false;
        }
        auto it = h->second;
        --mStats.references;
        if (--it->second.refs > 0)
        {
            return true;
        }
        const Slice slice = it->second.slice;
        mHandles.erase(h);
        mTable.erase(it);
        detach(slice, lastUse);
        return true;
    }

    // Frees the ranges whose last frame has completed.
    void collect(Serial completed) noexcept
    {
        if (!onOwner() || completed < mCompleted)
        {
            return;
        }
        mCompleted = completed;
        std::size_t write = 0;
        for (std::size_t i = 0; i < mRetired.size(); ++i)
        {
            if (mRetired[i].last <= completed)
            {
                freeRanges(mRetired[i].slice);
            }
            else
            {
                mRetired[write++] = mRetired[i];
            }
        }
        mRetired.resize(write);
        mLedger.collect(completed);
    }

    void close() noexcept
    {
        for (Index i = 0; i < mPages.size(); ++i)
        {
            if (mPages[i])
            {
                destroyPage(i);
            }
        }
        reset();
    }

    // The GL context is lost or foreign: forget every name without issuing a single delete.
    void abandon() noexcept
    {
        for (Index i = 0; i < mPages.size(); ++i)
        {
            if (mPages[i])
            {
                mPages[i]->gpu = {};
                mStats.pageBytes -= mPages[i]->bytes;
                mLedger.retire(MemoryDomain::MeshStore, mPages[i]->bytes, 0);
                mPages[i].reset();
            }
        }
        reset();
    }

    Stats stats() const noexcept
    {
        Stats out = mStats;
        out.live = mTable.size();
        out.retiring = mRetired.size();
        return out;
    }

private:
    void reset() noexcept
    {
        mPages.clear();
        mHandles.clear();
        mTable.clear();
        mRetired.clear();
        mStats.pages = 0;
        mStats.pageBytes = 0;
        mStats.sliceBytes = 0;
        mStats.references = 0;
    }
};
} // namespace render::mesh
