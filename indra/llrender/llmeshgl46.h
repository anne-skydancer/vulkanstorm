// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llgeometryplatform.h"
#include "llmemoryledger.h"
#include "llmeshrecords.h"
#include "llmeshslabs.h"
#include "llmeshstore.h"

#if LL_HAS_GL46_DEVICE
#include "llgl.h"
#include "llglheaders.h"
#include "llgl46entry.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace llgeometry::gl46
{
struct ProgramStorageLimits
{
    GLint maxVertexBlocks{};
    GLint maxFragmentBlocks{};
    GLint maxCombinedBlocks{};
    GLint maxBindings{};
    GLint64 maxBlockSize{};
};

struct ProgramStorageUsage
{
    GLint activeBlocks{};
    GLint vertexBlocks{};
    GLint fragmentBlocks{};
    GLint combinedBlocks{};
    GLint highestBinding{-1};
    GLint64 largestBlockBytes{};
};

inline std::optional<ProgramStorageLimits>& simulatedStorageLimitsSlot() noexcept
{
    static thread_local std::optional<ProgramStorageLimits> sOverride;
    return sOverride;
}

inline void setSimulatedStorageLimits(std::optional<ProgramStorageLimits> overrideLimits) noexcept
{
    simulatedStorageLimitsSlot() = overrideLimits;
}

inline ProgramStorageLimits queryProgramStorageLimits() noexcept
{
    ProgramStorageLimits hw{};
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &hw.maxVertexBlocks);
    glGetIntegerv(GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &hw.maxFragmentBlocks);
    glGetIntegerv(GL_MAX_COMBINED_SHADER_STORAGE_BLOCKS, &hw.maxCombinedBlocks);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &hw.maxBindings);
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &hw.maxBlockSize);

    if (const auto& sim = simulatedStorageLimitsSlot())
    {
        hw.maxVertexBlocks = std::min(hw.maxVertexBlocks, sim->maxVertexBlocks);
        hw.maxFragmentBlocks = std::min(hw.maxFragmentBlocks, sim->maxFragmentBlocks);
        hw.maxCombinedBlocks = std::min(hw.maxCombinedBlocks, sim->maxCombinedBlocks);
        hw.maxBindings = std::min(hw.maxBindings, sim->maxBindings);
        hw.maxBlockSize = std::min(hw.maxBlockSize, sim->maxBlockSize);
    }
    return hw;
}

// H12: Reflect active shader storage blocks on a linked GL program variant.
inline bool reflectProgramStorage(GLuint program,
                                  const ProgramStorageLimits& limits,
                                  ProgramStorageUsage* outUsage = nullptr) noexcept
{
    if (!program || !LL_GL46_ENTRY(glGetProgramInterfaceiv) || !LL_GL46_ENTRY(glGetProgramResourceiv))
    {
        return false;
    }
    ProgramStorageUsage u{};
    glGetProgramInterfaceiv(program, GL_SHADER_STORAGE_BLOCK, GL_ACTIVE_RESOURCES, &u.activeBlocks);
    if (u.activeBlocks < 0)
    {
        return false;
    }

    constexpr GLenum props[4] = {
        GL_BUFFER_BINDING,
        GL_BUFFER_DATA_SIZE,
        GL_REFERENCED_BY_VERTEX_SHADER,
        GL_REFERENCED_BY_FRAGMENT_SHADER,
    };

    for (GLint i = 0; i < u.activeBlocks; ++i)
    {
        GLint vals[4]{};
        GLsizei length = 0;
        glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, GLuint(i), 4, props, 4, &length, vals);
        if (length < 4 || vals[0] < 0)
        {
            return false;
        }
        u.highestBinding = std::max(u.highestBinding, vals[0]);
        u.largestBlockBytes = std::max<GLint64>(u.largestBlockBytes, vals[1]);
        if (vals[2]) ++u.vertexBlocks;
        if (vals[3]) ++u.fragmentBlocks;
        if (vals[2] || vals[3]) ++u.combinedBlocks;
    }

    if (outUsage)
    {
        *outUsage = u;
    }
    return u.vertexBlocks <= limits.maxVertexBlocks &&
           u.fragmentBlocks <= limits.maxFragmentBlocks &&
           u.combinedBlocks <= limits.maxCombinedBlocks &&
           (u.activeBlocks == 0 || u.highestBinding < limits.maxBindings) &&
           u.largestBlockBytes <= limits.maxBlockSize;
}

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

class GlMeshRuntime;

struct GlMeshPageBackend
{
    GlMeshRuntime* runtime{};

    static void destroyBuffersOnly(render::mesh::PageBuffers& gpu) noexcept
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
        if (!out.positions) return false;

