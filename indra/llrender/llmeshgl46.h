// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llgeometryplatform.h"
#include "llmemoryledger.h"
#include "llmeshcounters.h"
#include "llmeshrecords.h"
#include "llmeshslabs.h"
#include "llmeshstore.h"

#if LL_HAS_GL46_DEVICE
#include "llgl.h"
#include "llglheaders.h"
#include "llgl46entry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// The GL 4.6 side of Area 5 stage 5A: device-local store pages and record slabs (GL_DYNAMIC_STORAGE_BIT, never
// persistently mapped: doc 35 measured +10.5 to +11 ms GPU for host-mapped vertex pages), a persistently mapped
// staging ring, and the copy that publishes dirty rows before whichever view runs first. Nothing here draws.
namespace llgeometry::gl46
{
inline GLuint createDeviceDsaBuffer(std::size_t bytes) noexcept
{
    if (!bytes)
    {
        return 0;
    }
    GLuint name = 0;
    glCreateBuffers(1, &name);
    if (!name)
    {
        return 0;
    }
    glNamedBufferStorage(name, GLsizeiptr(bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);
    GLint64 actual = 0;
    glGetNamedBufferParameteri64v(name, GL_BUFFER_SIZE, &actual);
    if (actual != GLint64(bytes))
    {
        glDeleteBuffers(1, &name);
        return 0;
    }
    return name;
}

// Pages: every stream is capacity x stride (H9).
struct GlPageBackend
{
    static void deleteBuffers(render::mesh::PageBuffers& gpu) noexcept
    {
        for (std::uint32_t* p : {&gpu.positions, &gpu.shading, &gpu.weights, &gpu.original, &gpu.indices})
        {
            if (*p)
            {
                const GLuint id = *p;
                glDeleteBuffers(1, &id);
                *p = 0;
            }
        }
    }

    bool createPage(render::mesh::Index,
                    const render::mesh::Schema& schema,
                    render::mesh::Index vCap,
                    render::mesh::Index iCap,
                    render::mesh::PageBuffers& out) noexcept
    {
        out = {};
        out.positions = createDeviceDsaBuffer(std::size_t(vCap) * 16u);
        out.shading = createDeviceDsaBuffer(std::size_t(vCap) * 48u);
        out.weights = schema.weighted ? createDeviceDsaBuffer(std::size_t(vCap) * 16u) : 0u;
        out.original = schema.original ? createDeviceDsaBuffer(std::size_t(vCap) * 32u) : 0u;
        out.indices = createDeviceDsaBuffer(std::size_t(iCap) * schema.indexBytes);
        const bool ok = out.positions && out.shading && out.indices &&
                        (!schema.weighted || out.weights) && (!schema.original || out.original);
        if (!ok)
        {
            deleteBuffers(out); // only this page's own names: no live page is touched (F7)
        }
        return ok;
    }

    void destroyPage(render::mesh::Index, render::mesh::PageBuffers& gpu) noexcept { deleteBuffers(gpu); }
};

struct GlSlabBackend
{
    std::uint32_t createBuffer(std::size_t bytes) noexcept { return createDeviceDsaBuffer(bytes); }

    void destroyBuffer(std::uint32_t id) noexcept
    {
        if (id)
        {
            const GLuint name = id;
            glDeleteBuffers(1, &name);
        }
    }

    // OpenGL 4.6 sections 6.6 and 7.13.2 order a server-side buffer copy after the prior reads of the destination
    // and before the later shader reads on the same context: no glMemoryBarrier, no CPU wait, no rebinding.
    void copy(const render::slabs::CopySpan& span) noexcept
    {
        if (span.srcBuffer && span.dstBuffer && span.bytes)
        {
            glCopyNamedBufferSubData(span.srcBuffer, span.dstBuffer, GLintptr(span.srcOffset),
                                     GLintptr(span.dstOffset), GLsizeiptr(span.bytes));
        }
    }
};

inline void writeSlice(const render::mesh::Slice& slice, const render::mesh::PageBuffers& gpu, const render::mesh::Source& src) noexcept
{
    const auto put = [](GLuint buffer, std::size_t offset, const void* data, std::size_t bytes)
    {
        if (buffer && bytes)
        {
            glNamedBufferSubData(buffer, GLintptr(offset), GLsizeiptr(bytes), data);
        }
    };
    put(gpu.positions, std::size_t(slice.vertex) * 16u, src.positions.data(), src.positions.size_bytes());
    put(gpu.shading, std::size_t(slice.vertex) * 48u, src.shading.data(), src.shading.size_bytes());
    put(gpu.weights, std::size_t(slice.vertex) * 16u, src.weights.data(), src.weights.size_bytes());
    put(gpu.original, std::size_t(slice.vertex) * 32u, src.original.data(), src.original.size_bytes());
    if (slice.schema.indexBytes == 2)
    {
        put(gpu.indices, std::size_t(slice.index) * 2u, src.narrow.data(), src.narrow.size_bytes());
    }
    else
    {
        put(gpu.indices, std::size_t(slice.index) * 4u, src.wide.data(), src.wide.size_bytes());
    }
}

// One persistently mapped staging buffer of three slots, written by the CPU, read by glCopyNamedBufferSubData.
class GlStagingRing final
{
    render::MemoryLedger& mLedger;
    render::mesh::Counters& mCounters;
    render::MemoryDomain mDomain;
    render::slabs::UploadRing mRing;
    GLuint mBuffer{};
    std::byte* mMapped{};
    std::size_t mTotal{};
    bool mOpen{};

public:
    GlStagingRing(render::MemoryLedger& ledger, render::mesh::Counters& counters, render::MemoryDomain domain) noexcept
        : mLedger(ledger), mCounters(counters), mDomain(domain)
    {
    }

    ~GlStagingRing() { close(); }

    GlStagingRing(const GlStagingRing&) = delete;
    GlStagingRing& operator=(const GlStagingRing&) = delete;

    render::slabs::UploadRing& ring() noexcept { return mRing; }

    bool open(std::size_t slotBytes) noexcept
    {
        if (mOpen)
        {
            return true;
        }
        mTotal = slotBytes * render::slabs::UploadRing::kSlots;
        auto reservation = mLedger.tryReserve(mDomain, mTotal);
        if (!reservation)
        {
            return false;
        }
        constexpr GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glCreateBuffers(1, &mBuffer);
        if (!mBuffer)
        {
            return false;
        }
        glNamedBufferStorage(mBuffer, GLsizeiptr(mTotal), nullptr, flags);
        mMapped = static_cast<std::byte*>(glMapNamedBufferRange(mBuffer, 0, GLsizeiptr(mTotal), flags));
        if (!mMapped)
        {
            glDeleteBuffers(1, &mBuffer);
            mBuffer = 0;
            return false;
        }
        reservation.commit();
        render::slabs::RingMemory memory;
        memory.base = mMapped;
        memory.slotBytes = slotBytes;
        memory.buffer = mBuffer;
        mRing.open(memory, mCounters);
        mOpen = true;
        return true;
    }

    void close() noexcept
    {
        if (!mOpen)
        {
            return;
        }
        glUnmapNamedBuffer(mBuffer);
        glDeleteBuffers(1, &mBuffer);
        release();
    }

    // The context is lost or foreign: drop the names, delete nothing.
    void abandon() noexcept
    {
        if (mOpen)
        {
            release();
        }
    }

private:
    void release() noexcept
    {
        mLedger.retire(mDomain, mTotal, 0);
        mBuffer = 0;
        mMapped = nullptr;
        mOpen = false;
    }
};

// The display thread's Area 5 state: ledger, counters, the store, the Placement and Look tables and the
// staging rings. Opened on first use (the journal setting), so an ordinary session allocates nothing.
class GlMeshRuntime final
{
public:
    static constexpr std::uint64_t kBudgetMeshStore = 512ull << 20;
    static constexpr std::uint64_t kBudgetPlacements = 128ull << 20;
    static constexpr std::uint64_t kBudgetLooks = 128ull << 20;
    static constexpr std::uint64_t kBudgetStaging = 16ull << 20;
    static constexpr std::uint64_t kBudgetReserve = 8ull << 20;
    static constexpr std::size_t kPrimarySlotBytes = 2u << 20;  // about 10,000 placement rows a frame
    static constexpr std::size_t kReserveSlotBytes = 512u << 10; // the bounded current-data reserve

    using Store = render::mesh::Store<GlPageBackend>;
    using Placements = render::slabs::RowTable<render::mesh_records::PlacementRecord,
                                               render::MemoryDomain::PlacementSlabs, GlSlabBackend>;
    using Looks = render::slabs::RowTable<render::mesh_records::LookRecord,
                                          render::MemoryDomain::LookSlabs, GlSlabBackend>;

private:
    render::MemoryLedger mLedger;
    render::mesh::Counters mCounters;
    Store mStore;
    Placements mPlacements;
    Looks mLooks;
    GlStagingRing mPrimary;
    GlStagingRing mReserve;
    render::slabs::FenceSource* mFences{};
    bool mOpened{};
    bool mAbandoned{};

public:
    explicit GlMeshRuntime(std::uint64_t epoch)
        : mLedger(kBudgetMeshStore + kBudgetPlacements + kBudgetLooks + kBudgetStaging + kBudgetReserve),
          mStore(mLedger, mCounters, epoch, /*maxPages=*/40, render::mesh::kDefaultPageBytes),
          mPlacements(mLedger, mCounters, render::mesh_records::kPlacementsPerSlab, /*maxSlabs=*/8),
          mLooks(mLedger, mCounters, render::mesh_records::kLooksPerSlab, /*maxSlabs=*/8),
          mPrimary(mLedger, mCounters, render::MemoryDomain::StagingRings),
          mReserve(mLedger, mCounters, render::MemoryDomain::CurrentReserve)
    {
        mLedger.setDomainBudget(render::MemoryDomain::MeshStore, kBudgetMeshStore);
        mLedger.setDomainBudget(render::MemoryDomain::PlacementSlabs, kBudgetPlacements);
        mLedger.setDomainBudget(render::MemoryDomain::LookSlabs, kBudgetLooks);
        mLedger.setDomainBudget(render::MemoryDomain::StagingRings, kBudgetStaging);
        mLedger.setDomainBudget(render::MemoryDomain::CurrentReserve, kBudgetReserve);
    }

    ~GlMeshRuntime() { close(); }

    GlMeshRuntime(const GlMeshRuntime&) = delete;
    GlMeshRuntime& operator=(const GlMeshRuntime&) = delete;

    // Needs the GL context current.
    bool open() noexcept
    {
        if (mOpened)
        {
            return true;
        }
        if (mAbandoned || !LL_GL46_ENTRY(glCopyNamedBufferSubData) || !LL_GL46_ENTRY(glMapNamedBufferRange) ||
            !LL_GL46_ENTRY(glUnmapNamedBuffer) || !LL_GL46_ENTRY(glGetNamedBufferParameteri64v) ||
            !LL_GL46_ENTRY(glClientWaitSync))
        {
            return false;
        }
        if (!mPrimary.open(kPrimarySlotBytes) || !mReserve.open(kReserveSlotBytes))
        {
            mReserve.close();
            mPrimary.close();
            return false;
        }
        mOpened = true;
        if (mFences)
        {
            // Opened in the middle of a display: select this frame's slots now.
            mPrimary.ring().beginFrame(*mFences);
            mReserve.ring().beginFrame(*mFences);
        }
        return true;
    }

    bool opened() const noexcept { return mOpened; }

    void close() noexcept
    {
        if (mAbandoned)
        {
            return;
        }
        mReserve.close();
        mPrimary.close();
        mPlacements.close();
        mLooks.close();
        mStore.close();
        mOpened = false;
    }

    // The context was lost or is not this one: forget every name without issuing a delete (F2).
    void abandon() noexcept
    {
        mReserve.abandon();
        mPrimary.abandon();
        mPlacements.abandon();
        mLooks.abandon();
        mStore.abandon();
        mOpened = false;
        mAbandoned = true;
    }

    render::MemoryLedger& ledger() noexcept { return mLedger; }
    render::mesh::Counters& counters() noexcept { return mCounters; }
    Store& store() noexcept { return mStore; }
    Placements& placements() noexcept { return mPlacements; }
    Looks& looks() noexcept { return mLooks; }

    // Takes one reference on the slice of `key`, uploading it first when it is new (device-local, direct write).
    render::mesh::Acquired acquireSlice(const render::mesh::Key& key, const render::mesh::Source& src) noexcept
    {
        if (!mOpened)
        {
            return {};
        }
        return mStore.acquire(key, src, [&src](const render::mesh::Slice& slice, const render::mesh::PageBuffers& gpu)
        {
            writeSlice(slice, gpu, src);
            return true;
        });
    }

    // The serial a release made now retires after: the fence of the display in progress.
    std::uint64_t lastUseSerial() noexcept { return mFences ? mFences->pending() : 0; }

    // The start of an outer display: frames that completed release their ranges and rows.
    void beginDisplay(render::slabs::FenceSource& fences) noexcept
    {
        mFences = &fences;
        if (!mOpened)
        {
            return;
        }
        const std::uint64_t completed = fences.completed();
        mStore.collect(completed);
        mPlacements.collect(completed);
        mLooks.collect(completed);
        mPrimary.ring().beginFrame(fences);
        mReserve.ring().beginFrame(fences);
    }

    // The end of the display: the frame's last read of the rings ends with `nextFence`.
    void sealDisplay(std::uint64_t nextFence) noexcept
    {
        if (!mOpened)
        {
            return;
        }
        mPrimary.ring().sealFrame(nextFence);
        mReserve.ring().sealFrame(nextFence);
    }

    // The single publication: dirty Placement and Look rows are copied into the device slabs before the first view.
    template<class FillPlacement, class FillLook>
    render::slabs::PublishStats publishRows(FillPlacement&& fillPlacement, FillLook&& fillLook) noexcept
    {
        render::slabs::PublishStats out;
        if (!mOpened)
        {
            return out;
        }
        const auto a = mPlacements.publish(fillPlacement, mPrimary.ring(), &mReserve.ring());
        const auto b = mLooks.publish(fillLook, mPrimary.ring(), &mReserve.ring());
        out.rows = a.rows + b.rows;
        out.spans = a.spans + b.spans;
        out.bytes = a.bytes + b.bytes;
        out.carried = a.carried + b.carried;
        out.fromReserve = a.fromReserve + b.fromReserve;
        return out;
    }

#ifdef VKSTORM_MESH_SWEEP
    // Feature and diagnostic builds only: read a device row or a slice back for the world sweep.
    bool readPlacement(render::slabs::RowRef ref, render::mesh_records::PlacementRecord& out) noexcept
    {
        const GLuint buffer = mPlacements.buffer(ref.slab);
        if (!buffer || !mPlacements.alive(ref))
        {
            return false;
        }
        glGetNamedBufferSubData(buffer, GLintptr(std::size_t(ref.row) * sizeof(out)), GLsizeiptr(sizeof(out)), &out);
        return true;
    }

    bool readLook(render::slabs::RowRef ref, render::mesh_records::LookRecord& out) noexcept
    {
        const GLuint buffer = mLooks.buffer(ref.slab);
        if (!buffer || !mLooks.alive(ref))
        {
            return false;
        }
        glGetNamedBufferSubData(buffer, GLintptr(std::size_t(ref.row) * sizeof(out)), GLsizeiptr(sizeof(out)), &out);
        return true;
    }

    bool readSlice(const render::mesh::Slice& slice, std::vector<float>& positions, std::vector<float>& shading,
                   std::vector<std::uint16_t>& indices) noexcept
    {
        const auto& gpu = mStore.pageBuffers(slice.page);
        if (!gpu.positions || !gpu.shading || !gpu.indices || slice.schema.indexBytes != 2)
        {
            return false;
        }
        positions.resize(std::size_t(slice.vertices) * 4);
        shading.resize(std::size_t(slice.vertices) * 12);
        indices.resize(slice.indices);
        glGetNamedBufferSubData(gpu.positions, GLintptr(std::size_t(slice.vertex) * 16), GLsizeiptr(positions.size() * 4), positions.data());
        glGetNamedBufferSubData(gpu.shading, GLintptr(std::size_t(slice.vertex) * 48), GLsizeiptr(shading.size() * 4), shading.data());
        glGetNamedBufferSubData(gpu.indices, GLintptr(std::size_t(slice.index) * 2), GLsizeiptr(indices.size() * 2), indices.data());
        return true;
    }
#endif
};
} // namespace llgeometry::gl46
#endif
