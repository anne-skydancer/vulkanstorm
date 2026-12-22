// SPDX-License-Identifier: GPL-3.0-or-later
// Stage 5A gates of Area 5: the content-addressed MeshStore, the persistent Placement and Look tables,
// the bounded staging ring, the journal and the ledger. Standalone: no GL, no viewer types.
//
// Simulate Linux X11 macro pollution before including any Area 5 header.
#define None 0L
#define Status int
#define Bool int
#define Success 0
#define Always 2

#include "llmemoryledger.h"
#include "llmeshcounters.h"
#include "llmeshjournal.h"
#include "llmeshrecords.h"
#include "llmeshslabs.h"
#include "llmeshstore.h"
#include "llmeshscenelogic.h"
#include "llstochasticlayerrank.h"

#undef None
#undef Status
#undef Bool
#undef Success
#undef Always

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#define CHECK(cond)                                                                      \
    do                                                                                   \
    {                                                                                    \
        if (!(cond))                                                                     \
        {                                                                                \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace
{
using namespace render;
using namespace render::mesh;
using namespace render::mesh_records;
using namespace render::slabs;

// ---- test doubles ----------------------------------------------------------------------------------

// A CPU model of the device buffers of the store pages, with a count of creates and deletes.
struct PageModel
{
    struct Buffers
    {
        std::vector<float> positions;
        std::vector<std::uint16_t> indices;
    };
    std::map<Index, Buffers> pages;
    int created{};
    int destroyed{};

    bool createPage(Index slot, const Schema&, Index vCap, Index iCap, PageBuffers& out) noexcept
    {
        pages[slot].positions.assign(std::size_t(vCap) * 4, 0.f);
        pages[slot].indices.assign(iCap, 0);
        out = {};
        out.positions = 100 + slot;
        ++created;
        return true;
    }
    void destroyPage(Index slot, PageBuffers& gpu) noexcept
    {
        if (gpu.positions)
        {
            pages.erase(slot);
            ++destroyed;
        }
    }
};

struct PageModelRef
{
    PageModel* model;
    bool createPage(Index s, const Schema& sc, Index v, Index i, PageBuffers& o) noexcept { return model->createPage(s, sc, v, i, o); }
    void destroyPage(Index s, PageBuffers& g) noexcept { model->destroyPage(s, g); }
};

struct CopyLog
{
    int calls{};
    std::size_t bytes{};
};

// Device buffers of the row tables, a copy log, and the ring memory they read from.
struct DeviceModel
{
    std::map<std::uint32_t, std::vector<std::byte>> buffers;
    std::vector<std::byte>* ring{};
    CopyLog* log{};
    std::uint32_t next{1000};
    int created{};
    int destroyed{};

    std::uint32_t createBuffer(std::size_t bytes) noexcept
    {
        ++created;
        buffers[next].assign(bytes, std::byte{0});
        return next++;
    }
    void destroyBuffer(std::uint32_t id) noexcept
    {
        buffers.erase(id);
        ++destroyed;
    }
    void copy(const CopySpan& s) noexcept
    {
        auto& dst = buffers.at(s.dstBuffer);
        CHECK(s.dstOffset + s.bytes <= dst.size());
        CHECK(ring != nullptr && s.srcOffset + s.bytes <= ring->size());
        std::memcpy(dst.data() + s.dstOffset, ring->data() + s.srcOffset, s.bytes);
        if (log)
        {
            ++log->calls;
            log->bytes += s.bytes;
        }
    }
};

struct DeviceRef
{
    DeviceModel* device;
    std::uint32_t createBuffer(std::size_t b) noexcept { return device->createBuffer(b); }
    void destroyBuffer(std::uint32_t id) noexcept { device->destroyBuffer(id); }
    void copy(const CopySpan& s) noexcept { device->copy(s); }
};

// A fence timeline that the test advances. wait() can be told to succeed (the GPU catches up in time) or not.
struct FakeFence final : FenceSource
{
    Serial done{};
    bool waitSucceeds{false};
    int waits{};
    Serial completed() noexcept override { return done; }
    Serial pending() noexcept override { return done + 1; }
    bool wait(Serial serial, std::chrono::nanoseconds timeout) noexcept override
    {
        ++waits;
        CHECK(timeout == std::chrono::milliseconds(5));
        if (waitSucceeds)
        {
            done = std::max(done, serial);
            return true;
        }
        return false;
    }
};

struct Ring
{
    std::vector<std::byte> memory;
    UploadRing ring;
    Ring(Counters& counters, std::size_t slotBytes) : memory(slotBytes * UploadRing::kSlots)
    {
        RingMemory m;
        m.base = memory.data();
        m.slotBytes = slotBytes;
        m.buffer = 7;
        ring.open(m, counters);
    }
};

using PlacementTable = RowTable<PlacementRecord, MemoryDomain::PlacementSlabs, DeviceRef>;
using LookTable = RowTable<LookRecord, MemoryDomain::LookSlabs, DeviceRef>;

void checkNoLeak(const MemoryLedger& ledger)
{
    const auto snap = ledger.snapshot();
    for (std::size_t i = 0; i < kMemoryDomainCount; ++i)
    {
        CHECK(snap.domains[i].liveBytes == 0);
        CHECK(snap.domains[i].stagedBytes == 0);
        CHECK(snap.domains[i].retiringBytes == 0);
    }
    CHECK(snap.committedBytes() == 0);
}

struct Mesh
{
    std::vector<float> pos, shade, weights, orig;
    std::vector<std::uint16_t> idx;

    Source source() const { return Source{pos, shade, weights, idx, {}, orig}; }
};

Mesh makeMesh(Index verts, Index tris, float seed)
{
    Mesh m;
    m.pos.resize(verts * 4);
    m.shade.resize(verts * 12);
    for (Index i = 0; i < verts; ++i)
    {
        m.pos[4 * i + 0] = seed + float(i) * 0.125f;
        m.pos[4 * i + 1] = std::sin(float(i) * 0.25f + seed);
        m.pos[4 * i + 2] = std::cos(float(i) * 0.25f);
        m.pos[4 * i + 3] = 1.f;
        m.shade[12 * i + 2] = 1.f;
        m.shade[12 * i + 4] = 1.f;
        m.shade[12 * i + 7] = 1.f;
    }
    m.idx.resize(tris * 3);
    for (Index t = 0; t < tris; ++t)
    {
        for (Index c = 0; c < 3; ++c)
        {
            m.idx[3 * t + c] = static_cast<std::uint16_t>((t + c) % verts);
        }
    }
    return m;
}

Key makeKey(std::uint32_t n, Index lod = 0, Index face = 0)
{
    Key k{};
    for (int i = 0; i < 4; ++i)
    {
        k.asset[i] = static_cast<std::uint8_t>(n >> (8 * i));
    }
    k.lod = lod;
    k.face = face;
    return k;
}

// ---- gate 1: 32,768 operations, fence drain, zero leaked bytes ---------------------------------------

void testAllocatorStress()
{
    constexpr Index kPageBytes = 64 * 1024;
    MemoryLedger ledger(64ull << 20);
    Counters counters;
    PageModel model;
    Store<PageModelRef> store(ledger, counters, 7, /*maxPages=*/6, kPageBytes, PageModelRef{&model});

    struct Held
    {
        Handle handle;
        Key key;
    };
    std::vector<Held> held;
    struct Sliced
    {
        Slice slice;
        Serial last;
    };
    std::map<Serial, Slice> resident;     // handle id -> slice
    std::vector<Sliced> retiring;         // released but not yet collected

    Serial frame = 10, completed = 10;
    std::mt19937 rng(0xA5A5);
    std::size_t fullCount = 0, hitCount = 0, createCount = 0;

    const auto noOverlap = [&]
    {
        std::map<Index, std::vector<std::pair<Index, Index>>> v, ix;
        const auto add = [&](const Slice& s)
        {
            v[s.page].push_back({s.vertex, s.vertex + s.vertices});
            ix[s.page].push_back({s.index, s.index + s.indices});
        };
        for (auto& [id, s] : resident) add(s);
        for (auto& r : retiring) add(r.slice);
        for (auto* table : {&v, &ix})
        {
            for (auto& [page, ranges] : *table)
            {
                std::sort(ranges.begin(), ranges.end());
                for (std::size_t i = 1; i < ranges.size(); ++i)
                {
                    CHECK(ranges[i - 1].second <= ranges[i].first);
                }
            }
        }
    };

    for (int op = 0; op < 32768; ++op)
    {
        const int dice = int(rng() % 100);
        if (dice < 45)
        {
            const std::uint32_t n = rng() % 300;
            const Index verts = 3 + n % 120;
            const Mesh mesh = makeMesh(verts, verts / 2 + 1, float(n));
            const Source src = mesh.source();
            const Key key = makeKey(n);
            auto got = store.acquire(key, src, [&](const Slice& s, const PageBuffers&) {
                for (std::size_t i = 0; i < src.positions.size(); ++i)
                {
                    model.pages.at(s.page).positions[std::size_t(s.vertex) * 4 + i] = src.positions[i];
                }
                return true;
            });
            if (got)
            {
                held.push_back({got.slice.handle, key});
                if (got.created)
                {
                    resident[got.slice.handle.id] = got.slice;
                    ++createCount;
                }
                else
                {
                    ++hitCount;
                }
            }
            else
            {
                CHECK(got.outcome == Outcome::Full);
                ++fullCount;
            }
        }
        else if (dice < 85 && !held.empty())
        {
            const std::size_t i = rng() % held.size();
            const Held h = held[i];
            held[i] = held.back();
            held.pop_back();
            const Serial last = frame + (rng() % 3);
            const auto before = store.references(h.handle);
            CHECK(before >= 1);
            CHECK(store.release(h.handle, last));
            if (before == 1)
            {
                if (last > completed)
                {
                    retiring.push_back({resident.at(h.handle.id), last});
                }
                resident.erase(h.handle.id);
            }
        }
        else
        {
            ++frame;
            completed = std::min(frame, completed + (rng() % 3));
            store.collect(completed);
            retiring.erase(std::remove_if(retiring.begin(), retiring.end(),
                                          [&](const Sliced& r) { return r.last <= completed; }),
                           retiring.end());
        }
        if ((op & 255) == 0)
        {
            noOverlap();
            // Every resident slice still holds its data: a page was never reused under a live slice.
            for (auto& [id, s] : resident)
            {
                CHECK(store.find(s.handle).has_value());
            }
        }
    }
    CHECK(createCount > 500 && hitCount > 500 && fullCount > 0);
    CHECK(counters[Counter::storeRefusedFull] == fullCount);

    for (auto& h : held)
    {
        CHECK(store.release(h.handle, frame + 1));
    }
    held.clear();
    CHECK(store.stats().live == 0);
    CHECK(store.stats().references == 0);
    store.collect(frame + 4);
    CHECK(store.stats().retiring == 0);
    CHECK(store.stats().sliceBytes == 0);
    store.close();
    CHECK(model.created == model.destroyed);
    checkNoLeak(ledger);
}

// ---- gate 7: A1 / A2 --------------------------------------------------------------------------------

void testContentKeyAndReferences()
{
    constexpr Index kPageBytes = 64 * 1024;
    MemoryLedger ledger;
    Counters counters;
    PageModel model;
    Store<PageModelRef> store(ledger, counters, 3, 4, kPageBytes, PageModelRef{&model});

    const Mesh mesh = makeMesh(40, 20, 1.f);
    const Source src = mesh.source();
    int uploads = 0;
    const auto upload = [&](const Slice&, const PageBuffers&) { ++uploads; return true; };

    // Two volumes with the same shape and different LOD histories reach the same key: one slice.
    const Key shape = makeKey(77, 2, 0);
    auto a = store.acquire(shape, src, upload);
    auto b = store.acquire(shape, src, upload);
    CHECK(a && b && a.created && !b.created);
    CHECK(a.slice.handle == b.slice.handle);
    CHECK(uploads == 1);
    CHECK(store.references(a.slice.handle) == 2);

    // Remove one: the other still resolves to the same live, unchanged ranges.
    CHECK(store.release(a.slice.handle, 5));
    const auto still = store.find(b.slice.handle);
    CHECK(still.has_value());
    CHECK(still->vertex == a.slice.vertex && still->index == a.slice.index && still->vertices == 40);
    store.collect(4);
    CHECK(store.find(b.slice.handle).has_value());
    CHECK(store.stats().retiring == 0);

    // A topology-preserving edit (same counts, a different taper) is another key: a new slice.
    const Mesh tapered = makeMesh(40, 20, 2.f);
    const Source tsrc = tapered.source();
    auto edited = store.acquire(makeKey(78, 2, 0), tsrc, upload);
    CHECK(edited && edited.created && edited.slice.handle != b.slice.handle);
    CHECK(uploads == 2);
    // The replacement is acquired before the old slice is released: both resident at that moment.
    CHECK(store.find(b.slice.handle).has_value() && store.find(edited.slice.handle).has_value());
    CHECK(store.release(b.slice.handle, 9));
    CHECK(store.stats().retiring == 1);      // retires at zero, after the fence of the last frame that could draw it
    store.collect(8);
    CHECK(store.stats().retiring == 1);
    store.collect(9);
    CHECK(store.stats().retiring == 0 && store.stats().live == 1);

    // A refused source is a return value, never an exception.
    Mesh bad = makeMesh(10, 5, 3.f);
    bad.pos[3] = NAN;
    auto refused = store.acquire(makeKey(79), bad.source(), upload);
    CHECK(!refused && refused.outcome == Outcome::Invalid);
    Mesh outOfRange = makeMesh(10, 5, 3.f);
    outOfRange.idx[4] = 99;
    CHECK(store.acquire(makeKey(80), outOfRange.source(), upload).outcome == Outcome::Invalid);
    CHECK(counters[Counter::storeRefusedInvalid] == 2);

    // An upload that fails leaves no trace.
    const auto liveBefore = store.stats().live;
    auto failed = store.acquire(makeKey(81), src, [](const Slice&, const PageBuffers&) { return false; });
    CHECK(failed.outcome == Outcome::UploadFailed && store.stats().live == liveBefore);
    CHECK(counters[Counter::storeUploadFailed] == 1);

    CHECK(store.release(edited.slice.handle, 20));
    CHECK(!store.release(edited.slice.handle, 20)); // a stale release is refused and counted
    CHECK(counters[Counter::storeStaleRelease] == 1);
    store.collect(20);
    store.close();
    checkNoLeak(ledger);
}

void testLedgerBudgetRefusal()
{
    constexpr Index kPageBytes = 64 * 1024;
    const Schema staticSchema{2, false, false};
    MemoryLedger ledger;
    ledger.setDomainBudget(MemoryDomain::MeshStore, staticSchema.pageAllocationBytes(kPageBytes));
    Counters counters;
    Store<> store(ledger, counters, 5, 8, kPageBytes);
    const Mesh big = makeMesh(800, 400, 1.f);
    auto first = store.acquire(makeKey(1), big.source(), [](const Slice&, const PageBuffers&) { return true; });
    CHECK(first);
    // A second 800-vertex face needs a second page, which the budget refuses.
    auto second = store.acquire(makeKey(2), big.source(), [](const Slice&, const PageBuffers&) { return true; });
    CHECK(second.outcome == Outcome::Full);
    CHECK(ledger.domain(MemoryDomain::MeshStore).denials == 1);
    CHECK(ledger.domain(MemoryDomain::MeshStore).stagedBytes == 0);
    CHECK(counters[Counter::storeRefusedFull] == 1);
    store.release(first.slice.handle, 0);
    store.close();
    checkNoLeak(ledger);
}

// ---- gate 7: abandon after context loss deletes nothing -----------------------------------------------

void testAbandonDeletesNothing()
{
    constexpr Index kPageBytes = 64 * 1024;
    MemoryLedger ledger;
    Counters counters;
    PageModel model;
    DeviceModel device;
    {
        Store<PageModelRef> store(ledger, counters, 3, 4, kPageBytes, PageModelRef{&model});
        PlacementTable placements(ledger, counters, 64, 2, DeviceRef{&device});
        LookTable looks(ledger, counters, 64, 2, DeviceRef{&device});
        const Mesh mesh = makeMesh(30, 10, 1.f);
        CHECK(store.acquire(makeKey(1), mesh.source(), [](const Slice&, const PageBuffers&) { return true; }));
        for (int i = 0; i < 10; ++i)
        {
            CHECK(placements.acquire());
            CHECK(looks.acquire());
        }
        CHECK(model.created == 1 && device.created == 2);
        CHECK(ledger.snapshot().liveBytes > 0);

        store.abandon();
        placements.abandon();
        looks.abandon();
        CHECK(model.destroyed == 0 && device.destroyed == 0); // not a single delete
        checkNoLeak(ledger);
    }
    // Destructors after abandon() issue nothing either.
    CHECK(model.destroyed == 0 && device.destroyed == 0);

    // The ordinary path does delete what it created.
    {
        Store<PageModelRef> store(ledger, counters, 3, 4, kPageBytes, PageModelRef{&model});
        PlacementTable placements(ledger, counters, 64, 2, DeviceRef{&device});
        const Mesh mesh = makeMesh(30, 10, 1.f);
        CHECK(store.acquire(makeKey(1), mesh.source(), [](const Slice&, const PageBuffers&) { return true; }));
        CHECK(placements.acquire());
        store.close();
        placements.close();
        CHECK(model.destroyed == 1 && device.destroyed == 1);
        checkNoLeak(ledger);
    }
}

// ---- gate 2: 500-chair replay -----------------------------------------------------------------------

PlacementInput chairInput(int i, float x)
{
    PlacementInput in;
    in.model = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, float(i), 0, 1};
    in.normal = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    in.objectSerial = std::uint32_t(i + 1);
    return in;
}

LookRecord chairLook(int i, std::uint32_t tint)
{
    LookRecord look;
    look.packed = {tint, 0, kLookFullbright, packLookRankMeta(0, std::uint8_t(i & 7), 0, 0)};
    look.extra = {0, std::bit_cast<std::uint32_t>(0.5f), 0, std::uint32_t(i + 1)};
    return look;
}

void testChairReplay()
{
    MemoryLedger ledger;
    Counters counters;
    Store<> store(ledger, counters, 1, 8);
    DeviceModel device;
    CopyLog log;
    Ring staging(counters, 256 * 1024);
    device.ring = &staging.memory;
    device.log = &log;
    FakeFence fence;
    PlacementTable placements(ledger, counters, kPlacementsPerSlab, 4, DeviceRef{&device});
    LookTable looks(ledger, counters, kLooksPerSlab, 4, DeviceRef{&device});

    // One chair, 500 copies: one slice, one upload, one reference per consuming face.
    const Mesh chair = makeMesh(120, 60, 4.f);
    int uploads = 0;
    std::vector<Handle> handles;
    for (int i = 0; i < 500; ++i)
    {
        auto got = store.acquire(makeKey(5, 1, 0), chair.source(), [&](const Slice&, const PageBuffers&) { ++uploads; return true; });
        CHECK(got);
        handles.push_back(got.slice.handle);
    }
    CHECK(uploads == 1 && store.stats().live == 1 && store.stats().references == 500);
    CHECK(std::all_of(handles.begin(), handles.end(), [&](Handle h) { return h == handles[0]; }));

    std::vector<PlacementTracker> trackers(500);
    std::vector<RowRef> prow(500), lrow(500);
    std::vector<std::uint32_t> tint(500, 0xFF808080u);
    std::vector<float> xs(500);
    for (int i = 0; i < 500; ++i)
    {
        prow[i] = placements.acquire();
        lrow[i] = looks.acquire();
        CHECK(prow[i] && lrow[i]);
        xs[i] = float(i) * 2.f;
        trackers[i].update(chairInput(i, xs[i]), 1, 1);
    }
    std::uint32_t display = 1;
    const auto publishFrame = [&](UploadRing* reserve = nullptr)
    {
        ++display;
        fence.done = display - 1;
        staging.ring.beginFrame(fence);
        const auto a = placements.publish([&](Index, Index row, PlacementRecord& r) { r = trackers[row].row(); }, staging.ring, reserve);
        const auto b = looks.publish([&](Index, Index row, LookRecord& r) { r = chairLook(int(row), tint[row]); }, staging.ring, reserve);
        staging.ring.sealFrame(display);
        return std::pair{a, b};
    };

    // Arrival: all 500 + 500 rows copied; the slab spans are contiguous, one copy each.
    const auto arrival = publishFrame();
    CHECK(arrival.first.rows == 500 && arrival.first.spans == 1);
    CHECK(arrival.second.rows == 500 && arrival.second.spans == 1);
    CHECK(arrival.first.carried == 0 && arrival.second.carried == 0);

    // Orbit in both directions: no change anywhere, so no row and no mesh byte is copied.
    // The journal that fed the arrival holds the 500 chairs; once drained it visits nothing until a hook marks one.
    Journal<int> journal(counters);
    for (int i = 0; i < 500; ++i) journal.mark(i, kDirtyPlacement | kDirtyLook);
    std::size_t orbitVisits = 0;
    CHECK(journal.drain({}, [&](int, std::uint32_t) { ++orbitVisits; }, [](int) { return MeshWork{}; }).changed == 500);
    CHECK(orbitVisits == 500);
    orbitVisits = 0;
    for (int step = 0; step < 120; ++step) // 2 x 60 steps of 0.64 view-direction delta
    {
        const auto orbit = journal.drain({}, [&](int, std::uint32_t) { ++orbitVisits; }, [](int) { return MeshWork{}; });
        CHECK(orbit.changed == 0 && journal.pendingCount() == 0);
        log = {};
        const auto frame = publishFrame();
        CHECK(frame.first.rows == 0 && frame.second.rows == 0 && log.calls == 0 && log.bytes == 0);
    }
    CHECK(orbitVisits == 0 && store.stats().uploads == 1);

    // Move one chair, recolour another: exactly 2 rows, 384 bytes, 2 copies (208 + 176).
    log = {};
    xs[123] += 3.f;
    CHECK(trackers[123].update(chairInput(123, xs[123]), display + 1, 1));
    CHECK(placements.markDirty(prow[123]));
    tint[321] = 0xFF2040FFu;
    CHECK(looks.markDirty(lrow[321]));
    const auto edit = publishFrame();
    CHECK(edit.first.rows + edit.second.rows == 2);
    CHECK(edit.first.bytes == 208 && edit.second.bytes == 176);
    CHECK(log.calls == 2 && log.bytes == 384);
    CHECK(store.stats().uploads == 1);

    // The device holds what the tables were told.
    const auto& pbuf = device.buffers.at(placements.buffer(0));
    PlacementRecord moved;
    std::memcpy(&moved, pbuf.data() + 123 * sizeof(PlacementRecord), sizeof(moved));
    CHECK(moved == trackers[123].row() && moved.model[3].x == xs[123]);
    const auto& lbuf = device.buffers.at(looks.buffer(0));
    LookRecord recoloured;
    std::memcpy(&recoloured, lbuf.data() + 321 * sizeof(LookRecord), sizeof(recoloured));
    CHECK(recoloured.packed.x == 0xFF2040FFu);

    // Again an orbit: still nothing.
    for (int step = 0; step < 60; ++step)
    {
        log = {};
        const auto frame = publishFrame();
        CHECK(frame.first.rows == 0 && frame.second.rows == 0 && log.bytes == 0);
    }

    for (auto h : handles) CHECK(store.release(h, display));
    for (auto r : prow) placements.release(r, display);
    for (auto r : lrow) looks.release(r, display);
    store.collect(display + 1);
    placements.collect(display + 1);
    looks.collect(display + 1);
    store.close();
    placements.close();
    looks.close();
    checkNoLeak(ledger);
}

// ---- gate 5: stationary settle A/B -> B/B -> B/B with zero second write --------------------------------

void testStationarySettle()
{
    PlacementTracker t;
    CHECK(t.update(chairInput(0, 0.f), 8, 1)); // first row
    const std::uint32_t d = 10;
    CHECK(t.update(chairInput(0, 5.f), d, 1)); // moves A -> B on display d
    PlacementRecord row = t.row();
    CHECK(row.meta.x == d && row.previous[3].x == 0.f && row.model[3].x == 5.f);
    CHECK(previousModelFor(row, d)[3].x == 0.f);        // A/B while drawing display d
    CHECK(previousModelFor(row, d + 1)[3].x == 5.f);    // B/B on d + 1
    CHECK(previousModelFor(row, d + 2)[3].x == 5.f);    // B/B on d + 2
    // Display after display with no change: no write at all.
    for (std::uint32_t k = d + 1; k < d + 20; ++k)
    {
        CHECK(!t.update(chairInput(0, 5.f), k, 1));
    }
    CHECK(t.row() == row);

    // Two changes inside one display keep the last presented model as previous.
    PlacementTracker u;
    u.update(chairInput(0, 1.f), 1, 1);
    CHECK(u.update(chairInput(0, 2.f), 3, 1));
    CHECK(u.update(chairInput(0, 3.f), 3, 1));
    CHECK(u.row().previous[3].x == 1.f && u.row().model[3].x == 3.f);

    // A change of the continuity epoch (teleport, replacement) rejects history: B/B at once.
    CHECK(u.update(chairInput(0, 9.f), 4, 2));
    CHECK(previousModelFor(u.row(), 4)[3].x == 9.f && !(u.row().meta.w & kPlacementHasHistory));

    // Through the table: the settle does not reach the device.
    MemoryLedger ledger;
    Counters counters;
    DeviceModel device;
    CopyLog log;
    Ring staging(counters, 64 * 1024);
    device.ring = &staging.memory;
    device.log = &log;
    FakeFence fence;
    PlacementTable table(ledger, counters, 256, 2, DeviceRef{&device});
    PlacementTracker tr;
    tr.update(chairInput(1, 0.f), 1, 1);
    const RowRef ref = table.acquire();
    std::vector<int> writes;
    for (std::uint32_t display = 1; display <= 12; ++display)
    {
        fence.done = display - 1;
        staging.ring.beginFrame(fence);
        if (display == 5 && tr.update(chairInput(1, 7.f), display, 1))
        {
            table.markDirty(ref);
        }
        const auto s = table.publish([&](Index, Index, PlacementRecord& r) { r = tr.row(); }, staging.ring, nullptr);
        staging.ring.sealFrame(display);
        writes.push_back(int(s.rows));
    }
    CHECK((writes == std::vector<int>{1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0}));
    table.close();
}

// ---- gate 6: multi-slab row-0 sentinels (H11) ------------------------------------------------------------

template<class Table, class Rec, class SetSentinel>
void slabBoundaryTest(Index rowsPerSlab, SetSentinel setSentinel, Counters& counters, MemoryLedger& ledger)
{
    DeviceModel device;
    Ring staging(counters, 3 * 1024 * 1024); // far smaller than a slab: publication spans several frames
    device.ring = &staging.memory;
    FakeFence fence;
    Table table(ledger, counters, rowsPerSlab, 3, DeviceRef{&device});
    const Index total = rowsPerSlab + 40; // crosses into a second slab
    std::vector<RowRef> refs;
    for (Index i = 0; i < total; ++i)
    {
        refs.push_back(table.acquire());
        CHECK(refs.back());
    }
    CHECK(refs[0].slab == 0 && refs[0].row == 0);
    CHECK(refs[rowsPerSlab - 1].slab == 0 && refs[rowsPerSlab - 1].row == rowsPerSlab - 1);
    CHECK(refs[rowsPerSlab].slab == 1 && refs[rowsPerSlab].row == 0); // row 0 of the second slab

    std::uint32_t display = 0;
    std::size_t frames = 0;
    while (table.stats().dirtyRows > 0)
    {
        ++display;
        ++frames;
        fence.done = display - 1;
        staging.ring.beginFrame(fence);
        table.publish([&](Index slab, Index row, Rec& rec) { setSentinel(rec, slab, row); }, staging.ring, nullptr);
        staging.ring.sealFrame(display);
        CHECK(frames < 40);
    }
    CHECK(frames > 3); // more rows than one ring slot: published over several frames

    // Row 0 of slab 0 and row 0 of slab 1 carry their own sentinels: a page-local row number alone cannot tell
    // them apart, which is why the batch key carries the slab pages.
    for (Index slab = 0; slab < 2; ++slab)
    {
        const auto& buf = device.buffers.at(table.buffer(slab));
        const Index rows = slab == 0 ? rowsPerSlab : 40;
        for (Index row : {Index(0), Index(rows / 2), Index(rows - 1)})
        {
            Rec rec;
            std::memcpy(&rec, buf.data() + std::size_t(row) * sizeof(Rec), sizeof(rec));
            Rec expect{};
            setSentinel(expect, slab, row);
            CHECK(rec == expect);
        }
    }
    Rec a, b;
    std::memcpy(&a, device.buffers.at(table.buffer(0)).data(), sizeof(Rec));
    std::memcpy(&b, device.buffers.at(table.buffer(1)).data(), sizeof(Rec));
    CHECK(!(a == b));

    BatchKey k0, k1;
    k0.placementPage = k0.lookPage = 0;
    k1.placementPage = k1.lookPage = 1;
    CHECK(k0 != k1);
    k1 = k0;
    k1.stochasticRank = 3;
    CHECK(k0 != k1);
    k1 = k0;
    k1.indexBytes = 4;
    CHECK(k0 != k1);
    table.close();
}

void testSlabBoundaries()
{
    MemoryLedger ledger;
    Counters counters;
    slabBoundaryTest<PlacementTable, PlacementRecord>(
        kPlacementsPerSlab,
        [](PlacementRecord& r, Index slab, Index row)
        {
            r.model[0] = {float(slab + 1), float(row), 1.f, 0.f};
            r.meta = {0, 1, slab * 1000003u + row, kPlacementValid};
        },
        counters, ledger);
    slabBoundaryTest<LookTable, LookRecord>(
        kLooksPerSlab,
        [](LookRecord& r, Index slab, Index row)
        {
            r.packed = {0xC0FFEE00u + slab, row, kLookFullbright, 0};
            r.extra = {0, std::bit_cast<std::uint32_t>(0.5f), slab, row};
        },
        counters, ledger);
    CHECK(kPlacementsPerSlab == 80659u && kLooksPerSlab == 95325u);
    checkNoLeak(ledger);
}

// ---- gates 3, 4 and the A5 amendment test --------------------------------------------------------------

// A tiny scene: objects with a placement row, a look row and a mesh that waits behind an arrival budget.
struct MiniScene
{
    MemoryLedger ledger;
    Counters counters;
    Store<> store{ledger, counters, 1, 8};
    DeviceModel device;
    CopyLog log;
    Ring staging;
    FakeFence fence;
    PlacementTable placements{ledger, counters, 512, 4, DeviceRef{&device}};
    LookTable looks{ledger, counters, 512, 4, DeviceRef{&device}};
    Journal<int> journal{counters};
    BindingTable bindings;
    Ring reserve;

    struct Object
    {
        PlacementTracker tracker;
        RowRef prow, lrow;
        BindingTable::Id binding;
        Handle slice;
        float x{};
        std::uint32_t tint{0xFF808080u};
        bool meshDone{};
    };
    std::vector<Object> objects;
    std::uint32_t display{0};
    std::vector<int> meshOrder; // objects in the order their meshes arrived

    explicit MiniScene(std::size_t slotBytes, std::size_t reserveBytes = 0)
        : staging(counters, slotBytes), reserve(counters, reserveBytes ? reserveBytes : 16 * sizeof(PlacementRecord))
    {
        device.ring = &staging.memory;
        device.log = &log;
    }

    int add(float x)
    {
        const int id = int(objects.size());
        objects.emplace_back();
        Object& o = objects.back();
        o.x = x;
        journal.mark(id, kDirtyPlacement | kDirtyLook | kDirtyMesh);
        return id;
    }

    const std::byte* placementRow(const Object& o) const
    {
        return device.buffers.at(placements.buffer(o.prow.slab)).data() + std::size_t(o.prow.row) * sizeof(PlacementRecord);
    }

    PlacementRecord devicePlacement(const Object& o) const
    {
        PlacementRecord r;
        std::memcpy(&r, placementRow(o), sizeof(r));
        return r;
    }

    // One display: the single publication point.
    DrainStats frame(const DrainBudget& budget, bool useReserve = false)
    {
        ++display;
        staging.ring.beginFrame(fence);
        reserve.ring.beginFrame(fence);
        const auto stats = journal.drain(
            budget,
            [&](int id, std::uint32_t bits)
            {
                Object& o = objects[id];
                if (!o.prow)
                {
                    o.prow = placements.acquire();
                    o.lrow = looks.acquire();
                    CHECK(o.prow && o.lrow);
                }
                if (bits & kDirtyPlacement)
                {
                    if (o.tracker.update(chairInput(id, o.x), display, 1))
                    {
                        placements.markDirty(o.prow);
                    }
                }
                if (bits & kDirtyLook)
                {
                    looks.markDirty(o.lrow);
                }
            },
            [&](int id)
            {
                Object& o = objects[id];
                static const Mesh mesh = makeMesh(60, 30, 1.f);
                auto got = store.acquire(makeKey(1000 + std::uint32_t(id)), mesh.source(), [](const Slice&, const PageBuffers&) { return true; });
                CHECK(got);
                o.slice = got.slice.handle;
                o.binding = bindings.add({o.slice, o.prow, o.lrow});
                o.meshDone = true;
                meshOrder.push_back(id);
                return MeshWork{MeshWork::Done, got.slice.bytes()};
            });
        placements.publish([&](Index slab, Index row, PlacementRecord& r) { r = rowOwner(slab, row); }, staging.ring, useReserve ? &reserve.ring : nullptr);
        looks.publish([&](Index slab, Index row, LookRecord& r) { r = lookOwner(slab, row); }, staging.ring, useReserve ? &reserve.ring : nullptr);
        staging.ring.sealFrame(display);
        reserve.ring.sealFrame(display);
        return stats;
    }

    PlacementRecord rowOwner(Index slab, Index row) const
    {
        for (const Object& o : objects)
        {
            if (o.prow.slab == slab && o.prow.row == row) return o.tracker.row();
        }
        CHECK(false);
        return {};
    }

    LookRecord lookOwner(Index slab, Index row) const
    {
        for (const Object& o : objects)
        {
            if (o.lrow.slab == slab && o.lrow.row == row) return chairLook(int(row), o.tint);
        }
        CHECK(false);
        return {};
    }

    // A5: no ready binding may point at a row whose content has not been copied.
    void checkReadyBindingsAreWritten() const
    {
        for (const Object& o : objects)
        {
            if (!o.binding)
            {
                continue;
            }
            if (bindings.ready(o.binding, store, placements, looks))
            {
                const PlacementRecord dev = devicePlacement(o);
                CHECK(dev.meta.w & kPlacementValid);
                CHECK(dev.model[3].x == o.tracker.row().model[3].x || placements.dirty(o.prow));
                const auto& lbuf = device.buffers.at(looks.buffer(o.lrow.slab));
                LookRecord look;
                std::memcpy(&look, lbuf.data() + std::size_t(o.lrow.row) * sizeof(LookRecord), sizeof(look));
                CHECK(look.packed.x != 0); // the zero row of a never-copied slot
            }
        }
    }
};

void testPublicationOverSeveralFrames()
{
    // Ring slot of 100 placement rows (20,800 bytes); 300 objects arrive at once.
    MiniScene scene(100 * sizeof(PlacementRecord));
    for (int i = 0; i < 300; ++i) scene.add(float(i));
    std::size_t frames = 0;
    std::size_t maxRowsPerFrame = 0;
    std::set<int> everReady;
    DrainBudget unlimited{1000, 1ull << 30};
    while (true)
    {
        const auto before = scene.counters[Counter::rowsCarriedOver];
        (void)before;
        scene.frame(unlimited);
        scene.fence.done = scene.display; // the GPU finishes each frame before the next
        ++frames;
        scene.checkReadyBindingsAreWritten();
        std::size_t readyNow = 0;
        for (int i = 0; i < 300; ++i)
        {
            if (scene.objects[i].binding && scene.bindings.ready(scene.objects[i].binding, scene.store, scene.placements, scene.looks))
            {
                ++readyNow;
                everReady.insert(i);
            }
        }
        maxRowsPerFrame = std::max(maxRowsPerFrame, readyNow);
        if (readyNow == 300) break;
        CHECK(frames < 20);
    }
    CHECK(frames >= 3);                     // more dirty rows than one slot: several frames
    CHECK(scene.counters[Counter::rowsCarriedOver] > 0);
    CHECK(everReady.size() == 300);         // nothing was lost
    // A binding queried before its rows were copied is not ready; after the copy it is.
    MiniScene fresh(100 * sizeof(PlacementRecord));
    fresh.add(0.f);
    CHECK(!(fresh.objects[0].binding &&
            fresh.bindings.ready(fresh.objects[0].binding, fresh.store, fresh.placements, fresh.looks)));
    fresh.frame({1, 1ull << 30});
    CHECK(fresh.bindings.ready(fresh.objects[0].binding, fresh.store, fresh.placements, fresh.looks));
    scene.placements.close();
    scene.looks.close();
    scene.store.close();
}

// Gate 4 (H13): a moving object is never stale while its asset upload waits behind a backlog.
void testBacklogCurrentPlacement()
{
    MiniScene scene(512 * 1024);
    constexpr int kObjects = 1000;
    for (int i = 0; i < kObjects; ++i) scene.add(float(i));
    const int mover = kObjects - 1; // the last in the queue: its mesh waits for 500 frames at 2 per frame
    std::size_t staleFrames = 0;
    for (int f = 0; f < 40; ++f)
    {
        scene.objects[mover].x = 1000.f + float(f);
        scene.journal.mark(mover, kDirtyPlacement);
        const DrainStats s = scene.frame({2, 1ull << 30});
        scene.fence.done = scene.display;
        CHECK(s.uploads <= 2);
        CHECK(!scene.objects[mover].meshDone);
        // Current placement: the device row of the waiting mover is this frame's transform.
        const auto dev = scene.devicePlacement(scene.objects[mover]);
        if (dev.model[3].x != 1000.f + float(f))
        {
            ++staleFrames;
        }
        CHECK(!scene.bindings.get(scene.objects[mover].binding)); // no binding yet: not drawable, not stale
    }
    CHECK(staleFrames == 0);
    CHECK(scene.journal.waitingCount() > 900);
    // The backlog drains in arrival order, 2 a frame, and the mover is served last.
    while (scene.journal.waitingCount() > 0)
    {
        scene.frame({64, 1ull << 30});
        scene.fence.done = scene.display;
    }
    CHECK(scene.meshOrder.back() == mover);
    scene.placements.close();
    scene.looks.close();
    scene.store.close();
}

// Gate 3: scattered-edit burst, arrival and orbit.
void testScatteredBurst()
{
    MiniScene scene(32 * 1024, 4 * sizeof(PlacementRecord));
    constexpr int kObjects = 800;
    for (int i = 0; i < kObjects; ++i) scene.add(float(i));
    DrainBudget budget{200, 1ull << 30};
    std::size_t arrivalFrames = 0;
    while (scene.journal.waitingCount() > 0 || scene.journal.pendingCount() > 0 || scene.placements.stats().dirtyRows > 0 ||
           scene.looks.stats().dirtyRows > 0)
    {
        scene.frame(budget);
        scene.fence.done = scene.display;
        CHECK(++arrivalFrames < 60);
    }
    CHECK(std::all_of(scene.objects.begin(), scene.objects.end(), [](const auto& o) { return o.meshDone; }));

    // Burst: 400 scattered moves in one display; rows are published across frames, never more than a slot.
    std::mt19937 rng(11);
    std::set<int> moved;
    while (moved.size() < 400) moved.insert(int(rng() % kObjects));
    for (int id : moved)
    {
        scene.objects[id].x += 1.5f;
        scene.journal.mark(id, kDirtyPlacement);
    }
    std::size_t burstFrames = 0;
    do
    {
        scene.frame(budget);
        scene.fence.done = scene.display;
        scene.checkReadyBindingsAreWritten();
        CHECK(++burstFrames < 40);
    } while (scene.placements.stats().dirtyRows > 0);
    for (int id : moved)
    {
        CHECK(scene.devicePlacement(scene.objects[id]) == scene.objects[id].tracker.row());
    }
    CHECK(scene.counters[Counter::rowsCarriedOver] > 0);

    // Orbit: nothing is marked, nothing is copied.
    scene.log = {};
    for (int f = 0; f < 120; ++f)
    {
        const auto s = scene.frame(budget);
        scene.fence.done = scene.display;
        CHECK(s.changed == 0 && s.uploads == 0);
    }
    CHECK(scene.log.calls == 0 && scene.store.stats().uploads == kObjects);
    scene.placements.close();
    scene.looks.close();
    scene.store.close();
}

// ---- gate 7: A6, a delayed fence waits, then carries over; nothing is lost -----------------------------------

void testBoundedWaitAndCarryOver()
{
    MemoryLedger ledger;
    Counters counters;
    DeviceModel device;
    Ring primary(counters, 8 * sizeof(PlacementRecord));
    device.ring = &primary.memory;
    FakeFence fence;
    PlacementTable table(ledger, counters, 64, 2, DeviceRef{&device});
    std::vector<PlacementTracker> tr(20);
    std::vector<RowRef> refs;
    for (int i = 0; i < 20; ++i)
    {
        tr[i].update(chairInput(i, float(i)), 1, 1);
        refs.push_back(table.acquire());
    }
    const auto fill = [&](Index, Index row, PlacementRecord& r) { r = tr[row].row(); };

    // Frames 1..3 fill the three slots (8 rows each), the GPU lags by three frames.
    std::uint32_t display = 0;
    const auto run = [&](UploadRing& ring)
    {
        ++display;
        ring.beginFrame(fence);
        const auto s = table.publish(fill, ring, nullptr);
        ring.sealFrame(display);
        return s;
    };
    CHECK(run(primary.ring).rows == 8);
    CHECK(run(primary.ring).rows == 8);
    CHECK(run(primary.ring).rows == 4);
    CHECK(table.stats().dirtyRows == 0);
    for (auto r : refs) table.markDirty(r);

    // Frame 4 reuses slot 0, still read by frame 1 (serial 1). The GPU is behind: wait 5 ms, time out, carry over.
    fence.done = 0;
    fence.waitSucceeds = false;
    auto s = run(primary.ring);
    CHECK(fence.waits == 1);
    CHECK(s.rows == 0 && s.carried == 20);
    CHECK(counters[Counter::ringWaited] == 1 && counters[Counter::ringWaitTimedOut] == 1);
    CHECK(table.stats().dirtyRows == 20); // nothing lost

    // Frame 5 uses slot 1, last read by frame 2: still busy and the wait fails again.
    s = run(primary.ring);
    CHECK(s.rows == 0 && s.carried == 20);
    CHECK(counters[Counter::ringWaitTimedOut] == 2);

    // The GPU catches up inside the wait of frame 6 (slot 2, serial 3): the bounded wait succeeds.
    fence.waitSucceeds = true;
    s = run(primary.ring);
    CHECK(s.rows == 8 && s.carried == 12);
    CHECK(fence.done >= 3);
    // The rest follows on the next frames; every row ends up current on the device.
    fence.done = display;
    while (table.stats().dirtyRows > 0)
    {
        s = run(primary.ring);
        fence.done = display;
        CHECK(display < 40);
    }
    for (int i = 0; i < 20; ++i)
    {
        CHECK(table.published(refs[i]) && !table.dirty(refs[i]));
        PlacementRecord dev;
        std::memcpy(&dev, device.buffers.at(table.buffer(0)).data() + std::size_t(i) * sizeof(dev), sizeof(dev));
        CHECK(dev == tr[i].row());
    }
    table.close();
    checkNoLeak(ledger);
}

// O2.3 reserve rules: current rows may use the bounded reserve, new arrivals are deferred.
void testReserveRules()
{
    MemoryLedger ledger;
    Counters counters;
    DeviceModel device;
    // Primary and reserve share one backing vector so the device model can read both.
    std::vector<std::byte> memory(3 * 8 * sizeof(PlacementRecord) + 3 * 4 * sizeof(PlacementRecord));
    device.ring = &memory;
    UploadRing primary, reserve;
    RingMemory pm;
    pm.base = memory.data();
    pm.slotBytes = 8 * sizeof(PlacementRecord);
    pm.buffer = 7;
    primary.open(pm, counters);
    RingMemory rm;
    rm.base = memory.data() + 3 * pm.slotBytes;
    rm.slotBytes = 4 * sizeof(PlacementRecord);
    rm.buffer = 7; // same modelled buffer, offsets are absolute in this test
    reserve.open(rm, counters);
    FakeFence fence;
    PlacementTable table(ledger, counters, 64, 2, DeviceRef{&device});
    PlacementTracker t[8];
    RowRef refs[6];
    for (int i = 0; i < 6; ++i)
    {
        t[i].update(chairInput(i, float(i)), 1, 1);
        refs[i] = table.acquire();
    }
    const auto fill = [&](Index, Index row, PlacementRecord& r) { r = t[row].row(); };

    // Frame 1: everything is new and the primary slot is free.
    primary.beginFrame(fence);
    reserve.beginFrame(fence);
    CHECK(table.publish(fill, primary, &reserve).rows == 6);
    primary.sealFrame(1);
    reserve.sealFrame(1);
    // Frames 2, 3: idle, to come back to slot 0 on frame 4.
    for (int f = 2; f <= 3; ++f)
    {
        primary.beginFrame(fence);
        reserve.beginFrame(fence);
        primary.sealFrame(f);
        reserve.sealFrame(f);
    }
    // Frame 4: slot 0 of the primary is still in use (the GPU is at serial 0), the reserve slot is free.
    // Two rows change (current) and one new row arrives.
    t[1].update(chairInput(1, 100.f), 4, 1);
    t[4].update(chairInput(4, 400.f), 4, 1);
    table.markDirty(refs[1]);
    table.markDirty(refs[4]);
    const RowRef fresh = table.acquire();
    t[fresh.row].update(chairInput(int(fresh.row), 9.f), 4, 1);
    primary.beginFrame(fence);
    reserve.beginFrame(fence);
    fence.waitSucceeds = false;
    const auto s = table.publish(fill, primary, &reserve);
    CHECK(s.rows == 2 && s.fromReserve == 2);     // the two current rows
    CHECK(s.carried == 1);                        // the new arrival waits
    CHECK(!table.published(fresh) && table.published(refs[1]));
    CHECK(counters[Counter::rowsPublishedFromReserve] == 2);
    table.close();
}

// F14: the carried rows stay ordered; only the rows added since are sorted and merged. Every frame fills in ascending order.
void testCarriedRowsStayOrdered()
{
    MemoryLedger ledger;
    Counters counters;
    DeviceModel device;
    std::vector<std::byte> memory(3 * 4 * sizeof(PlacementRecord));
    device.ring = &memory;
    UploadRing primary;
    RingMemory pm;
    pm.base = memory.data();
    pm.slotBytes = 4 * sizeof(PlacementRecord);
    pm.buffer = 7;
    primary.open(pm, counters);
    FakeFence fence;
    PlacementTable table(ledger, counters, 64, 2, DeviceRef{&device});
    PlacementTracker t[64];
    std::vector<RowRef> refs;
    const auto add = [&](int n)
    {
        for (int i = 0; i < n; ++i)
        {
            const RowRef r = table.acquire();
            t[r.row].update(chairInput(int(r.row), float(r.row)), 1, 1);
            refs.push_back(r);
        }
    };
    add(13);
    std::vector<Index> order;
    const auto fill = [&](Index, Index row, PlacementRecord& r) { order.push_back(row); r = t[row].row(); };
    std::size_t carriedSeen = 0;
    for (Serial f = 1; f <= 12; ++f)
    {
        fence.done = f - 1;
        primary.beginFrame(fence);
        if (f == 2) add(3); // rows added while a backlog is carried
        if (f == 3) CHECK(table.markDirty(refs[1]));
        order.clear();
        const auto s = table.publish(fill, primary, nullptr);
        carriedSeen += s.carried;
        CHECK(std::is_sorted(order.begin(), order.end()));
        primary.sealFrame(f);
    }
    CHECK(carriedSeen > 0);
    for (const RowRef r : refs) CHECK(table.published(r) && !table.dirty(r));
    table.close();
}

// ---- journal, subscribers, bounds ------------------------------------------------------------------------

void testJournalSubscribersBounds()
{
    Counters counters;
    Journal<int> j(counters);
    for (int i = 0; i < 10; ++i) j.mark(i, kDirtyPlacement | kDirtyMesh);
    std::vector<int> order;
    auto stats = j.drain({3, 1ull << 30}, [](int, std::uint32_t) {}, [&](int id) { order.push_back(id); return MeshWork{MeshWork::Done, 1}; });
    CHECK((order == std::vector<int>{0, 1, 2}) && stats.uploads == 3 && stats.waiting == 7);
    // A death removes the entry; its stale slot is skipped, and the budget goes to a live object.
    j.forget(3);
    order.clear();
    stats = j.drain({2, 1ull << 30}, [](int, std::uint32_t) {}, [&](int id) { order.push_back(id); return MeshWork{MeshWork::Done, 1}; });
    CHECK((order == std::vector<int>{4, 5}));
    // A refused upload goes to the back and counts; it does not spin inside one frame.
    int attempts = 0;
    stats = j.drain({100, 1ull << 30}, [](int, std::uint32_t) {},
                    [&](int id) { ++attempts; return id == 6 ? MeshWork{MeshWork::Refused, 0} : MeshWork{}; });
    CHECK(attempts == 4 && stats.refused == 1 && j.waitingCount() == 1);
    CHECK(counters[Counter::arrivalRefused] == 1);
    // Byte budget: the first upload is always allowed, then the budget bites.
    Journal<int> k(counters);
    for (int i = 0; i < 5; ++i) k.mark(i, kDirtyMesh);
    stats = k.drain({100, 1000}, [](int, std::uint32_t) {}, [](int) { return MeshWork{MeshWork::Done, 600}; });
    CHECK(stats.uploads == 2 && stats.waiting == 3);

    // F5: a visit that only takes a reference on a resident slice (no bytes) does not use the upload budget; the
    // cheap path is bounded by its own visit count.
    Journal<int> cheap(counters);
    for (int i = 0; i < 100; ++i) cheap.mark(i, kDirtyMesh);
    stats = cheap.drain({2, 1ull << 30, 40}, [](int, std::uint32_t) {}, [](int) { return MeshWork{}; });
    CHECK(stats.uploads == 40 && stats.waiting == 60);
    stats = cheap.drain({2, 1ull << 30, 1000}, [](int, std::uint32_t) {}, [](int) { return MeshWork{}; });
    CHECK(stats.uploads == 60 && stats.waiting == 0);

    // F2: a volume whose drawable has not finished its rebuild is deferred: no attempt is used, nothing is counted
    // as a refusal, and it stays waiting until it settles.
    Journal<int> rebuild(counters);
    rebuild.mark(1, kDirtyMesh);
    rebuild.mark(2, kDirtyMesh);
    bool settled = false;
    const auto refusedBefore = counters[Counter::arrivalRefused];
    stats = rebuild.drain({1, 1ull << 30}, [](int, std::uint32_t) {},
                          [&](int id) { return id == 1 && !settled ? MeshWork{MeshWork::Deferred, 0} : MeshWork{MeshWork::Done, 1}; });
    CHECK(stats.deferredRebuild == 1 && stats.uploads == 1 && stats.refused == 0 && rebuild.waitingCount() == 1);
    CHECK(counters[Counter::arrivalRefused] == refusedBefore && counters[Counter::arrivalWaitsForRebuild] == 1);
    settled = true;
    stats = rebuild.drain({1, 1ull << 30}, [](int, std::uint32_t) {}, [](int) { return MeshWork{MeshWork::Done, 1}; });
    CHECK(stats.uploads == 1 && rebuild.waitingCount() == 0);

    // F6: a face-only mark reaches the rows callback with its own bit and no Look bit.
    Journal<int> faces(counters);
    faces.mark(7, kDirtyFace);
    std::uint32_t seenBits = 0;
    faces.drain({}, [&](int, std::uint32_t bits) { seenBits = bits; }, [](int) { return MeshWork{}; });
    CHECK(seenBits == kDirtyFace);

    // H15: reverse subscribers by shared base asset.
    SubscriberIndex<int, int> subs;
    subs.set(1, std::vector<int>{10, 11});
    subs.set(2, std::vector<int>{10});
    subs.set(3, std::vector<int>{12});
    std::set<int> hit;
    CHECK(subs.forEach(10, [&](int id) { hit.insert(id); }) == 2);
    CHECK((hit == std::set<int>{1, 2}));
    subs.set(1, std::vector<int>{12}); // a private override moved it to another base
    hit.clear();
    subs.forEach(10, [&](int id) { hit.insert(id); });
    CHECK((hit == std::set<int>{2}));
    subs.remove(2);
    subs.remove(3);
    subs.remove(1);
    CHECK(subs.keyCount() == 0 && subs.idCount() == 0);

    // H18: both the old and the new bounds are dirtied on a move, the old one on retirement.
    struct Box { float v; };
    std::vector<float> pushed;
    const auto push = [&](const Box& b) { pushed.push_back(b.v); };
    CHECK(invalidateCasterBounds<Box>(Box{1}, Box{2}, true, push) && pushed == std::vector<float>({1, 2}));
    pushed.clear();
    CHECK(!invalidateCasterBounds<Box>(Box{1}, Box{1}, false, push) && pushed.empty());
    CHECK(invalidateCasterBounds<Box>(Box{1}, std::nullopt, true, push) && pushed == std::vector<float>({1}));
    pushed.clear();
    CHECK(invalidateCasterBounds<Box>(std::nullopt, Box{5}, true, push) && pushed == std::vector<float>({5}));
}

// ---- the scene's decisions (llmeshscenelogic.h), the code the viewer runs ----------------------------------

scene::FaceContent contentOf(const Mesh& m, std::uint32_t detail)
{
    return {m.pos, m.shade, m.idx, detail};
}

// F4: a full store parks the refused volumes; they wake only when the store frees room or their own content changes.
void testFullStoreParks()
{
    Counters counters;
    Journal<int> j(counters);
    std::uint64_t generation = 1; // the store's free generation
    bool full = true;
    std::size_t attempts = 0;
    const auto mesh = [&](int) -> MeshWork
    {
        ++attempts;
        return full ? MeshWork{MeshWork::Full, 0} : MeshWork{MeshWork::Done, 1};
    };
    const auto rows = [](int, std::uint32_t) {};
    for (int id = 1; id <= 5; ++id)
    {
        j.mark(id, kDirtyMesh);
    }
    auto st = j.drain({8, 1ull << 30, 512, generation}, rows, mesh);
    CHECK(attempts == 1 && st.parkedNow == 1 && st.parked == 1 && st.waiting == 5); // no further uploads this frame
    // Keep refusing for many frames: one more volume is tried when the first parks, then every volume is parked.
    for (int f = 0; f < 10; ++f)
    {
        j.drain({8, 1ull << 30, 512, generation}, rows, mesh);
    }
    CHECK(j.parkedCount() == 5 && j.waitingCount() == 5);
    const std::size_t settled = attempts;
    for (int f = 0; f < 50; ++f)
    {
        j.drain({8, 1ull << 30, 512, generation}, rows, mesh);
    }
    CHECK(attempts == settled); // zero retries while nothing is freed
    // A volume whose own content changed is tried at once, the others stay parked.
    j.mark(3, kDirtyMesh);
    j.drain({8, 1ull << 30, 512, generation}, rows, mesh);
    CHECK(attempts == settled + 1 && j.parkedCount() == 5);
    // Freeing a slice moves the generation: the parked work resumes.
    full = false;
    ++generation;
    st = j.drain({8, 1ull << 30, 512, generation}, rows, mesh);
    CHECK(st.uploads == 5 && j.waitingCount() == 0 && j.parkedCount() == 0);
    // A parked volume that dies leaves the count.
    full = true;
    j.mark(9, kDirtyMesh);
    j.drain({8, 1ull << 30, 512, generation}, rows, mesh);
    CHECK(j.parkedCount() == 1);
    j.forget(9);
    CHECK(j.parkedCount() == 0);
}

// A matrix with a NaN is never equal to itself under float ==; it must still settle after one write.
void testNanPlacementSettles()
{
    PlacementTracker tracker;
    PlacementInput in{};
    for (int c = 0; c < 4; ++c)
    {
        in.model[5 * c] = 1.f;
    }
    in.model[3] = NAN;
    in.flags = kPlacementValid;
    CHECK(tracker.update(in, 1, 1));
    CHECK(!tracker.update(in, 2, 1)); // the same NaN row is not written again
    CHECK(!tracker.update(in, 3, 1));
}

void testSceneLogic()
{
    constexpr Index kPageBytes = 64 * 1024;
    MemoryLedger ledger;
    Counters counters;
    PageModel model;
    Store<PageModelRef> store(ledger, counters, 3, 2, kPageBytes, PageModelRef{&model});
    const auto upload = [](const Slice&, const PageBuffers&) { return true; };

    // A1: a same-count tapered face gets another key, equal content gets one key, and two faces of one volume differ.
    const Mesh base = makeMesh(40, 20, 1.f);
    Mesh tapered = base;
    tapered.pos[4 * 17 + 1] += 0.5f; // one vertex the old 16-sample guard never read
    const auto k0 = scene::contentKey(contentOf(base, 7), 0);
    CHECK(k0 == scene::contentKey(contentOf(makeMesh(40, 20, 1.f), 7), 0));
    CHECK(!(k0 == scene::contentKey(contentOf(tapered, 7), 0)));
    Mesh uvEdit = base;
    uvEdit.shade[12 * 5 + 8] = 0.25f; // a uv, a tangent or a normal is content too
    CHECK(!(k0 == scene::contentKey(contentOf(uvEdit, 7), 0)));
    Mesh idxEdit = base;
    std::swap(idxEdit.idx[3], idxEdit.idx[4]);
    CHECK(!(k0 == scene::contentKey(contentOf(idxEdit, 7), 0)));
    CHECK(!(k0 == scene::contentKey(contentOf(base, 7), 1)));
    // An LOD fallback and the real LOD with equal counts (the volume reports a different detail) never share a key.
    CHECK(!(k0 == scene::contentKey(contentOf(base, 8), 0)));

    // A2: acquire the new slice before releasing the old one; a refusal leaves the old slice and reference intact.
    scene::FaceSlot slot;
    const Schema schema{2, false, false};
    const Source baseSrc = base.source();
    const auto first = scene::acquireFace(store, slot, k0, schema, 40, 60, 5, [&] { return baseSrc; }, upload);
    CHECK(first.result == scene::Bind::Rebound && first.bytes > 0 && slot.slice);
    const Handle held = slot.slice;
    CHECK(scene::acquireFace(store, slot, k0, schema, 40, 60, 5, [&] { return baseSrc; }, upload).result == scene::Bind::Unchanged);
    const Mesh other = makeMesh(40, 20, 2.f);
    const auto kOther = scene::contentKey(contentOf(other, 7), 0);
    bool sawBoth = false;
    const Source otherSrc = other.source();
    const auto second = scene::acquireFace(store, slot, kOther, schema, 40, 60, 6, [&] { return otherSrc; },
                                           [&](const Slice&, const PageBuffers&) { sawBoth = store.find(held).has_value(); return true; });
    CHECK(second.result == scene::Bind::Rebound && sawBoth && slot.slice != held);
    CHECK(store.references(held) == 0 && store.stats().retiring == 1); // released after the acquire, retiring at its fence
    store.collect(6);

    // A shape another face already holds costs no upload and no bytes.
    scene::FaceSlot twin;
    const auto shared = scene::acquireFace(store, twin, kOther, schema, 40, 60, 6, [&]() -> Source { CHECK(false); return {}; }, upload);
    CHECK(shared.result == scene::Bind::Rebound && shared.bytes == 0 && twin.slice == slot.slice);
    CHECK(store.references(slot.slice) == 2);

    // A refused acquire (no room) leaves the old slice, its key and its reference alone, and builds nothing (F4).
    const Handle before = slot.slice;
    const auto keyBefore = slot.key;
    const Mesh huge = makeMesh(2000, 600, 3.f); // more vertices than a 64 KiB page holds
    const Source hugeSrc = huge.source();
    bool built = false;
    const auto none = scene::acquireFace(store, slot, scene::contentKey(contentOf(huge, 7), 0), schema, 2000, 1800, 7,
                                         [&] { built = true; return hugeSrc; }, upload);
    CHECK(none.result == scene::Bind::Refused && !built);
    CHECK(slot.slice == before && slot.key == keyBefore && store.references(before) == 2);
    // The same for content the store would refuse as invalid.
    Mesh nan = makeMesh(10, 5, 4.f);
    nan.pos[2] = NAN;
    const Source nanSrc = nan.source();
    scene::FaceSlot fresh;
    const auto nanResult = scene::acquireFace(store, fresh, scene::contentKey(contentOf(nan, 7), 0), schema, 10, 15, 7, [&] { return nanSrc; }, upload);
    CHECK(nanResult.result == scene::Bind::Invalid && nanResult.reason == InvalidReason::Position);
    CHECK(!fresh.slice);

    // F4: canFit answers without building anything, and the free generation moves when ranges come back.
    const auto gen = store.freeGeneration();
    CHECK(store.canFit(schema, 40, 60) && !store.canFit(schema, 2000, 1800));
    CHECK(store.release(twin.slice, 8));
    CHECK(store.release(slot.slice, 8));
    store.collect(8);
    CHECK(store.freeGeneration() > gen);
    store.close();
    checkNoLeak(ledger);
}

// ---- gate 7 (H21): the layer rank and the alpha cutoff live in Look ----------------------------------------

void testLookFields()
{
    // Three coincident blended faces of one object: ranks 0, 1, 2 in creator TE order.
    const LLStochasticLayerRank::Box same{{0, 0, 0}, {1, 1, 1}};
    std::uint8_t ranks[3] = {};
    LLStochasticLayerRank::assign(3, [&](std::size_t) { return same; }, [&](std::size_t i, std::uint8_t r) { ranks[i] = r; });
    CHECK(ranks[0] == 0 && ranks[1] == 1 && ranks[2] == 2);
    LookRecord look;
    look.packed.w = packLookRankMeta(ranks[2], 5, 2, 7);
    look.extra.y = std::bit_cast<std::uint32_t>(0.37f);
    CHECK(unpackStochasticRank(look.packed.w) == 2 && unpackTeOrdinal(look.packed.w) == 5);
    CHECK(lookAlphaCutoff(look) == 0.37f);
}

void testLedgerPhases()
{
    MemoryLedger ledger(1000);
    ledger.setDomainBudget(MemoryDomain::StagingRings, 600);
    auto a = ledger.tryReserve(MemoryDomain::StagingRings, 400);
    CHECK(a && ledger.domain(MemoryDomain::StagingRings).stagedBytes == 400);
    CHECK(!ledger.tryReserve(MemoryDomain::StagingRings, 300));   // domain budget
    CHECK(!ledger.tryReserve(MemoryDomain::MeshStore, 700));      // total budget
    a.commit();
    CHECK(ledger.domain(MemoryDomain::StagingRings).liveBytes == 400);
    ledger.retire(MemoryDomain::StagingRings, 400, 5);            // retiring until fence 5
    CHECK(ledger.domain(MemoryDomain::StagingRings).retiringBytes == 400 && ledger.snapshot().committedBytes() == 400);
    ledger.collect(4);
    CHECK(ledger.snapshot().retiringBytes == 400);
    ledger.collect(5);
    CHECK(ledger.snapshot().committedBytes() == 0);
}
} // namespace

int main()
{
    testAllocatorStress();
    testContentKeyAndReferences();
    testLedgerBudgetRefusal();
    testAbandonDeletesNothing();
    testChairReplay();
    testStationarySettle();
    testSlabBoundaries();
    testPublicationOverSeveralFrames();
    testBacklogCurrentPlacement();
    testScatteredBurst();
    testBoundedWaitAndCarryOver();
    testReserveRules();
    testJournalSubscribersBounds();
    testNanPlacementSettles();
    testSceneLogic();
    testFullStoreParks();
    testCarriedRowsStayOrdered();
    testLookFields();
    testLedgerPhases();
    std::puts("mesh store 5A gates passed");
    return 0;
}