        if (!schema.positionsOnly)
        {
            out.shading = createDeviceDsaBuffer(std::size_t(vCap) * 48u);
            if (!out.shading) { destroyBuffersOnly(out); return false; }
        }
        if (schema.weighted)
        {
            out.weights = createDeviceDsaBuffer(std::size_t(vCap) * 16u);
            if (!out.weights) { destroyBuffersOnly(out); return false; }
        }
        if (schema.original)
        {
            out.original = createDeviceDsaBuffer(std::size_t(vCap) * 32u);
            if (!out.original) { destroyBuffersOnly(out); return false; }
        }
        out.indices = createDeviceDsaBuffer(std::size_t(iCap) * schema.indexBytes);
        if (!out.indices)
        {
            destroyBuffersOnly(out);
            return false;
        }
        return true;
    }

    inline void destroyPage(render::mesh::Index pageIndex, render::mesh::PageBuffers& gpu) noexcept;
};

inline void uploadSubDataChunked(GLuint buffer, std::size_t dstOffset, const void* data, std::size_t bytes) noexcept
{
    constexpr std::size_t kChunk = 256u * 1024u;
    const auto* ptr = static_cast<const std::byte*>(data);
    std::size_t done = 0;
    while (done < bytes)
    {
        const std::size_t step = std::min(kChunk, bytes - done);
        glNamedBufferSubData(buffer, GLintptr(dstOffset + done), GLsizeiptr(step), ptr + done);
        done += step;
    }
}

inline void uploadRangeStagedOrSubData(render::slabs::StagingAllocator* staging,
                                       GLuint dstBuffer,
                                       std::size_t dstOffset,
                                       const void* data,
                                       std::size_t bytes) noexcept
{
    if (!dstBuffer || !bytes || !data) return;
    if (staging)
    {
        constexpr std::size_t kChunk = 256u * 1024u;
        const auto* ptr = static_cast<const std::byte*>(data);
        std::size_t done = 0;
        while (done < bytes)
        {
            const std::size_t step = std::min(kChunk, bytes - done);
            if (auto slice = staging->allocate(step, 16, /*allowReserve=*/false))
            {
                std::memcpy(slice->cpuPtr, ptr + done, step);
                staging->flushExplicit(*slice, step);
                glCopyNamedBufferSubData(slice->buffer, dstBuffer,
                                         GLintptr(slice->offset),
                                         GLintptr(dstOffset + done),
                                         GLsizeiptr(step));
                done += step;
            }
            else
            {
                uploadSubDataChunked(dstBuffer, dstOffset + done, ptr + done, bytes - done);
                return;
            }
        }
        return;
    }
    uploadSubDataChunked(dstBuffer, dstOffset, data, bytes);
}

inline void uploadMeshSliceToGl(const render::mesh::Slice& slice,
                                const render::mesh::PageBuffers& gpu,
                                const render::mesh::Source& src,
                                render::slabs::StagingAllocator* staging = nullptr) noexcept
{
    uploadRangeStagedOrSubData(staging, gpu.positions, std::size_t(slice.vertex) * 16u,
                               src.positions.data(), src.positions.size_bytes());
    if (!slice.schema.positionsOnly && !src.shading.empty())
    {
        uploadRangeStagedOrSubData(staging, gpu.shading, std::size_t(slice.vertex) * 48u,
                                   src.shading.data(), src.shading.size_bytes());
    }
    if (slice.schema.weighted && !src.weights.empty())
    {
        uploadRangeStagedOrSubData(staging, gpu.weights, std::size_t(slice.vertex) * 16u,
                                   src.weights.data(), src.weights.size_bytes());
    }
    if (slice.schema.original && !src.original.empty())
    {
        uploadRangeStagedOrSubData(staging, gpu.original, std::size_t(slice.vertex) * 32u,
                                   src.original.data(), src.original.size_bytes());
    }
    if (slice.schema.indexBytes == 2)
    {
        uploadRangeStagedOrSubData(staging, gpu.indices, std::size_t(slice.index) * 2u,
                                   src.narrow.data(), src.narrow.size_bytes());
    }
    else
    {
        uploadRangeStagedOrSubData(staging, gpu.indices, std::size_t(slice.index) * 4u,
                                   src.wide.data(), src.wide.size_bytes());
    }
}

struct GlSlabBackend
{
    std::uint32_t createDeviceBuffer(std::size_t bytes) noexcept
    {
        return createDeviceDsaBuffer(bytes);
    }

    void destroyDeviceBuffer(std::uint32_t id) noexcept
    {
        if (id)
        {
            const GLuint name = id;
            glDeleteBuffers(1, &name);
        }
    }

