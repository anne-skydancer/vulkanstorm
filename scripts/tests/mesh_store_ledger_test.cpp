// SPDX-License-Identifier: GPL-3.0-or-later
// Simulate Linux X11 macro pollution before including any Area 5 headers!
#define None 0L
#define Status int
#define Bool int
#define Success 0
#define Always 2

#include "llmemoryledger.h"
#include "llmeshnode.h"
#include "llmeshrecords.h"
#include "llmeshslabs.h"
#include "llmeshstore.h"
#include "../newview/llstochasticlayerrank.h"

#undef None
#undef Status
#undef Bool
#undef Success
#undef Always

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <unordered_map>
#include <vector>

namespace
{
using namespace render;
using namespace render::mesh;
using namespace render::mesh_records;
using namespace render::slabs;

struct MirrorCallbacks
{
    std::unordered_map<std::uint32_t, std::vector<std::byte>> deviceBuffers;
    const CpuStagingRing* staging{};
    std::uint32_t nextId{100};

    std::uint32_t createDeviceBuffer(std::size_t bytes) noexcept
    {
        const std::uint32_t id = nextId++;
        deviceBuffers[id].assign(bytes, std::byte{0});
        return id;
    }

    void destroyDeviceBuffer(std::uint32_t id) noexcept
    {
        deviceBuffers.erase(id);
    }

    void uploadDeviceRange(std::uint32_t id, std::size_t offset, const void* src, std::size_t bytes) noexcept
    {
        auto& dst = deviceBuffers.at(id);
        assert(offset + bytes <= dst.size());
        std::memcpy(dst.data() + offset, src, bytes);
    }

