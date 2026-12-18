// SPDX-License-Identifier: GPL-3.0-or-later
// No GL context. Simulate explicit host publication and device timeline progress.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <thread>
#include <type_traits>
#include <vector>

using GLuint = unsigned int;
using GLbitfield = unsigned int;
using GLintptr = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;
constexpr GLbitfield GL_MAP_WRITE_BIT = 0x02, GL_MAP_PERSISTENT_BIT = 0x40;
constexpr GLbitfield GL_MAP_FLUSH_EXPLICIT_BIT = 0x10, GL_MAP_COHERENT_BIT = 0x80;
constexpr GLbitfield GL_UNIFORM_BARRIER_BIT = 0x04;

#include "../gl46/upload_ring.h"

namespace
{
void verify(bool ok, int line)
{
    if (!ok)
    {
        std::cerr << "Upload invariant failed at line " << line << '\n';
        std::exit(1);
    }
}
#define check(test) verify((test), __LINE__)

template<class Error = std::logic_error, class F>
void rejects(F action)
{
    try { action(); }
    catch (const Error&) { return; }
    check(false);
}

struct FakeGl
{
    static constexpr GLuint object = 17;
    bool failCreate = false, failMap = false, valid = true, live = false, mapped = false;
    int creates = 0, deletes = 0, unmaps = 0, flushes = 0;
    int barriers = 0;
    GLbitfield storage = 0, access = 0;
    GLintptr flushOffset = -1;
    GLsizeiptr flushSize = 0;
    std::vector<std::byte> host, visible;

    void CreateBuffers(int count, GLuint* name)
    {
        check(!live && count == 1);
        ++creates;
        live = !failCreate;
        *name = live ? object : 0;
    }

    void NamedBufferStorage(GLuint name, GLsizeiptr bytes, const void* src, GLbitfield flags)
    {
        check(live && name == object && bytes > 0 && !src);
        storage = flags;
        host.assign(static_cast<std::size_t>(bytes), std::byte{0xcc});
        visible = host;
    }

    void* MapNamedBufferRange(GLuint name, GLintptr offset, GLsizeiptr bytes, GLbitfield flags)
    {
        check(live && !mapped && name == object && offset == 0);
        check(static_cast<std::size_t>(bytes) == host.size());
        access = flags;
        mapped = !failMap;
        return mapped ? host.data() : nullptr;
    }

    void FlushMappedNamedBufferRange(GLuint name, GLintptr offset, GLsizeiptr bytes)
    {
        check(mapped && name == object && (access & GL_MAP_FLUSH_EXPLICIT_BIT));
        check(offset >= 0 && bytes > 0 && static_cast<std::size_t>(offset + bytes) <= host.size());
        ++flushes;
        flushOffset = offset;
        flushSize = bytes;
        std::memcpy(visible.data() + offset, host.data() + offset, static_cast<std::size_t>(bytes));
    }

    void MemoryBarrier(GLbitfield mask)
    {
        check(mask == GL_UNIFORM_BARRIER_BIT && flushes == barriers+1);
        ++barriers;
    }

    bool UnmapNamedBuffer(GLuint name)
    {
        check(mapped && name == object);
        ++unmaps;
        mapped = false;
        return valid;
    }

    void DeleteBuffers(int count, const GLuint* name)
    {
        check(live && !mapped && count == 1 && *name == object);
        ++deletes;
        live = false;
    }