    void uploadDeviceRange(std::uint32_t id, std::size_t offset, const void* src, std::size_t bytes) noexcept
    {
        if (id && bytes)
        {
            uploadSubDataChunked(id, offset, src, bytes);
        }
    }

    void copyBufferRange(const render::slabs::CopySpan& span) noexcept
    {
        if (span.srcBuffer && span.dstBuffer && span.byteLength)
        {
            // OpenGL 4.6 §6.6 & §7.13.2 order server-side buffer copies before subsequent draws
            // on the same context without requiring a glMemoryBarrier.
            glCopyNamedBufferSubData(span.srcBuffer,
                                     span.dstBuffer,
                                     GLintptr(span.srcOffset),
                                     GLintptr(span.dstOffset),
                                     GLsizeiptr(span.byteLength));
        }
    }
};

// Persistent-mapped 3-slot GL upload ring paired with a 3-slot fenced CurrentReserve buffer (O2.3).
class GlPersistentUploadRing final : public render::slabs::StagingAllocator
{
    static constexpr std::size_t kSlots = 3;

    struct MappedRing
    {
        GLuint buffer{};
        std::byte* mapped{};
        std::size_t slotBytes{};
        std::uint64_t retire[kSlots]{};
        std::size_t slot{};
        std::size_t used{};
        bool writable{};
        bool coherent{true};

        bool open(std::size_t perSlotBytes, bool useCoherent) noexcept
        {
            slotBytes = perSlotBytes;
            coherent = useCoherent;
            const GLsizeiptr total = GLsizeiptr(perSlotBytes * kSlots);
            const GLbitfield storageFlags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT |
                                            (useCoherent ? GL_MAP_COHERENT_BIT : 0);
            const GLbitfield mapFlags = storageFlags | (useCoherent ? 0 : GL_MAP_FLUSH_EXPLICIT_BIT);
            glCreateBuffers(1, &buffer);
            if (!buffer) return false;
            glNamedBufferStorage(buffer, total, nullptr, storageFlags);
            GLint64 actual = 0;
            glGetNamedBufferParameteri64v(buffer, GL_BUFFER_SIZE, &actual);
            if (actual != total)
            {
                close();
                return false;
            }
            mapped = static_cast<std::byte*>(glMapNamedBufferRange(buffer, 0, total, mapFlags));
            if (!mapped)
            {
                close();
                return false;
            }
            slot = 0;
            used = 0;
            writable = true;
            std::fill_n(retire, kSlots, 0ull);
            return true;
        }

        void begin(std::uint64_t completed) noexcept
        {
            slot = (slot + 1) % kSlots;
            writable = (retire[slot] <= completed);
            used = writable ? 0 : slotBytes;
        }

        void seal(std::uint64_t nextFence) noexcept
        {
            if (writable && used > 0)
            {
                retire[slot] = nextFence;
            }
        }

        std::optional<Slice> tryAlloc(std::size_t bytes, std::size_t align, bool isReserve) noexcept
        {
            if (!mapped || !writable) return std::nullopt;
            const std::size_t a = std::max<std::size_t>(align, 1);
            const std::size_t aligned = (used + a - 1) & ~(a - 1);
            if (aligned > slotBytes || bytes > slotBytes - aligned)
            {
                return std::nullopt;
            }
            const std::size_t base = slot * slotBytes + aligned;
            used = aligned + bytes;
            return Slice{buffer, mapped + base, base, isReserve};
        }

        void close() noexcept
        {
            if (buffer)
            {
                glDeleteBuffers(1, &buffer);
                buffer = 0;
            }
            mapped = nullptr;
            used = 0;
            writable = false;
        }

        void abandon() noexcept
        {
            buffer = 0;
            mapped = nullptr;
            used = 0;
            writable = false;
        }
    };

    render::MemoryLedger& mLedger;
    MappedRing mPrimary;
    MappedRing mReserve;
    bool mOpened{};
    bool mForcePrimaryBusy{};

public:
    explicit GlPersistentUploadRing(render::MemoryLedger& ledger) noexcept
        : mLedger(ledger)
    {
    }

    ~GlPersistentUploadRing() override
    {
        close();
    }

    bool open(std::size_t primarySlotBytes, std::size_t reserveSlotBytes, bool coherent = true) noexcept
    {
        if (mOpened) return true;
        const std::uint64_t primaryTotal = primarySlotBytes * kSlots;
        const std::uint64_t reserveTotal = reserveSlotBytes * kSlots;
        auto r1 = mLedger.tryReserve(render::MemoryDomain::StagingRings, primaryTotal);
        auto r2 = mLedger.tryReserve(render::MemoryDomain::CurrentReserve, reserveTotal);
        if (!r1 || !r2)
        {
            return false;
        }
        if (!mPrimary.open(primarySlotBytes, coherent) || !mReserve.open(reserveSlotBytes, coherent))
        {
            mPrimary.close();
            mReserve.close();
            return false;
        }
        r1.commit();
        r2.commit();
        mOpened = true;
        return true;
    }