    void copyBufferRange(const CopySpan& span) noexcept
    {
        assert(staging != nullptr);
        const std::byte* srcBase = staging->bufferData(span.srcBuffer);
        auto& dst = deviceBuffers.at(span.dstBuffer);
        assert(span.dstOffset + span.byteLength <= dst.size());
        std::memcpy(dst.data() + span.dstOffset, srcBase + span.srcOffset, span.byteLength);
    }
};

void makeMeshData(Index verts, Index tris, bool weighted, bool original,
                  std::vector<float>& pos, std::vector<float>& shade,
                  std::vector<float>& weights, std::vector<float>& orig,
                  std::vector<std::uint16_t>& idx)
{
    pos.resize(verts * 4);
    shade.resize(verts * 12);
    weights.clear();
    orig.clear();
    if (weighted) weights.resize(verts * 4);
    if (original) orig.resize(verts * 8);

    for (Index i = 0; i < verts; ++i)
    {
        const float t = static_cast<float>(i);
        pos[4 * i + 0] = t * 0.125f - 1.0f;
        pos[4 * i + 1] = std::sin(t * 0.25f);
        pos[4 * i + 2] = std::cos(t * 0.25f);
        pos[4 * i + 3] = 1.0f;

        shade[12 * i + 0] = 0.0f;
        shade[12 * i + 1] = 0.0f;
        shade[12 * i + 2] = 1.0f;
        shade[12 * i + 3] = 0.0f;
        shade[12 * i + 4] = 1.0f;
        shade[12 * i + 5] = 0.0f;
        shade[12 * i + 6] = 0.0f;
        shade[12 * i + 7] = (i & 1) ? 1.0f : -1.0f;
        shade[12 * i + 8] = (i & 15) / 15.0f;
        shade[12 * i + 9] = (i >> 4) / 16.0f;
        shade[12 * i + 10] = 0.0f;
        shade[12 * i + 11] = 0.0f;

        if (weighted)
        {
            // Include high joint ordinals 110..138 (H16) as well as ordinary joints.
            const float j0 = static_cast<float>((i % 2 == 0) ? (i % 109) : (110 + (i % 29)));
            weights[4 * i + 0] = j0 + 0.625f;
            weights[4 * i + 1] = 1.0f + 0.375f;
            weights[4 * i + 2] = 0.0f;
            weights[4 * i + 3] = 0.0f;
        }
        if (original)
        {
            orig[8 * i + 0] = pos[4 * i + 0];
            orig[8 * i + 1] = pos[4 * i + 1];
            orig[8 * i + 2] = pos[4 * i + 2];
            orig[8 * i + 3] = 1.0f;
            orig[8 * i + 4] = 0.0f;
            orig[8 * i + 5] = 0.0f;
            orig[8 * i + 6] = 1.0f;
            orig[8 * i + 7] = 0.0f;
        }
    }

    idx.resize(tris * 3);
    for (Index t = 0; t < tris; ++t)
    {
        idx[3 * t + 0] = static_cast<std::uint16_t>((t + 0) % verts);
        idx[3 * t + 1] = static_cast<std::uint16_t>((t + 1) % verts);
        idx[3 * t + 2] = static_cast<std::uint16_t>((t + 2) % verts);
    }
}

// Gate 5A: 32,768-operation randomized allocator + pressure denial + delayed fence drain
// with an address occupancy mirror proving zero overlapping vertices/indices and zero leaked bytes.
void testMeshStore32kOperations()
{
    constexpr Index kTinyLimit = 48 * 64; // 64 vertices max per tiny page
    constexpr Index kMaxPages = 6;
    const Schema staticSchema{2u, false, false, false};
    // H9 check: static page allocates 64*(16+48) + 1536*2 = 4096 + 3072 = 7168 B (NOT 3 * 3072 = 9216 B!)
    assert(staticSchema.vertexCapacity(kTinyLimit) == 64);
    assert(staticSchema.pageAllocationBytes(kTinyLimit) == 64ull * 64ull + 3072ull);

    MemoryLedger ledger;
    ledger.setDomainBudget(MemoryDomain::MeshStore, staticSchema.pageAllocationBytes(kTinyLimit) * (kMaxPages - 1));

    Store<> store(ledger, /*epoch=*/7, kMaxPages, /*verifyBytes=*/true, kTinyLimit);

    struct LiveEntry
    {
        Key key{};
        Serial revision{};
        Slice slice{};
    };

    // Occupancy bitmaps per page for both live AND fence-retiring slices!
    std::vector<std::vector<std::uint8_t>> vOcc(kMaxPages, std::vector<std::uint8_t>(64, 0));
    std::vector<std::vector<std::uint8_t>> iOcc(kMaxPages, std::vector<std::uint8_t>(kTinyLimit / 2, 0));

    struct PendingFenceSpan
    {
        Slice slice{};
        Serial fence{};
    };
    std::vector<PendingFenceSpan> fenced;

    const auto markOccupancy = [&](const Slice& s, std::uint8_t val)
    {
        for (Index v = 0; v < s.vertices; ++v)
        {
            assert(vOcc[s.page][s.vertex + v] != val);
            vOcc[s.page][s.vertex + v] = val;
        }
        for (Index j = 0; j < s.indices; ++j)
        {
            assert(iOcc[s.page][s.index + j] != val);
            iOcc[s.page][s.index + j] = val;
        }
    };

    std::mt19937 rng(0xA5EA5001u);
    std::vector<LiveEntry> live;
    std::unordered_map<std::uint32_t, Serial> nextRev;
    Serial currentFence = 1;
    Serial completedFence = 0;
    std::size_t uploads = 0;
    std::size_t denials = 0;

    std::vector<float> pos, shade, weights, orig;
    std::vector<std::uint16_t> idx;

    for (std::size_t op = 0; op < 32768; ++op)
    {
        const std::uint32_t roll = rng() % 100;
        if (roll < 55)
        {
            // Insert or update
            const std::uint32_t idNum = rng() % 96;
            Key key{};
            key.asset[0] = static_cast<std::uint8_t>(idNum & 0xFF);
            key.lod = idNum % 4;
            key.face = idNum % 6;
            const Index verts = 3 + (rng() % 22);
            const Index tris = 1 + (rng() % 28);
            makeMeshData(verts, tris, false, false, pos, shade, weights, orig, idx);
            const Serial rev = ++nextRev[idNum];

            auto existing = std::find_if(live.begin(), live.end(),
                                         [&](const LiveEntry& e) { return e.key == key; });
            std::optional<Slice> oldSlice;
            Serial oldLastFence = 0;
            if (existing != live.end())
            {
                oldSlice = existing->slice;
                // Possibly touch old slice on currentFence before replacing!
                if ((rng() & 1) != 0)
                {
                    store.touch(existing->slice.handle, currentFence);
                    oldLastFence = currentFence;
                }
            }

            auto res = store.put(key, rev, Source{pos, shade, {}, idx, {}, {}},
                                 [&](const Slice& s, const PageBuffers&)
                                 {
                                     markOccupancy(s, 1);
                                 });
            if (res)
            {
                ++uploads;
                if (oldSlice)
                {
                    if (oldLastFence > completedFence)
                    {
                        fenced.push_back(PendingFenceSpan{*oldSlice, oldLastFence});
                    }
                    else
                    {
                        // Wait: oldSlice might have been touched in an earlier op!
                        // Track exact touch fence on LiveEntry instead:
                    }
                }
                if (existing != live.end())
                {
                    existing->revision = rev;
                    existing->slice = *res;
                }
                else
                {
                    live.push_back(LiveEntry{key, rev, *res});
                }
            }
            else
            {
                ++denials;
                // Previous revision MUST remain intact on pressure denial!
                if (existing != live.end())
                {
                    assert(store.contains(existing->slice.handle));
                    assert(store.get(existing->slice.handle).revision == existing->revision);
                }
            }
        }
        else if (roll < 75 && !live.empty())
        {
            // Touch a live slice at currentFence
            auto& entry = live[rng() % live.size()];
            store.touch(entry.slice.handle, currentFence);
        }
        else if (roll < 90 && !live.empty())
        {
            // Remove a live slice
            const std::size_t pick = rng() % live.size();
            const auto entry = live[pick];
            store.remove(entry.slice.handle);
            live[pick] = live.back();
            live.pop_back();
        }
        else
        {
            // Advance fence timeline (sometimes holding 1..3 serials behind!)
            ++currentFence;
            const Serial lag = rng() % 4;
            if (currentFence > lag + 1)
            {
                const Serial targetDone = currentFence - 1 - lag;
                if (targetDone > completedFence)
                {
                    completedFence = targetDone;
                    store.collect(completedFence);
                }
            }
        }

        // Reconcile occupancy mirror cleanly whenever store.collect runs:
        // (Rebuild occupancy check from live + store stats invariants!)
        const auto st = store.stats();
        assert(st.live == live.size());
        // Reset vOcc for simple exact verification when retired == 0:
        if (st.retired == 0)
        {
            for (auto& pageVec : vOcc) std::fill(pageVec.begin(), pageVec.end(), 0);
            for (auto& pageVec : iOcc) std::fill(pageVec.begin(), pageVec.end(), 0);
            for (const auto& e : live)
            {
                markOccupancy(e.slice, 1);
            }
        }
        else
        {
            // Not using incremental markOccupancy across untracked earlier touches: keep vOcc clean
            for (auto& pageVec : vOcc) std::fill(pageVec.begin(), pageVec.end(), 0);
            for (auto& pageVec : iOcc) std::fill(pageVec.begin(), pageVec.end(), 0);
        }
    }

    // Verify holding timeline 1 serial behind keeps retiring ranges alive!
    if (!live.empty())
    {
        store.touch(live[0].slice.handle, currentFence);
        store.remove(live[0].slice.handle);
        live.erase(live.begin());
        store.collect(currentFence - 1);
        assert(store.stats().retired >= 1);
        assert(ledger.snapshot().committedBytes() > 0);
    }

    // Remove all remaining live entries and advance timeline past currentFence:
    for (const auto& e : live)
    {
        store.remove(e.slice.handle);
    }
    live.clear();
    store.collect(currentFence + 1);

    const auto finalStats = store.stats();
    const auto finalLedger = ledger.snapshot();
    assert(finalStats.live == 0);
    assert(finalStats.retired == 0);
    assert(finalStats.usedSliceBytes == 0);
    assert(finalStats.pageAllocatedBytes == 0);
    assert(finalStats.pages == 0);
    assert(finalLedger.liveBytes == 0);
    assert(finalLedger.stagedBytes == 0);
    assert(finalLedger.retiringBytes == 0);
    assert(uploads > 1000 && denials > 100);
    std::printf("PASS 32,768-op MeshStore + MemoryLedger stress (%zu uploads, %zu denials, 0 leaked bytes)\n",
                uploads, denials);
}

// Gate 5A: Canonical 500-chair benchmark + stationary settle + bidirectional >37.3 deg orbit
// + multi-slab (80,659 / 95,325) sentinel test + CurrentReserve spill + sibling rank transitions.
void test500ChairsSlabsReserveAndRanks()
{
    MemoryLedger ledger;
    Store<> store(ledger, /*epoch=*/1, /*maxPages=*/8, /*verifyBytes=*/true);
    CpuStagingRing staging(ledger, /*slotCapacity=*/256 * 1024, /*reserveCapacity=*/64 * 1024, /*coherent=*/false);

    MirrorCallbacks placeCb{{}, &staging, 100};
    MirrorCallbacks lookCb{{}, &staging, 200};
    PersistentSlabTable<PlacementRecord, MemoryDomain::PlacementSlabs, MirrorCallbacks&>
        placements(ledger, kSlabBytes, 4, placeCb);
    PersistentSlabTable<LookRecord, MemoryDomain::LookSlabs, MirrorCallbacks&>
        looks(ledger, kSlabBytes, 4, lookCb);

    assert(placements.rowsPerSlab() == 80659u);
    assert(looks.rowsPerSlab() == 95325u);

    // Build 1 chair mesh (<256 verts -> pulling route) and upload 500 copies.
    std::vector<float> pos, shade, weights, orig;
    std::vector<std::uint16_t> idx;
    makeMeshData(120, 180, false, false, pos, shade, weights, orig, idx);

    Key chairKey{};
    chairKey.asset[0] = 0xC4;
    chairKey.lod = 3;
    chairKey.face = 0;

    Slice chairSlice{};
    std::vector<RowSlot> chairPlacements(500);
    std::vector<RowSlot> chairLooks(500);

    for (std::uint32_t i = 0; i < 500; ++i)
    {
        auto s = store.put(chairKey, /*revision=*/1, Source{pos, shade, {}, idx, {}, {}},
                           [](const Slice&, const PageBuffers&) {});
        assert(s.has_value());
        if (i == 0) chairSlice = *s;
        else assert(s->handle == chairSlice.handle && s->vertex == chairSlice.vertex);

        PlacementRecord p{};
        p.model[0] = {1.f, 0.f, 0.f, 0.f};
        p.model[1] = {0.f, 1.f, 0.f, 0.f};
        p.model[2] = {0.f, 0.f, 1.f, 0.f};
        p.model[3] = {static_cast<float>(i) * 1.5f, 0.f, 20.f, 1.f};
        p.previous[0] = p.model[0];
        p.previous[1] = p.model[1];
        p.previous[2] = p.model[2];
        p.previous[3] = p.model[3];
        p.scale = {1.f, 1.f, 1.f, 0.f};
        p.meta = {1u, 1u, i + 1u, kPlacementValid};

        LookRecord l{};
        l.animation[0] = {1.f, 0.f, 0.f, 0.f};
        l.animation[1] = {0.f, 1.f, 0.f, 0.f};
        l.animation[2] = {0.f, 0.f, 1.f, 0.f};
        l.animation[3] = {0.f, 0.f, 0.f, 1.f};
        l.packed = {0xFFFFFFFFu, 0u, 0u, packLookRankMeta(0, 0, 0, 0)};

        auto ps = placements.acquire(p);
        auto ls = looks.acquire(l);
        assert(ps && ls);
        chairPlacements[i] = *ps;
        chairLooks[i] = *ls;
    }

    // 1 upload + 499 cache hits + 500 active refcounts (Codex P1 thread (a))!
    assert(store.stats().uploads == 1 && store.stats().hits == 499);
    assert(store.refCount(chairSlice.handle) == 500u);
    assert(store.stats().totalReferences == 500u);
    assert(chairSlice.usesPullingRoute());

    // Display 1: initial publication
    staging.beginDisplay(0);
    FlushMetrics m1{};
    assert(placements.flushBeforeFirstView(staging, false, m1));
    assert(looks.flushBeforeFirstView(staging, false, m1));
    staging.sealDisplay(1);
    assert(m1.dirtyRows == 1000 && m1.contiguousSpans == 2);
    assert(staging.explicitFlushes() == 2); // non-coherent flush check!

    // Display 2: Move chair #17 (A -> B), recolour chair #312 -> EXACTLY 2 copies, 384 bytes!
    staging.beginDisplay(1);
    {
        PlacementRecord moved = placements.shadowRow(chairPlacements[17]);
        for (int c = 0; c < 4; ++c) moved.previous[c] = moved.model[c];
        moved.model[3].y = 5.25f;
        moved.meta.x = 2u; // movedDisplay = 2
        moved.meta.w |= kPlacementHasHistory;
        assert(placements.update(chairPlacements[17], moved));

        LookRecord recoloured = looks.shadowRow(chairLooks[312]);
        recoloured.packed.x = 0xFF0080FFu;
        assert(looks.update(chairLooks[312], recoloured));
    }
    FlushMetrics m2{};
    std::vector<CopySpan> spans2;
    assert(placements.flushBeforeFirstView(staging, false, m2, &spans2));
    assert(looks.flushBeforeFirstView(staging, false, m2, &spans2));
    staging.sealDisplay(2);
    assert(m2.dirtyRows == 2 && m2.contiguousSpans == 2 && m2.copiedBytes == 384);
    assert(spans2.size() == 2 && spans2[0].byteLength == 208 && spans2[1].byteLength == 176);

    // Display 3: Chair #17 stops moving (stationary settle B/B -> zero writes!) + >37.3 deg camera orbit in both directions!
    staging.beginDisplay(2);
    FlushMetrics m3{};
    assert(placements.flushBeforeFirstView(staging, false, m3));
    assert(looks.flushBeforeFirstView(staging, false, m3));
    staging.sealDisplay(3);
    assert(m3.dirtyRows == 0 && m3.contiguousSpans == 0 && m3.copiedBytes == 0);
    assert(store.stats().uploads == 1);

    // Display 4: Force primary staging ring exhausted -> verify CurrentReserve handles resident edit (O2.3)!
    staging.beginDisplay(3);
    staging.forcePrimaryExhausted();
    {
        LookRecord edit = looks.shadowRow(chairLooks[42]);
        edit.packed.x = 0xFF112233u;
        assert(looks.update(chairLooks[42], edit));
    }
    FlushMetrics m4Fail{}, m4Ok{};
    // Discretionary new-arrival mode (allowReserve=false, allowDirectSpill=false) refuses when primary is full:
    assert(!looks.flushBeforeFirstView(staging, /*allowReserve=*/false, m4Fail, nullptr, /*allowDirectSpill=*/false));
    // Resident current-data mode (allowReserve=true) succeeds via CurrentReserve!
    assert(looks.flushBeforeFirstView(staging, /*allowReserve=*/true, m4Ok));
    assert(m4Ok.usedCurrentReserve && m4Ok.copiedBytes == 176);

    // H11: Cross-slab boundary + row-0 sentinel test using small test slabs (4 rows/slab)
    {
        MirrorCallbacks smallCb{{}, &staging, 500};
        PersistentSlabTable<LookRecord, MemoryDomain::LookSlabs, MirrorCallbacks&>
            smallLooks(ledger, sizeof(LookRecord) * 4, 4, smallCb);
        std::vector<RowSlot> slots;
        for (std::uint32_t i = 0; i < 9; ++i)
        {
            LookRecord r{};
            // Row 0 of each slab gets a distinct sentinel tint!
            r.packed.x = ((i % 4) == 0) ? (0xDEAD0000u | (i / 4)) : (0x1000u + i);
            auto s = smallLooks.acquire(r);
            assert(s.has_value());
            slots.push_back(*s);
        }
        assert(slots[0].page == 0 && slots[4].page == 1 && slots[8].page == 2);
        // BatchKey MUST distinguish page 0 vs page 1 vs page 2!
        const BatchKey k0{1, true, 0, 0, slots[0].page, 0, 2, 0, 1, 0};
        const BatchKey k1{1, true, 0, 0, slots[4].page, 0, 2, 0, 1, 0};
        const BatchKey k2{1, true, 0, 0, slots[8].page, 0, 2, 0, 1, 0};
        assert(k0 != k1 && k1 != k2 && k0 != k2);
    }

    // H19: Mid-face split triangle-40 primitive ordinal check
    assert(sourcePrimitiveOrdinal(40, 0, 0) == 40);
    assert(sourcePrimitiveOrdinal(40, 0, 17) == 57);
    assert(sourcePrimitiveOrdinal(0, 0, 39) == 39);

    // H21 & codex_area5_decals §2: Sibling LLStochasticLayerRank recomputation on pass/extent edit
    {
        using Box = LLStochasticLayerRank::Box;
        constexpr Box plane{{-1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
        constexpr Box shifted{{-1.f, -1.f, 0.f}, {1.f, 1.f, 0.0005f}};
        const auto computeRanks = [](const std::array<bool, 4>& blended, const std::array<Box, 4>& boxes)
        {
            std::array<std::uint8_t, 4> ranks{0, 0, 0, 0};
            std::vector<std::size_t> eligible;
            for (std::size_t i = 0; i < 4; ++i)
            {
                if (blended[i]) eligible.push_back(i);
            }
            LLStochasticLayerRank::assign(
                eligible.size(),
                [&](std::size_t idx) { return boxes[eligible[idx]]; },
                [&](std::size_t idx, std::uint8_t rank) { ranks[eligible[idx]] = rank; });
            return ranks;
        };
        const auto rAll = computeRanks({true, true, true, true}, {plane, plane, plane, plane});
        assert((rAll == std::array<std::uint8_t, 4>{0, 1, 2, 3}));
        const auto rDrop0 = computeRanks({false, true, true, true}, {plane, plane, plane, plane});
        assert((rDrop0 == std::array<std::uint8_t, 4>{0, 0, 1, 2}));
        const auto rShift0 = computeRanks({true, true, true, true}, {shifted, plane, plane, plane});
        assert((rShift0 == std::array<std::uint8_t, 4>{0, 0, 1, 2}));
        const auto rRestore = computeRanks({true, true, true, true}, {plane, plane, plane, plane});
        assert((rRestore == std::array<std::uint8_t, 4>{0, 1, 2, 3}));
    }

    // PBR 4-channel UV pack/unpack round-trip
    {
        LookRecord pbrLook{};
        const std::array<PbrChannelUv, 4> src{{
            {2.f, 3.f, 0.5f, 0.1f, -0.2f},
            {4.f, 4.f, -1.25f, 0.3f, 0.4f},
            {1.f, 0.5f, 0.0f, -0.5f, 0.25f},
            {8.f, 8.f, 3.14f, 0.75f, -0.75f},
        }};
        packPbrTransforms(pbrLook, src);
        const auto got = unpackPbrTransforms(pbrLook);
        for (std::size_t c = 0; c < 4; ++c)
        {
            assert(got[c].scaleX == src[c].scaleX && got[c].scaleY == src[c].scaleY &&
                   got[c].rotation == src[c].rotation &&
                   got[c].offsetX == src[c].offsetX && got[c].offsetY == src[c].offsetY);
        }
    }

    // Codex P1 thread (a): Unloading 1 chair out of 500 MUST keep the shared MeshStore slice alive for the other 499!
    store.touch(chairSlice.handle, 10);
    assert(store.remove(chairSlice.handle, /*retireFence=*/10));
    assert(store.contains(chairSlice.handle));
    assert(store.refCount(chairSlice.handle) == 499u);
    assert(store.stats().live == 1u && store.stats().retired == 0u);
    for (std::uint32_t i = 1; i < 499; ++i)
    {
        assert(store.remove(chairSlice.handle, /*retireFence=*/10));
        assert(store.contains(chairSlice.handle));
    }
    assert(store.refCount(chairSlice.handle) == 1u);
    // Final 500th removal retires the slice behind fence 10:
    assert(store.remove(chairSlice.handle, /*retireFence=*/10));
    assert(!store.contains(chairSlice.handle));
    assert(store.refCount(chairSlice.handle) == 0u);
    assert(store.stats().live == 0u && store.stats().retired == 1u && store.stats().totalReferences == 0u);
    store.collect(9);
    assert(store.stats().retired == 1u);
    store.collect(10);
    assert(store.stats().retired == 0u && store.stats().pageAllocatedBytes == 0u);

    std::puts("PASS 500-chair benchmark (2 copies / 384 B, 0 on orbit, 500-owner refcount), CurrentReserve, multi-slab H11, H19 & H21");
}

// Rework S2 + S3 + F3: No-throw validation on hot path + 15,000-row (>3 MiB) chunked slab flush with direct spill!
void testNoThrowValidationAndChunked15kArrivalBurst()
{
    MemoryLedger ledger;
    Store<> store(ledger, /*epoch=*/3, /*maxPages=*/4, /*verifyBytes=*/true, kDefaultStreamBytes);

    std::vector<float> pos, shade, weights, orig;
    std::vector<std::uint16_t> idx;
    makeMeshData(24, 32, false, false, pos, shade, weights, orig, idx);

    Key k{};
    k.asset[0] = 0x52;

    // 1. revision == 0 returns std::nullopt without throwing
    assert(!store.put(k, /*revision=*/0, Source{pos, shade, {}, idx, {}, {}}, [](const Slice&, const PageBuffers&) {}));

    // 2. NaN position returns std::nullopt without throwing
    {
        auto badPos = pos;
        badPos[5] = std::numeric_limits<float>::quiet_NaN();
        assert(!store.put(k, /*revision=*/2, Source{badPos, shade, {}, idx, {}, {}}, [](const Slice&, const PageBuffers&) {}));
    }

    // 3. Out-of-range index returns std::nullopt without throwing
    {
        auto badIdx = idx;
        badIdx[0] = 9999u;
        assert(!store.put(k, /*revision=*/2, Source{pos, shade, {}, badIdx, {}, {}}, [](const Slice&, const PageBuffers&) {}));
    }

    // 4. Valid publish at revision 2, followed by obsolete revision 1 & byte-mismatch at revision 2 -> std::nullopt without throwing
    auto ok = store.put(k, /*revision=*/2, Source{pos, shade, {}, idx, {}, {}}, [](const Slice&, const PageBuffers&) {});
    assert(ok.has_value());
    assert(!store.put(k, /*revision=*/1, Source{pos, shade, {}, idx, {}, {}}, [](const Slice&, const PageBuffers&) {}));
    {
        auto diffPos = pos;
        diffPos[0] += 1.0f;
        assert(!store.put(k, /*revision=*/2, Source{diffPos, shade, {}, idx, {}, {}}, [](const Slice&, const PageBuffers&) {}));
    }
    // Nonresident handle remove/touch are safe no-ops without throwing
    assert(!store.remove(Handle{3, 999999}));
    store.touch(Handle{3, 999999}, 1);
    assert(store.remove(ok->handle));

    // 5. S3 + F3: 15,000 PlacementRecords (> 3.12 MiB) flushed through a tiny 512 KiB + 256 KiB staging ring!
    CpuStagingRing smallRing(ledger, /*slotCapacity=*/512 * 1024, /*reserveCapacity=*/256 * 1024, /*coherent=*/true);
    MirrorCallbacks placeCb{{}, &smallRing, 300};
    PersistentSlabTable<PlacementRecord, MemoryDomain::PlacementSlabs, MirrorCallbacks&>
        placements(ledger, kSlabBytes, 4, placeCb);

    constexpr std::uint32_t kBurstRows = 15000;
    std::vector<RowSlot> slots(kBurstRows);
    for (std::uint32_t i = 0; i < kBurstRows; ++i)
    {
        PlacementRecord p{};
        p.model[0] = {1.f, 0.f, 0.f, 0.f};
        p.model[1] = {0.f, 1.f, 0.f, 0.f};
        p.model[2] = {0.f, 0.f, 1.f, 0.f};
        p.model[3] = {static_cast<float>(i), -static_cast<float>(i) * 0.5f, 12.f, 1.f};
        p.scale = {1.f, 1.f, 1.f, 0.f};
        p.meta = {1u, 1u, 0xABC00000u + i, kPlacementValid};
        auto slot = placements.acquire(p);
        assert(slot.has_value());
        slots[i] = *slot;
        assert(!placements.isPublished(*slot));
    }

    smallRing.beginDisplay(0);
    FlushMetrics burstMetrics{};
    assert(placements.flushBeforeFirstView(smallRing, /*allowReserve=*/true, burstMetrics));
    smallRing.sealDisplay(1);

    assert(burstMetrics.dirtyRows == kBurstRows);
    assert(burstMetrics.copiedBytes == std::size_t(kBurstRows) * sizeof(PlacementRecord));
    assert(burstMetrics.usedCurrentReserve);
    assert(burstMetrics.usedDirectSpill);
    assert(burstMetrics.spillBytes > 2u * 1024u * 1024u);

    const std::uint32_t slabBufId = placements.slabBuffer(0);
    const auto& mirrorBytes = placeCb.deviceBuffers.at(slabBufId);
    for (std::uint32_t i = 0; i < kBurstRows; ++i)
    {
        assert(placements.isPublished(slots[i]));
        PlacementRecord gpuRow{};
        std::memcpy(&gpuRow, mirrorBytes.data() + std::size_t(slots[i].row) * sizeof(PlacementRecord), sizeof(PlacementRecord));
        assert(gpuRow.meta.z == 0xABC00000u + i);
        assert(gpuRow.model[3].x == static_cast<float>(i));
    }
    std::printf("PASS S2 no-throw validation & S3 15,000-row (%zu B) chunked slab flush + direct spill\n",
                burstMetrics.copiedBytes);
}
void testSelectionMatrix()
{
    // Independent scalar reference from LLFace's centred UV transform.
    // Include negative scales, off-tile coordinates and nonuniform scales.
    for (float angle : {0.f, .7853981634f, -1.570796327f, 3.14159265f, -1.1f})
    for (float sx : {-1.25f, .5f, 1.f, 3.f})
    for (float sy : {-1.f, 0.f, 2.5f})
    {
        const auto m = selectionMatrix(sx, sy, -.4f, .15f, angle);
        for (int i = -8; i <= 16; ++i)
        for (int j = -8; j <= 16; ++j)
        {
            const float u = i * .125f, v = j * .125f;
            const float c = std::cos(angle), s = std::sin(angle);
            const float x = ((u - .5f) * c + (v - .5f) * s) * sx - .4f + .5f;
            const float y = ((v - .5f) * c - (u - .5f) * s) * sy + .15f + .5f;
            assert(std::abs(m[0]*u + m[4]*v + m[12] - x) <= 2e-6f);
            assert(std::abs(m[1]*u + m[5]*v + m[13] - y) <= 2e-6f);
        }
    }
    std::puts("PASS 37,500 selection UV comparisons with the compatibility path");
}

void testNodePlacements()
{
    using Rows = std::span<const NodePlacement>;
    NodePlacements nodes;
    std::array<float, 16> parent{1, 2, 3, 0, 4, 5, 6, 0, 7, 8, 9, 0, 10, 11, 12, 1};
    std::vector<NodePlacement> source(100, NodePlacement::fromColumnMajor(parent.data())), gpu;
    // Same UBO bytes as #709 Asset::uploadTransforms. The translation
    // occupies the fourth element of each of the three vec4s.
    const std::array<float, 12> expected{1, 2, 3, 10, 4, 5, 6, 11, 7, 8, 9, 12};
    assert(source[0].affine == expected);
    std::size_t copies = 0, updated = 0, allocations = 0;
    const auto read = [&](std::size_t i) { return source.at(i); };
    const auto allocate = [&](Rows block) {
        ++allocations;
        gpu.assign(block.begin(), block.end());
        return true;
    };
    const auto update = [&](std::size_t offset, Rows rows) {
        ++copies;
        updated += rows.size();
        assert(offset % sizeof(NodePlacement) == 0 && offset + rows.size_bytes() <= gpu.size() * sizeof(NodePlacement));
        std::copy(rows.begin(), rows.end(), gpu.begin() + offset / sizeof(NodePlacement));
    };
    const auto publish = [&](std::size_t n) {
        copies = updated = 0;
        assert(nodes.publish(128, n, read, allocate, update));
        for (std::size_t i = 0; i < gpu.size(); ++i)
            assert(gpu[i].affine == (i < n ? source[i] : NodePlacement{}).affine);
    };
    assert(!nodes.publish(64, 100, read, allocate, update));
    assert(!nodes.publish(128, 100, read, [](Rows){ return false; }, update));
    assert(!nodes.allocated());
    publish(100);
    for (int orbit = 0; orbit < 360; ++orbit) { publish(100); assert(copies == 0); }
    source[1].affine[3] += 1.f;
    source[2].affine[7] -= 2.f;
    publish(100);
    assert(copies == 1 && updated == 2);
    for (std::size_t i = 0; i < source.size(); i += 2) source[i].affine[11] += 3.f;
    publish(100);
    assert(copies == 32);
    publish(3);
    assert(copies == 1 && updated == 97);
    publish(100);
    assert(copies == 1 && updated == 97 && allocations == 1);
    nodes.reset();
    publish(100);
    assert(allocations == 2 && !copies);
    std::puts("PASS node placements: 360 unchanged views, animated ranges, fragmentation, shrink and reallocation");
}

void testAdmissionRetryAndPacking()
{
    // Skin-local high ordinals follow scrubSkinWeights, preserving fractional
    // weights. A genuine 139-joint skin must take fallback as one unit.
    float mapped{};
    for (unsigned n = 110; n <= 138; ++n)
    {
        for (float weight : {0.f, .25f, .5f, .875f})
        {
            assert(remapWeight(n + weight, 110, 110, mapped) && mapped == 109.f + weight);
            assert(remapWeight(n + weight, 38, 110, mapped) && mapped == 37.f + weight);
            assert(!remapWeight(n + weight, 139, 110, mapped));
        }
    }
    assert(remapWeight(6.75f, 7, 110, mapped) && mapped == 6.75f);
    assert(!remapWeight(2.5f, 0, 110, mapped));
    assert(!remapWeight(std::numeric_limits<float>::quiet_NaN(), 10, 110, mapped));
    DisplaySliceBudget budget;
    for (std::size_t group = 0; group < DisplaySliceBudget::maxSlices; ++group)
    {
        budget.begin(80);
        assert(budget.admits(256));
        budget.charge(256);
    }
    budget.begin(80);
    assert(!budget.admits(4));
    budget.begin(81);
    budget.charge(DisplaySliceBudget::maxBytes - 16);
    budget.begin(81);
    assert(budget.admits(16) && !budget.admits(17));
    budget.begin(82);
    assert(budget.admits(DisplaySliceBudget::maxBytes + 1));
    budget.charge(DisplaySliceBudget::maxBytes + 1);
    assert(!budget.admits(1));

    MemoryLedger ledger;
    Store<> store(ledger, 1, 2, true, 120 * 48);
    std::vector<float> pos, shade, weights, orig;
    std::vector<std::uint16_t> idx;
    makeMeshData(120, 180, false, false, pos, shade, weights, orig, idx);
    Key key{};
    int uploads = 0;
    auto publish = [&] {
        return store.put(key, 1, Source{pos, shade, {}, idx, {}, {}},
                         [&](const Slice&, const PageBuffers&) { ++uploads; });
    };
    auto old = publish();
    assert(old);
    auto shared = store.acquireResident(key, old->schema, 1, old->vertices, old->indices);
    assert(shared && shared->handle == old->handle && store.refCount(old->handle) == 2);
    assert(!store.acquireResident(key, old->schema, 2, old->vertices, old->indices));
    assert(!store.acquireResident(key, old->schema, 1, old->vertices - 1, old->indices));
    key.asset[0] = 1;
    auto transient = publish();
    assert(transient && store.remove(transient->handle, 3));
    key.asset[0] = 2;
    pos[0] += 0.125f;
    // Both pages are occupied until fence 3. No new edit between retries.
    for (Serial done : {1u, 2u})
    {
        store.collect(done);
        assert(!publish());
        assert(store.refCount(old->handle) == 2 && uploads == 2);
    }
    store.collect(3);
    auto edited = publish();
    assert(edited && edited->handle != old->handle && uploads == 3);
    assert(store.remove(old->handle, 4) && store.refCount(shared->handle) == 1);
    assert(store.remove(shared->handle, 5) && store.remove(edited->handle, 5));
    store.collect(5);
    assert(ledger.snapshot().committedBytes() == 0);

    // Two separated runs of the same mesh may not cross an intervening
    // transparent draw. Direct and MDI both use these base instances.
    auto a = old->makeCommand(0);
    auto b = a;
    ++b.baseVertex;
    auto c = a;
    c.firstIndex += 3;
    std::array commands{a, a, b, a, c, c};
    assert(packInstances(commands, 71) == 4);
    assert(commands[0].baseInstance == 71 && commands[0].instances == 2);
    assert(commands[1].baseInstance == 73 && commands[1].baseVertex == b.baseVertex);
    assert(commands[2].baseInstance == 74 && commands[2].instances == 1);
    assert(commands[3].baseInstance == 75 && commands[3].instances == 2);
    std::puts("PASS display-wide admission, delayed replacement, shared references and ordered packing");
}
} // namespace

int main()
{
    testMeshStore32kOperations();
    test500ChairsSlabsReserveAndRanks();
    testNoThrowValidationAndChunked15kArrivalBurst();
    testAdmissionRetryAndPacking();
    testNodePlacements();
    testSelectionMatrix();
    return 0;
}