    const std::byte* device() const
    {
        return (storage & GL_MAP_COHERENT_BIT) ? host.data() : visible.data();
    }
};

using Ring = render::gl46::UploadRing<FakeGl>;
static_assert(!std::is_copy_constructible_v<Ring> && !std::is_move_constructible_v<Ring>);

void timeline(bool coherent)
{
    FakeGl gl;
    {
        // A 19-byte capacity rounds up to a 32-byte stride. Padding must
        // never be usable space for a batch.
        Ring ring(gl, 19, 3, 16, coherent);
        check(ring.buffer() == FakeGl::object && gl.host.size() == 96);
        const auto flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT;
        check(gl.storage == (flags | (coherent ? GL_MAP_COHERENT_BIT : 0u)));
        check(gl.access == (flags | (coherent ? GL_MAP_COHERENT_BIT : GL_MAP_FLUSH_EXPLICIT_BIT)));
        check(ring.blockingSerial() == 0);
        rejects([&]{ ring.push("x", 1); });
        rejects([&]{ ring.abort(); });
        rejects([&]{ ring.publish(); });
        rejects([&]{ ring.seal(5); });
        check(ring.begin(4));
        rejects([&]{ ring.publish(); });
        rejects([&]{ ring.begin(4); });
        rejects([&]{ ring.close(4); });
        rejects([&]{ ring.push(nullptr, 1); });
        rejects([&]{ ring.push("x", 0); });
        check(ring.push("abort", 5) == 0);
        rejects([&]{ ring.seal(5); });
        ring.abort();
        check(gl.flushes == 0 && ring.blockingSerial() == 0);
        rejects([&]{ ring.begin(3); });
        for (std::size_t i = 0; i < 3; ++i)
        {
            check(ring.begin(4));
            const auto offset = 32 * i;
            check(ring.push("abc", 3) == offset);
            rejects<std::length_error>([&]{ ring.push("1234", 4); });
            rejects<std::length_error>([&]{ ring.push("x", (std::numeric_limits<std::size_t>::max)()); });
            check(ring.push("def", 3) == offset + 16);
            rejects<std::length_error>([&]{ ring.push("x", 1); });
            if (!coherent)
                check(gl.device()[offset] == std::byte{0xcc});
            ring.publish();
            if (!coherent)
                check(gl.flushOffset == static_cast<GLintptr>(offset) && gl.flushSize == 19);
            check(std::memcmp(gl.device() + offset, "abc", 3) == 0);
            check(std::memcmp(gl.device() + offset + 16, "def", 3) == 0);
            rejects([&]{ ring.push("x", 1); });
            rejects([&]{ ring.publish(); });
            rejects([&]{ ring.abort(); });
            rejects([&]{ ring.begin(4); });
            rejects([&]{ ring.seal(0); });
            rejects([&]{ ring.seal(i == 0 ? 4 : 5); });
            ring.seal(5 + i * 3);
            rejects([&]{ ring.seal(20); });
        }
        check(gl.flushes == (coherent ? 0 : 3));
        check(gl.flushes == gl.barriers);
        const auto inFlight = gl.host;
        for (int i = 0; i < 4; ++i)
            check(!ring.begin(4) && ring.blockingSerial() == 5);
        rejects([&]{ ring.push("x", 1); });
        check(inFlight == gl.host);
        check(ring.begin(5));
        check(ring.push("0123456789012345678", 19) == 0);
        ring.publish();
        rejects([&]{ ring.seal(11); });
        ring.seal(15);
        check(!ring.begin(7) && ring.blockingSerial() == 8);
        check(ring.begin(8));
        check(ring.push("z", 1) == 32);
        ring.abort();
        check(std::memcmp(gl.host.data() + 64, inFlight.data() + 64, 32) == 0);
        rejects([&]{ ring.close(14); });
        check(ring.close(15));
        rejects([&]{ ring.close(15); });
        rejects([&]{ ring.begin(15); });
        rejects([&]{ (void)ring.buffer(); });
    }
    check(gl.unmaps == 1 && gl.deletes == 1 && !gl.live);
}

void lifetime()
{
    FakeGl gl;
    rejects([&]{ Ring ring(gl, 1, 2, 1, true); });
    rejects([&]{ Ring ring(gl, 1, 3, 0, true); });
    rejects([&]{ Ring ring(gl, 0, 3, 1, true); });
    const auto huge = (std::numeric_limits<std::size_t>::max)();
    rejects<std::length_error>([&]{ Ring ring(gl, huge, 3, 4, true); });
    rejects<std::length_error>([&]{ Ring ring(gl, 2, huge, 1, true); });
    rejects<std::length_error>([&]{ Ring ring(gl, 1, 3, huge, true); });
    check(gl.creates == 0);
    gl.failCreate = true;
    rejects<std::runtime_error>([&]{ Ring ring(gl, 8, 3, 8, true); });
    check(gl.deletes == 0);
    gl.failCreate = false;
    gl.failMap = true;
    rejects<std::runtime_error>([&]{ Ring ring(gl, 8, 3, 8, true); });
    check(gl.deletes == 1 && gl.unmaps == 0);
    gl.failMap = false;
    {
        Ring ring(gl, 10, 4, 7, false);
        std::thread other([&]{
            rejects([&]{ ring.begin(0); });
            rejects([&]{ (void)ring.buffer(); });
            rejects([&]{ ring.close(0); });
        });
        other.join();
        check(ring.begin(12));
        check(ring.push("A", 1) == 0 && ring.push("B", 1) == 7);
        ring.publish();
        rejects([&]{ ring.seal(12); });
        ring.seal(13);
        check(ring.begin(13) && ring.push("C", 1) == 14);
        ring.abort();
    }
    check(gl.deletes == 2 && gl.unmaps == 1);
    gl.valid = false;
    Ring ring(gl, 1, 3, 1, false);
    check(!ring.close(0));
    check(gl.deletes == 3 && gl.unmaps == 2);
}
}

int main()
{
    lifetime();
    timeline(false);
    timeline(true);
    std::cout << "PASS. Upload ownership, flags, alignment, capacity, publication and retirement.\n";
}