    void close() noexcept
    {
        if (!mOpened) return;
        const std::uint64_t pTotal = mPrimary.slotBytes * kSlots;
        const std::uint64_t rTotal = mReserve.slotBytes * kSlots;
        mPrimary.close();
        mReserve.close();
        mLedger.retire(render::MemoryDomain::StagingRings, pTotal, 0);
        mLedger.retire(render::MemoryDomain::CurrentReserve, rTotal, 0);
        mOpened = false;
    }

    void abandon() noexcept
    {
        if (!mOpened) return;
        const std::uint64_t pTotal = mPrimary.slotBytes * kSlots;
        const std::uint64_t rTotal = mReserve.slotBytes * kSlots;
        mPrimary.abandon();
        mReserve.abandon();
        mLedger.retire(render::MemoryDomain::StagingRings, pTotal, 0);
        mLedger.retire(render::MemoryDomain::CurrentReserve, rTotal, 0);
        mOpened = false;
    }

    void beginDisplay(std::uint64_t completedFence) noexcept
    {
        mPrimary.begin(completedFence);
        mReserve.begin(completedFence);
    }

    void sealDisplay(std::uint64_t nextFence) noexcept
    {
        mPrimary.seal(nextFence);
        mReserve.seal(nextFence);
    }

    void setForcePrimaryBusyForTest(bool forceBusy) noexcept
    {
        mForcePrimaryBusy = forceBusy;
    }

    std::optional<Slice> allocate(std::size_t bytes, std::size_t alignment, bool allowReserve) noexcept override
    {
        if (!mOpened) return std::nullopt;
        if (!bytes) return Slice{mPrimary.buffer, mPrimary.mapped, 0, false};
        if (!mForcePrimaryBusy)
        {
            if (auto s = mPrimary.tryAlloc(bytes, alignment, false))
            {
                return s;
            }
        }
        if (allowReserve)
        {
            return mReserve.tryAlloc(bytes, alignment, true);
        }
        return std::nullopt;
    }

    void flushExplicit(const Slice& slice, std::size_t bytes) noexcept override
    {
        if (!bytes || !slice.buffer) return;
        const bool coherent = slice.fromReserve ? mReserve.coherent : mPrimary.coherent;
        if (!coherent)
        {
            glFlushMappedNamedBufferRange(slice.buffer, GLintptr(slice.offset), GLsizeiptr(bytes));
        }
    }
};

struct MeshVaoKey
{
    render::mesh::Index meshPage{};
    GLuint orderBuffer{};
    bool pulledRoute{};
    bool positionsOnly{};
    bool weighted{};

    bool operator==(const MeshVaoKey&) const noexcept = default;
};

struct MeshVaoKeyHash
{
    std::size_t operator()(const MeshVaoKey& k) const noexcept
    {
        std::size_t h = std::size_t(k.meshPage) * 0x9e3779b97f4a7c15ull;
        h ^= std::size_t(k.orderBuffer) * 0xbf58476d1ce4e5b9ull;
        h ^= (std::size_t(k.pulledRoute) << 1) | (std::size_t(k.positionsOnly) << 2) | (std::size_t(k.weighted) << 3);
        return h;
    }
};

// Display-thread GL 4.6 runtime owning Area 5 MemoryLedger, MeshStore, Placement/Look/PrivateUV
// persistent slabs, pre-first-view copy ring, Order/View UBO ring, and DSA VAOs.
class GlMeshRuntime final
{
    static constexpr std::uint64_t kDefaultMeshBudgetBytes = 1024ull << 20; // 1 GiB Area 5 device budget

