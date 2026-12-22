// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgeometryplatform.h"

#include <cstdint>

class LLVertexBuffer;
class LLRenderTarget;

namespace llgeometry
{
// Owned by the display context. No GL work from global destructors or
// upload workers. Unsupported contexts retain the normal buffer path.
void initialize() noexcept;
void shutdown() noexcept;
// Allocation also happens during startup and resize, outside a display scope.
bool available() noexcept;
// The platform swaps only the native back buffer. These boundaries acquire
// and publish a private surface when the actual window can support one.
bool acquireWindow(std::uint32_t width, std::uint32_t height) noexcept;
bool prepareSwap() noexcept;
bool active() noexcept;
bool inGBuffer() noexcept;
bool canSubmitSun(const LLRenderTarget& cascade) noexcept;

#if LL_HAS_GL46_DEVICE
namespace gl46
{
class GlMeshRuntime;
}

// The shader manager can run before display storage is created. Query
// this context's entry points and limits without allocating or binding.
bool supportsDisplayPalette() noexcept;

// The Area 5 mesh store runtime, opened on first use. Null unless this is the owner's context, inside an
// outer display that can draw (not a snapshot), and the context supports the store. The caller is the display
// thread. The runtime allocates nothing until open() is called on it.
gl46::GlMeshRuntime* meshRuntime() noexcept;
// The runtime outside a display, for releases and other bookkeeping that issues no GL call. Null when none exists.
gl46::GlMeshRuntime* meshRuntimeForBookkeeping() noexcept;
#endif

// Zero selects the ordinary uniform palette. A nonzero selector refers
// only to the current display and is consumed immediately by the draw.
struct Palette
{
    std::uint32_t buffer{}, selector{};
};
Palette uploadPalette(const void* identity, const float* packed, std::uint32_t joints) noexcept;

class Display final
{
public:
    explicit Display(bool snapshot) noexcept;
    ~Display();
    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;
private:
    bool mOwner = false;
};

class GBuffer final
{
public:
    explicit GBuffer(LLRenderTarget& target) noexcept;
    ~GBuffer();
    GBuffer(const GBuffer&) = delete;
    GBuffer& operator=(const GBuffer&) = delete;
private:
    bool mOwner = false;
};

// One immediately consumed indexed triangle range. Offset is local to
// this publication and expressed in elements, for both U16 and U32.
struct Draw
{
    LLVertexBuffer* buffer;
    std::uint32_t start, end, count, offset;
};

// Caller owns all shader and material state. A batch is an ordered run
// under that same state. A false result means no command was issued.
bool submit(const Draw& draw, std::uint32_t mask = 0) noexcept;
bool submitBatch(const Draw* draws, std::uint32_t count, std::uint32_t mask = 0) noexcept;
}
