// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include <cstddef>
#include <cstring>

namespace render::gl46
{
// One coherent command slice per display. Multiple state-compatible runs
// append before the same presentation fence. No range is rewritten in place.
class AlphaIndirect final
{
public:
    struct Entry
    {
        std::uint32_t count, instances, firstIndex;
        std::int32_t baseVertex;
        std::uint32_t baseInstance;
    };
    static_assert(sizeof(Entry)==20 && offsetof(Entry,baseVertex)==12 &&
                  offsetof(Entry,baseInstance)==16);
    struct Stats
    {
        std::uint64_t submissions{}, commands{}, busy{}, full{};
    } stats;

private:
    static constexpr unsigned slots=3, capacity=16384;
    static constexpr GLsizeiptr bytes=slots*capacity*sizeof(Entry);
    Device& device;
    Api& gl;
    GLuint buffer{};
    std::byte* mapped{};
    std::uint64_t display{}, retire[slots]{};
    unsigned slot{}, used{};
    bool writable{};

public:
    explicit AlphaIndirect(Device& d):device(d),gl(d.gl)
    {
        device.owner();
        device.admit(bytes);
        constexpr GLbitfield flags=GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT|GL_MAP_COHERENT_BIT;
        gl.CreateBuffers(1,&buffer);
        if (!buffer) throw std::runtime_error("M5 command buffer creation");
        gl.NamedBufferStorage(buffer,bytes,nullptr,flags);
        mapped=static_cast<std::byte*>(gl.MapNamedBufferRange(buffer,0,bytes,flags));
        if (!mapped)
        {
            gl.DeleteBuffers(1,&buffer);
            throw std::runtime_error("M5 command ring mapping");
        }
        device.account(bytes);
    }
    AlphaIndirect(const AlphaIndirect&)=delete;
    AlphaIndirect& operator=(const AlphaIndirect&)=delete;

    void begin(std::uint64_t id)
    {
        device.owner();
        if (!mapped || id<=display) throw std::logic_error("M5 command display order");
        display=id;
        slot=unsigned(id%slots);
        used=0;
        writable=retire[slot]<=device.timeline.completed();
    }

    // The owner validates context, geometry ranges and common draw state.
    // A decline is always pre-issue, leaving the direct route available.
    bool draw(const Entry* entries,unsigned count,unsigned indexBytes) noexcept
    {
        if (!entries || count<2 || count>64 || (indexBytes!=2 && indexBytes!=4) ||
            !display || !mapped) return false;
        if (!writable) { ++stats.busy; return false; }
        if (count>capacity-used) { ++stats.full; return false; }

        const std::size_t offset=(slot*capacity+used)*sizeof(Entry);
        std::memcpy(mapped+offset,entries,count*sizeof(Entry));
        used+=count;
        retire[slot]=device.timeline.next();

        // LLVertexBuffer caches this binding independently of the VAO.
        GLint previous{};
        glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&previous);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,buffer);
        gl.MultiDrawElementsIndirect(GL_TRIANGLES,indexBytes==2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
            reinterpret_cast<const void*>(offset),GLsizei(count),0);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,GLuint(previous));
        ++stats.submissions;
        stats.commands+=count;
        return true;
    }

    void close()
    {
        device.owner();
        if (!mapped) return;
        for (auto serial:retire)
            if (serial>device.timeline.completed()) throw std::logic_error("M5 commands still active");
        const auto ok=gl.UnmapNamedBuffer(buffer);
        gl.DeleteBuffers(1,&buffer);
        buffer=0;
        mapped=nullptr;
        device.stats.committed-=bytes;
        if (!ok) throw std::runtime_error("M5 command ring data lost");
    }
};
}
