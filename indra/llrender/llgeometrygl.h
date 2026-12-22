// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgeometryarena.h"
#include "llgeometrypalette.h"
#include <array>
#include <cstddef>
#include <cstring>
#include <unordered_set>

namespace llgeometry::gl46
{
using Word = std::uint32_t;
using Serial = std::uint64_t;

// OpenGL DrawElementsIndirectCommand. firstIndex is in elements.
struct Command
{
    Word count, instances, firstIndex;
    std::int32_t baseVertex;
    Word baseInstance;
};
static_assert(sizeof(Command) == 20 && offsetof(Command, baseVertex) == 12 &&
              offsetof(Command, baseInstance) == 16);

// A fence covers all work up to and including a display, even draws
// issued by a viewer pass that borrowed the same geometry. If the driver
// falls behind we extend the current serial. We never promise completion
// of work that wasn't fenced or wait on the CPU for a slot.
class Timeline final
{
    static constexpr unsigned capacity = 8;
    GLsync mPending[capacity]{};
    Serial mSubmitted{}, mCompleted{};

public:
    Serial next() const noexcept { return mSubmitted + 1; }
    Serial completed() const noexcept { return mCompleted; }

    bool poll() noexcept
    {
        while (mCompleted < mSubmitted)
        {
            auto& first = mPending[mCompleted % capacity];
            const GLenum result = glClientWaitSync(first, 0, 0);
            if (result == GL_TIMEOUT_EXPIRED) break;
            if (result != GL_CONDITION_SATISFIED && result != GL_ALREADY_SIGNALED) return false;
            glDeleteSync(first);
            first = nullptr;
            ++mCompleted;
        }
        return true;
    }

    // Waits on the fence of `serial` for at most `timeoutNs` (bounded back-pressure, never a hang). False on
    // timeout, on an error and for a serial that has not been sealed yet.
    bool wait(Serial serial, std::uint64_t timeoutNs) noexcept
    {
        if (serial <= mCompleted) return true;
        if (serial > mSubmitted) return false;
        constexpr GLbitfield flushCommands = 0x00000001; // GL_SYNC_FLUSH_COMMANDS_BIT
        const GLenum result = glClientWaitSync(mPending[(serial - 1) % capacity], flushCommands, timeoutNs);
        if (result != GL_CONDITION_SATISFIED && result != GL_ALREADY_SIGNALED) return false;
        return poll() && serial <= mCompleted;
    }

    bool seal() noexcept
    {
        if (mSubmitted - mCompleted == capacity) return true;
        auto& fence = mPending[mSubmitted % capacity];
        fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        if (!fence) return false;
        ++mSubmitted;
        return true;
    }

    void close() noexcept
    {
        for (auto& f : mPending)
        {
            if (f) glDeleteSync(f);
            f = nullptr;
        }
    }
};

class Indirect final
{
    static constexpr unsigned slots = 3, capacity = 16384;
    static constexpr GLsizeiptr bytes = slots * capacity * sizeof(Command);
    GLuint mBuffer{};
    std::byte* mMapped{};
    Serial mRetire[slots]{};
    unsigned mSlot{}, mUsed{};

public:
    bool open() noexcept
    {
        constexpr GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glCreateBuffers(1, &mBuffer);
        if (!mBuffer) return false;
        glNamedBufferStorage(mBuffer, bytes, nullptr, flags);
        mMapped = static_cast<std::byte*>(glMapNamedBufferRange(mBuffer, 0, bytes, flags));
        if (!mMapped) close();
        return mMapped != nullptr;
    }

    void begin(Serial completed) noexcept
    {
        mSlot = (mSlot + 1) % slots;
        mUsed = mRetire[mSlot] <= completed ? 0 : capacity;
    }

    bool issue(const Command* entries, Word n, GLenum type, Serial serial) noexcept
    {
        if (!mMapped || !entries || n < 2 || n > 64 || n > capacity - mUsed) return false;
        const std::size_t offset = (mSlot * capacity + mUsed) * sizeof(Command);
        std::memcpy(mMapped + offset, entries, n * sizeof(Command));
        mUsed += n;
        mRetire[mSlot] = serial;
        GLint previous{};
        glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING, &previous);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, mBuffer);
        glMultiDrawElementsIndirect(GL_TRIANGLES, type, reinterpret_cast<const void*>(offset),
                                    GLsizei(n), 0);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, GLuint(previous));
        return true;
    }

    void close() noexcept
    {
        // Deleting a mapped buffer invalidates our pointer. GL retains
        // backing storage for previously submitted commands.
        if (mBuffer) glDeleteBuffers(1, &mBuffer);
        mBuffer = 0;
        mMapped = nullptr;
    }
};

