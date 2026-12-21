// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgeometrydevice.h"
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>

namespace llgeometry::gl46
{
// One display-thread writer, retired by the same serial as all draws.
// The std430 array contains 3 vec4 columns per joint. Bind the entire
// buffer, so range alignment never constrains the variable-sized poses.
class Palettes final
{
    using Word = std::uint32_t;
    using Serial = std::uint64_t;
    static constexpr Word slices = 3, bytes = 2u << 20;
    static constexpr Word stride = 12 * sizeof(float), capacity = bytes / stride;
    static_assert(stride == 48 && slices * capacity < (1u << 23));
    struct Entry
    {
        const void* key;
        Word start, joints;
    };

    // Keep a CPU mirror of just this display. A persistent upload mapping
    // may be write-only. A hash collision costs a fresh copy, never a hit.
    std::array<Entry, 4096> mEntries{};
    std::unique_ptr<std::byte[]> mCopy;
    std::byte* mMapped{};
    GLuint mBuffer{};
    Serial mRetire[slices]{};
    Word mSlice{}, mUsed{};
    bool mAttempted{}, mWritable{};

    void open() noexcept
    {
        mAttempted = true;
        mCopy.reset(new (std::nothrow) std::byte[bytes]);
        if (!mCopy) return;
        constexpr GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glCreateBuffers(1, &mBuffer);
        if (mBuffer)
        {
            glNamedBufferStorage(mBuffer, slices * bytes, nullptr, flags);
            mMapped = static_cast<std::byte*>(glMapNamedBufferRange(mBuffer, 0, slices * bytes, flags));
        }
        if (!mMapped) close();
    }

public:
    void begin(Serial completed) noexcept
    {
        mSlice = (mSlice + 1) % slices;
        mWritable = mRetire[mSlice] <= completed;
        if (mUsed) mEntries.fill({});
        mUsed = 0;
    }

    Palette upload(const void* key, const float* data, Word joints, Serial next) noexcept
    {
        if (!mWritable || !key || !data || !joints || joints > 255 || !next) return {};
        if (!mAttempted) open();
        if (!mMapped) return {};
        auto& row = mEntries[(reinterpret_cast<std::uintptr_t>(key) >> 3) % mEntries.size()];
        const auto size = joints * stride;
        if (row.key != key || row.joints != joints ||
            std::memcmp(data, mCopy.get() + row.start * stride, size))
        {
            if (joints > capacity - mUsed) return {};
            row = {key, mUsed, joints};
            std::memcpy(mCopy.get() + mUsed * stride, data, size);
            std::memcpy(mMapped + (mSlice * capacity + mUsed) * stride, data, size);
            mUsed += joints;
            mRetire[mSlice] = next;
        }
        // A joint index and its valid range travel together. Even a bad
        // vertex index must not fetch another avatar's joint.
        return {mBuffer, ((mSlice * capacity + row.start) << 8) | joints};
    }

    void close() noexcept
    {
        if (mBuffer) glDeleteBuffers(1, &mBuffer);
        mBuffer = 0;
        mMapped = nullptr;
        mCopy.reset();
    }
};
}