    render::MemoryLedger mLedger{kDefaultMeshBudgetBytes};
    render::mesh::Store<GlMeshPageBackend> mStore;
    render::slabs::PersistentSlabTable<render::mesh_records::PlacementRecord,
                                       render::MemoryDomain::PlacementSlabs,
                                       GlSlabBackend> mPlacements;
    render::slabs::PersistentSlabTable<render::mesh_records::LookRecord,
                                       render::MemoryDomain::LookSlabs,
                                       GlSlabBackend> mLooks;
    render::slabs::PrivateUvPool<GlSlabBackend> mPrivateUvs;
    GlPersistentUploadRing mDirtyRowRing;
    GlPersistentUploadRing mOrderViewRing;
    GlPersistentUploadRing mSliceUploadRing;
    // Final bounded fallback for residents when all persistent slots are
    // busy. Only server-ordered subdata writes touch this unmapped buffer.
    // The view stays intact across order updates and until the next view.
    static constexpr std::size_t kOrderStride = sizeof(render::mesh_records::OrderRecord);
    static constexpr std::size_t kOrderStart =
        (sizeof(render::mesh_records::MeshViewBlock) + kOrderStride - 1) / kOrderStride;
    static constexpr std::size_t kScratchBytes =
        (kOrderStart + render::mesh_records::kMaxOrderRun) * kOrderStride;
    GLuint mCurrentScratch{};
    std::unordered_map<MeshVaoKey, GLuint, MeshVaoKeyHash> mVaos;
    GLint mUboAlignment{256};
    render::slabs::FlushMetrics mLastFlush{};
    std::uint64_t mDisplaySerial{0};
    std::uint64_t mOverflowAllocations{0};
    bool mOpened{false};

    GLuint acquireVao(const MeshVaoKey& key, const render::mesh::PageBuffers& pageGpu) noexcept
    {
        auto it = mVaos.find(key);
        if (it != mVaos.end() && it->second)
        {
            return it->second;
        }
        GLuint vao = 0;
        glCreateVertexArrays(1, &vao);
        if (!vao)
        {
            return 0;
        }

        // Divisor-1 OrderRecord binding on VAO binding slot 3 (locations 5..8, stride 32):
        glEnableVertexArrayAttrib(vao, 5);
        glVertexArrayAttribFormat(vao, 5, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0);
        glVertexArrayAttribBinding(vao, 5, 3);

        glEnableVertexArrayAttrib(vao, 6);
        glVertexArrayAttribFormat(vao, 6, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4);
        glVertexArrayAttribBinding(vao, 6, 3);

        glEnableVertexArrayAttrib(vao, 7);
        glVertexArrayAttribIFormat(vao, 7, 4, GL_UNSIGNED_INT, 8);
        glVertexArrayAttribBinding(vao, 7, 3);

        glEnableVertexArrayAttrib(vao, 8);
        glVertexArrayAttribIFormat(vao, 8, 2, GL_UNSIGNED_INT, 24);
        glVertexArrayAttribBinding(vao, 8, 3);

        glVertexArrayBindingDivisor(vao, 3, 1);
        glVertexArrayVertexBuffer(vao, 3, key.orderBuffer, 0, sizeof(render::mesh_records::OrderRecord));

        // Per-vertex streams on >= 256 VAO-stream route (locations 0..4, divisor 0):
        if (!key.pulledRoute)
        {
            glEnableVertexArrayAttrib(vao, 0);
            glVertexArrayAttribFormat(vao, 0, 3, GL_FLOAT, GL_FALSE, 0);
            glVertexArrayAttribBinding(vao, 0, 0);
            glVertexArrayVertexBuffer(vao, 0, pageGpu.positions, 0, 16);

            if (!key.positionsOnly && pageGpu.shading)
            {
                glEnableVertexArrayAttrib(vao, 1);
                glVertexArrayAttribFormat(vao, 1, 3, GL_FLOAT, GL_FALSE, 0);
                glVertexArrayAttribBinding(vao, 1, 1);

                glEnableVertexArrayAttrib(vao, 2);
                glVertexArrayAttribFormat(vao, 2, 4, GL_FLOAT, GL_FALSE, 16);
                glVertexArrayAttribBinding(vao, 2, 1);

                glEnableVertexArrayAttrib(vao, 3);
                glVertexArrayAttribFormat(vao, 3, 2, GL_FLOAT, GL_FALSE, 32);
                glVertexArrayAttribBinding(vao, 3, 1);

                glVertexArrayVertexBuffer(vao, 1, pageGpu.shading, 0, 48);
            }
            if (key.weighted && pageGpu.weights)
            {
                glEnableVertexArrayAttrib(vao, 4);
                glVertexArrayAttribFormat(vao, 4, 4, GL_FLOAT, GL_FALSE, 0);
                glVertexArrayAttribBinding(vao, 4, 2);
                glVertexArrayVertexBuffer(vao, 2, pageGpu.weights, 0, 16);
            }
        }

        glVertexArrayElementBuffer(vao, pageGpu.indices);
        mVaos.emplace(key, vao);
        return vao;
    }

public:
    explicit GlMeshRuntime(std::uint64_t epoch)
        : mStore(mLedger, epoch, /*maxPageCount=*/40, /*verifyBytes=*/false,
                 render::mesh::kDefaultStreamBytes, GlMeshPageBackend{this}),
          mPlacements(mLedger, render::mesh_records::kSlabBytes, /*maxSlabs=*/8),
          mLooks(mLedger, render::mesh_records::kSlabBytes, /*maxSlabs=*/8),
          mPrivateUvs(mLedger, render::mesh_records::kSlabBytes, /*maxPages=*/4),
          mDirtyRowRing(mLedger),
          mOrderViewRing(mLedger),
          mSliceUploadRing(mLedger)
    {
        // Configure explicit per-domain budgets within the 1 GiB Area 5 device budget (F3):
        mLedger.setDomainBudget(render::MemoryDomain::MeshStore,      512ull << 20);
        mLedger.setDomainBudget(render::MemoryDomain::PlacementSlabs, 128ull << 20);
        mLedger.setDomainBudget(render::MemoryDomain::LookSlabs,      128ull << 20);
        mLedger.setDomainBudget(render::MemoryDomain::AuxStreamSlabs,  64ull << 20);
        mLedger.setDomainBudget(render::MemoryDomain::StagingRings,    96ull << 20);
        mLedger.setDomainBudget(render::MemoryDomain::CurrentReserve,  48ull << 20);
    }