// Vertex storage is split into planes. Texture indices occupy position.w.
// Vertex bindings are relative to the page, the draw adds baseVertex once.
struct Source
{
    GLuint vertices{}, indices{};
    Word mask{}, stride{}, type{};
    Serial revision{};
    const llmesh::Volume* page{};
};

template<class Buffer>
bool describe(Source& out, Command& cmd, const Buffer& vb, Word mask, Serial epoch,
              Word start, Word end, Word count, Word offset) noexcept
{
    const auto src = vb.elementSource();
    if (!src.vertices || !src.indices || src.vertices == src.indices ||
        !(mask & 1u) || mask >> 14 || (mask & ~vb.getTypeMask()) ||
        !count || count > 0x7fffffffu || count % 3 || start > end || end >= vb.getNumVerts() ||
        Serial(offset) + count > vb.getNumIndices() ||
        !((src.stride == 2 && src.type == GL_UNSIGNED_SHORT) ||
          (src.stride == 4 && src.type == GL_UNSIGNED_INT)) ||
        (Serial(offset) + count) * src.stride > vb.getIndicesSize())
        return false;
    const auto revision = vb.publishedRevision();
    if (!revision) return false;
    const auto* page = vb.volume();
    if (page && (!page->covers(vb, epoch) || page->baseVertex > 0x7fffffffu)) return false;
    out = {src.vertices, src.indices, mask, src.stride, src.type, revision, page};
    cmd = {count, 1, offset + (page ? page->indexOffset / src.stride : 0),
           page ? std::int32_t(page->baseVertex) : 0, 0};
    return true;
}

class Device final
{
    struct Array
    {
        GLuint name{}, vertices{}, indices{};
        Serial revision{};
    };

    // Page buffers stay bound for the life of the page. A dedicated
    // pair shares a VAO per mask and rebinds on a new publication.
    std::unordered_map<Serial, Array> mPages;
    std::unordered_map<Word, Array> mDedicated;
    std::unordered_set<GLuint> mUses;
    Timeline mTimeline;
    Indirect mIndirect;
    Palettes mPalettes;
    GeometryArena<Device> mArena;

    static bool storage(GLuint name, Word bytes) noexcept
    {
        if (!name || !bytes) return false;
        glNamedBufferStorage(name, bytes, nullptr, GL_DYNAMIC_STORAGE_BIT);
        GLint64 actual{};
        glGetNamedBufferParameteri64v(name, GL_BUFFER_SIZE, &actual);
        return actual == bytes;
    }

    template<class Buffer>
    GLuint array(const Source& src, const Buffer& vb)
    {
        static_assert(Buffer::TYPE_MAX == 14);
        const auto* page = src.page;
        auto& v = page ? mPages[(Serial(src.vertices) << 32) | src.mask] : mDedicated[src.mask];
        if (v.name && v.vertices == src.vertices && v.indices == src.indices &&
            (page || v.revision == src.revision))
            return v.name;
        if (!page)
        {
            mUses.insert(src.vertices);
            mUses.insert(src.indices);
        }
        if (!v.name) v.name = llmesh::createArray(src.mask);
        if (!v.name) return 0;

        GLuint buffers[14]{};
        GLintptr offsets[14]{};
        GLsizei strides[14]{};
        for (Word i = 0; i < 14; ++i)
        {
            if (!(src.mask & (1u << i))) continue;
            const bool alias = i == Buffer::TYPE_TEXTURE_INDEX;
            const auto field = alias ? Buffer::TYPE_VERTEX : typename Buffer::AttributeType(i);
            buffers[i] = src.vertices;
            offsets[i] = (page ? page->planes[field] : vb.getOffset(field)) + (alias ? 12 : 0);
            strides[i] = GLsizei(Buffer::sTypeSize[field]);
        }
        glVertexArrayVertexBuffers(v.name, 0, 14, buffers, offsets, strides);
        glVertexArrayElementBuffer(v.name, src.indices);
        v.vertices = src.vertices;
        v.indices = src.indices;
        v.revision = src.revision;
        return v.name;
    }

public:
    explicit Device(Serial epoch, Serial limit)
        : mArena(*this, limit)
    {
        supply.epoch = epoch;
    }
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    llmesh::Supply supply;

