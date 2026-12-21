// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <limits>
#include <utility>

namespace llframe
{
// One synchronous capture can span many display calls. A tile is readable
// only after a world pass into the expected target at the original revision.
class Capture
{
public:
    Capture(std::uint64_t revision, const void* target) noexcept
        : mRevision(revision), mTarget(target) {}

    static bool validRGB(int width, int height) noexcept
    {
        // LLImageRaw uses U16 extents and signed 32-bit byte offsets.
        return width > 0 && height > 0 && width <= 65535 && height <= 65535 &&
               width <= (std::numeric_limits<std::int32_t>::max)() / 3 / height;
    }

    struct Span
    {
        int source{}, dest{}, length{};
    };

    // Intersect a rendered tile with the final crop. The source is in
    // framebuffer coordinates, the destination in packed image pixels.
    static Span span(int tile, int size, int crop, int extent) noexcept
    {
        if (tile < 0 || size <= 0 || crop < 0 || extent <= 0) return {};
        const auto start = std::int64_t(tile) * size - crop;
        const auto source = start < 0 ? -start : 0;
        const auto dest = start > 0 ? start : 0;
        if (source >= size || dest >= extent) return {};
        const auto remaining = extent - dest;
        const auto count = size - source < remaining ? size - source : remaining;
        return {static_cast<int>(source), static_cast<int>(dest), static_cast<int>(count)};
    }

    bool accept(bool rendered, std::uint64_t revision, const void* target) noexcept
    {
        mCancelled |= !rendered || mRevision != revision || mTarget != target;
        return !mCancelled;
    }

private:
    const std::uint64_t mRevision;
    const void* const mTarget;
    bool mCancelled = false;
};

// Capture may fail before drawing or between tiles. Unwind in reverse
// order so an offscreen target is unbound before its storage is released.
template<class Restore>
class RestoreCapture final
{
public:
    explicit RestoreCapture(Restore restore) : mRestore(std::move(restore)) {}
    ~RestoreCapture() { mRestore(); }
    RestoreCapture(const RestoreCapture&) = delete;
    RestoreCapture& operator=(const RestoreCapture&) = delete;
private:
    Restore mRestore;
};
}