    ~GlMeshRuntime()
    {
        close();
    }

    GlMeshRuntime(const GlMeshRuntime&) = delete;
    GlMeshRuntime& operator=(const GlMeshRuntime&) = delete;

    bool open() noexcept
    {
        if (mOpened) return true;
        GLint align = 256;
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
        mUboAlignment = std::max<GLint>(align, 16);

        // Dirty-row ring: 4 MiB/slot primary (12 MiB) + 2 MiB/slot CurrentReserve (6 MiB)
        // Order+View ring: 8 MiB/slot primary (24 MiB) + 4 MiB/slot CurrentReserve (12 MiB)
        // Slice-upload ring: 4 MiB/slot primary (12 MiB) + 2 MiB/slot CurrentReserve (6 MiB)
        if (!mDirtyRowRing.open(4u << 20, 2u << 20, true) ||
            !mOrderViewRing.open(8u << 20, 4u << 20, true) ||
            !mSliceUploadRing.open(4u << 20, 2u << 20, true))
        {
            close();
            return false;
        }
        auto charge = mLedger.tryReserve(render::MemoryDomain::CurrentReserve, kScratchBytes);
        if (!charge || !(mCurrentScratch = createDeviceDsaBuffer(kScratchBytes)))
        {
            close();
            return false;
        }
        charge.commit();
        mOpened = true;
        return true;
    }

    void close() noexcept
    {
        for (auto& kv : mVaos)
        {
            if (kv.second)
            {
                glDeleteVertexArrays(1, &kv.second);
            }
        }
        mVaos.clear();
        if (mCurrentScratch)
        {
            glDeleteBuffers(1, &mCurrentScratch);
            mCurrentScratch = 0;
            mLedger.retire(render::MemoryDomain::CurrentReserve, kScratchBytes, 0);
        }
        mSliceUploadRing.close();
        mOrderViewRing.close();
        mDirtyRowRing.close();
        mPrivateUvs.close();
        mLooks.close();
        mPlacements.close();
        mStore.close();
        mOpened = false;
    }

    // Drop GL handles without issuing deletes when the owning GL context was lost or replaced (F2).
    void abandon() noexcept
    {
        mVaos.clear();
        if (mCurrentScratch)
        {
            mCurrentScratch = 0;
            mLedger.retire(render::MemoryDomain::CurrentReserve, kScratchBytes, 0);
        }
        mSliceUploadRing.abandon();
        mOrderViewRing.abandon();
        mDirtyRowRing.abandon();
        mPrivateUvs.abandon();
        mLooks.abandon();
        mPlacements.abandon();
        mStore.abandon();
        mOpened = false;
    }