    bool open() noexcept { return mIndirect.open(); }

    bool begin() noexcept
    {
        if (!mTimeline.poll()) return false;
        supply.completed = mTimeline.completed();
        mArena.reclaim(supply.completed);
        mIndirect.begin(supply.completed);
        mPalettes.begin(supply.completed);
        return true;
    }

    bool end() noexcept { return mTimeline.seal(); }

    Serial nextFence() const noexcept { return mTimeline.next(); }
    Serial completedFence() const noexcept { return mTimeline.completed(); }
    bool waitFence(Serial serial, std::uint64_t timeoutNs) noexcept { return mTimeline.wait(serial, timeoutNs); }

    Palette uploadPalette(const void* key, const float* data, Word joints) noexcept
    {
        return mPalettes.upload(key, data, joints, mTimeline.next());
    }

    // Ownership of a standalone pair transfers to LLVertexBuffer's pool.
    static Word allocate(Word bytes) noexcept
    {
        GLuint name{};
        glCreateBuffers(1, &name);
        if (storage(name, bytes)) return name;
        if (name) glDeleteBuffers(1, &name);
        return 0;
    }

    llmesh::Receipt detach(Word name) noexcept
    {
        const auto use = mUses.find(name);
        if (use == mUses.end()) return {};
        for (auto& row : mDedicated)
        {
            auto& v = row.second;
            if (v.vertices != name && v.indices != name) continue;
            glVertexArrayVertexBuffers(v.name, 0, 14, nullptr, nullptr, nullptr);
            glVertexArrayElementBuffer(v.name, 0);
            v.vertices = v.indices = 0;
            v.revision = 0;
        }
        // A later host-only draw can borrow this buffer after its last
        // device submission. Its return must cover that use as well.
        mUses.erase(use);
        return {supply.epoch, mTimeline.next()};
    }

    bool createPage(GLuint* names, Word vertices, Word indices) noexcept
    {
        glCreateBuffers(2, names);
        if (storage(names[0], vertices) && storage(names[1], indices)) return true;
        glDeleteBuffers(2, names);
        return false;
    }

    void dropPage(GLuint vertices, GLuint indices) noexcept
    {
        llmesh::discardBindings(vertices, indices);
        for (auto it = mPages.begin(); it != mPages.end(); )
        {
            if (it->second.vertices != vertices) { ++it; continue; }
            glDeleteVertexArrays(1, &it->second.name);
            it = mPages.erase(it);
        }
        const GLuint names[] = {vertices, indices};
        glDeleteBuffers(2, names);
    }

    bool acquire(llmesh::Region& r, Word mask, Word width, Word count, Word bytes) noexcept
    {
        const bool ok = mArena.acquire(r, supply.epoch, mask, width, count, bytes);
        supply.residentBytes = mArena.bytes();
        return ok;
    }

    void release(const llmesh::Region& r) noexcept
    {
        mArena.retire(r, supply.epoch, mTimeline.next());
    }

    template<class Buffer>
    bool issue(const Buffer& vb, const Source& src, Command* commands, Word count, GLuint restore) noexcept
    {
        GLuint vao{};
        try { vao = array(src, vb); }
        catch (...) { return false; }
        if (!vao) return false;
        glBindVertexArray(vao);
        if (count == 1 || !mIndirect.issue(commands, count, src.type, mTimeline.next()))
        {
            // A busy slice changes only submission cost. All commands
            // still draw immediately, in the same order and under the
            // original state. No partial submission can be replayed.
            for (Word i = 0; i < count; ++i)
            {
                const auto& c = commands[i];
                glDrawElementsBaseVertex(GL_TRIANGLES, GLsizei(c.count), src.type,
                    reinterpret_cast<const void*>(std::uintptr_t(c.firstIndex) * src.stride),
                    c.baseVertex);
            }
        }
        glBindVertexArray(restore);
        return true;
    }

    void close() noexcept
    {
        mArena.close();
        for (auto& row : mDedicated)
            if (row.second.name) glDeleteVertexArrays(1, &row.second.name);
        mIndirect.close();
        mPalettes.close();
        mTimeline.close();
    }
};
}
