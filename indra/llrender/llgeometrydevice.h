// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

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
bool active() noexcept;
bool inGBuffer() noexcept;
bool canSubmitSun(const LLRenderTarget& cascade) noexcept;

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