    void invalidateMeshPageVaos(render::mesh::Index meshPage) noexcept
    {
        for (auto it = mVaos.begin(); it != mVaos.end(); )
        {
            if (it->first.meshPage == meshPage)
            {
                if (it->second) glDeleteVertexArrays(1, &it->second);
                it = mVaos.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void beginDisplay(std::uint64_t completedFence) noexcept
    {
        if (!mOpened) return;
        ++mDisplaySerial;
        mLedger.collect(completedFence);
        mStore.collect(completedFence);
        mPlacements.collect(completedFence);
        mLooks.collect(completedFence);
        mPrivateUvs.collect(completedFence);
        mDirtyRowRing.beginDisplay(completedFence);
        mOrderViewRing.beginDisplay(completedFence);
        mSliceUploadRing.beginDisplay(completedFence);
        mLastFlush = {};
    }

    void sealDisplay(std::uint64_t nextFence) noexcept
    {
        if (!mOpened) return;
        mDirtyRowRing.sealDisplay(nextFence);
        mOrderViewRing.sealDisplay(nextFence);
        mSliceUploadRing.sealDisplay(nextFence);
    }

    render::slabs::StagingAllocator& sliceUploadRing() noexcept { return mSliceUploadRing; }
    std::uint64_t overflowAllocations() const noexcept { return mOverflowAllocations; }

    // Include group-local and nested arrivals in the display's copy totals.
    bool flushTablesBeforeFirstView(bool allowCurrentReserve = true)
    {
        if (!mOpened) return false;
        render::slabs::FlushMetrics metrics{};
        const auto start = std::chrono::steady_clock::now();
        const bool okP = mPlacements.flushBeforeFirstView(mDirtyRowRing, allowCurrentReserve, metrics);
        const bool okL = mLooks.flushBeforeFirstView(mDirtyRowRing, allowCurrentReserve, metrics);
        mLastFlush.issueMilliseconds += std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        mLastFlush.dirtyRows += metrics.dirtyRows;
        mLastFlush.contiguousSpans += metrics.contiguousSpans;
        mLastFlush.copiedBytes += metrics.copiedBytes;
        mLastFlush.reserveBytes += metrics.reserveBytes;
        mLastFlush.spillBytes += metrics.spillBytes;
        mLastFlush.usedCurrentReserve |= metrics.usedCurrentReserve;
        mLastFlush.usedDirectSpill |= metrics.usedDirectSpill;
        return okP && okL;
    }

    struct ViewBinding
    {
        GLuint buffer{};
        std::size_t offset{};
        std::size_t size{};
        explicit constexpr operator bool() const noexcept { return buffer != 0 && size != 0; }
    };

    ViewBinding uploadViewBlock(const render::mesh_records::MeshViewBlock& view, bool allowReserve = true) noexcept
    {
        const std::size_t alignedSize = (sizeof(view) + std::size_t(mUboAlignment) - 1) &
                                        ~(std::size_t(mUboAlignment) - 1);
        if (auto slice = mOrderViewRing.allocate(alignedSize, std::size_t(mUboAlignment), allowReserve))
        {
            std::memcpy(slice->cpuPtr, &view, sizeof(view));
            if (alignedSize > sizeof(view))
            {
                std::memset(slice->cpuPtr + sizeof(view), 0, alignedSize - sizeof(view));
            }
            mOrderViewRing.flushExplicit(*slice, alignedSize);
            return ViewBinding{slice->buffer, slice->offset, sizeof(view)};
        }
        if (!allowReserve || !mCurrentScratch) return {};
        glNamedBufferSubData(mCurrentScratch, 0, GLsizeiptr(sizeof(view)), &view);
        ++mOverflowAllocations;
        return ViewBinding{mCurrentScratch, 0, sizeof(view)};
    }

    struct OrderAllocation
    {
        GLuint buffer{};
        std::uint32_t baseInstance{};
        bool fromReserve{};
        explicit constexpr operator bool() const noexcept { return buffer != 0; }
    };

    OrderAllocation uploadOrders(std::span<const render::mesh_records::OrderRecord> orders,
                                 bool allowReserve = true) noexcept
    {
        if (orders.empty() || orders.size() > render::mesh_records::kMaxOrderRun) return {};
        constexpr std::size_t stride = sizeof(render::mesh_records::OrderRecord);
        const std::size_t bytes = orders.size() * stride;
        if (auto slice = mOrderViewRing.allocate(bytes, stride, allowReserve))
        {
            if ((slice->offset % stride) == 0)
            {
                std::memcpy(slice->cpuPtr, orders.data(), bytes);
                mOrderViewRing.flushExplicit(*slice, bytes);
                return OrderAllocation{
                    slice->buffer,
                    static_cast<std::uint32_t>(slice->offset / stride),
                    slice->fromReserve};
            }
        }
        if (!allowReserve || !mCurrentScratch) return {};
        glNamedBufferSubData(mCurrentScratch, GLintptr(kOrderStart * stride), GLsizeiptr(bytes), orders.data());
        ++mOverflowAllocations;
        return OrderAllocation{mCurrentScratch, static_cast<std::uint32_t>(kOrderStart), true};
    }

    template<class IndirectQueue, class BeforeIssue>
    bool issueBatch(IndirectQueue* indirect,
                    std::uint64_t nextFence,
                    const render::mesh_records::BatchKey& key,
                    const ViewBinding& viewUbo,
                    GLuint orderBuffer,
                    GLuint auxBuffer,
                    bool positionsOnly,
                    bool weighted,
                    const render::mesh::IndirectCommand* commands,
                    std::uint32_t commandCount,
                    GLuint restoreVao,
                    BeforeIssue beforeIssue) noexcept
    {
        if (!mOpened || !commands || !commandCount || !orderBuffer || !viewUbo)
        {
            return false;
        }
        render::mesh::PageBuffers pageGpu{};
        std::uint32_t placeBuf = 0;
        std::uint32_t lookBuf = 0;
        try
        {
            pageGpu = mStore.pageBuffers(key.meshPage);
            placeBuf = mPlacements.slabBuffer(key.placementPage);
            lookBuf = mLooks.slabBuffer(key.lookPage);
        }
        catch (...)
        {
            return false;
        }
        if (!pageGpu.positions || !pageGpu.indices || !placeBuf || !lookBuf)
        {
            return false;
        }

        const MeshVaoKey vaoKey{key.meshPage, orderBuffer, key.pulledRoute, positionsOnly, weighted};
        const GLuint vao = acquireVao(vaoKey, pageGpu);
        if (!vao)
        {
            return false;
        }

        // Bind UBO Slot 8 (leaving UBO slots 0..3 ReflectionProbes / GLTF* and SSBO numbers 0..7 untouched).
        glBindBufferRange(GL_UNIFORM_BUFFER, 8, viewUbo.buffer,
                          GLintptr(viewUbo.offset), GLsizeiptr(viewUbo.size));

        // Bind SSBO Slots 0..5 (leaving Slot 6 lampTransmission and Slot 7 PaletteBuffer untouched!).
        const GLuint ssbos[6] = {
            placeBuf,
            lookBuf,
            auxBuffer,
            key.pulledRoute ? pageGpu.positions : 0u,
            (key.pulledRoute && !positionsOnly) ? pageGpu.shading : 0u,
            (key.pulledRoute && weighted) ? pageGpu.weights : 0u,
        };
        glBindBuffersBase(GL_SHADER_STORAGE_BUFFER, 0, 6, ssbos);

        // All fallible allocation and validation is complete. Motion state
        // must be installed before drawing, and only for a submitted run.
        beforeIssue();
        glBindVertexArray(vao);
        const GLenum indexType = (key.indexBytes == 4) ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
        const std::size_t indexStride = (key.indexBytes == 4) ? 4u : 2u;

        std::uint32_t offset = 0;
        while (offset < commandCount)
        {
            const std::uint32_t chunk = std::min<std::uint32_t>(64u, commandCount - offset);
            const auto* cmdSlice = indirect
                ? reinterpret_cast<const decltype(indirect->commandPrototype())*>(commands + offset)
                : nullptr;
            if (!indirect || chunk < 2 || !indirect->issue(cmdSlice, chunk, indexType, nextFence))
            {
                for (std::uint32_t i = 0; i < chunk; ++i)
                {
                    const auto& c = commands[offset + i];
                    glDrawElementsInstancedBaseVertexBaseInstance(
                        GL_TRIANGLES,
                        GLsizei(c.count),
                        indexType,
                        reinterpret_cast<const void*>(std::uintptr_t(c.firstIndex) * indexStride),
                        GLsizei(c.instances),
                        c.baseVertex,
                        c.baseInstance);
                }
            }
            offset += chunk;
        }

        glBindVertexArray(restoreVao);
        return true;
    }

    render::MemoryLedger& ledger() noexcept { return mLedger; }
    const render::MemoryLedger& ledger() const noexcept { return mLedger; }
    auto& store() noexcept { return mStore; }
    const auto& store() const noexcept { return mStore; }
    auto& placements() noexcept { return mPlacements; }
    const auto& placements() const noexcept { return mPlacements; }
    auto& looks() noexcept { return mLooks; }
    const auto& looks() const noexcept { return mLooks; }
    auto& privateUvs() noexcept { return mPrivateUvs; }
    GlPersistentUploadRing& dirtyRowRing() noexcept { return mDirtyRowRing; }
    GlPersistentUploadRing& orderViewRing() noexcept { return mOrderViewRing; }
    const render::slabs::FlushMetrics& lastFlushMetrics() const noexcept { return mLastFlush; }
    std::uint32_t displaySerial() const noexcept { return static_cast<std::uint32_t>(mDisplaySerial); }
};

inline void GlMeshPageBackend::destroyPage(render::mesh::Index pageIndex, render::mesh::PageBuffers& gpu) noexcept
{
    if (runtime)
    {
        runtime->invalidateMeshPageVaos(pageIndex);
    }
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
} // namespace llgeometry::gl46
#endif // LL_HAS_GL46_DEVICE
