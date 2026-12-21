// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgeometryplatform.h"
#include <cstdint>
#include <list>

namespace llmesh
{
// A paired allocation. Indices stay local to the source vertices. Each
// attribute occupies a plane of vertexCapacity elements in the GPU page.
struct Region
{
    std::uint64_t epoch{},token{};
    std::uint32_t vertices{},indices{},baseVertex{},indexOffset{},vertexCapacity{},indexCapacity{},layout{};
};

struct Volume : Region
{
    std::uint32_t planes[14]{};

    template<class Buffer>
    bool covers(const Buffer& source,std::uint64_t current) const noexcept
    {
        const auto names=source.elementSource();
        return current && epoch==current && token && vertices==names.vertices &&
            indices==names.indices && layout==source.getTypeMask() &&
            std::uint64_t(baseVertex)+source.getNumVerts()<=vertexCapacity &&
            !(indexOffset%4) && std::uint64_t(indexOffset)+source.getIndicesSize()<=indexCapacity;
    }
};

struct Receipt
{
    std::uint64_t epoch{}, serial{};
};

// Installed by the display owner for its context only. A successful DSA
// allocation transfers the name to the viewer pool. Detach drops the
// renderer's references before the name can circulate again. Neither
// callback deletes the name. Completion is published by the display loop.
struct Supply
{
    std::uint64_t epoch{}, completed{};
    std::uint32_t (*allocate)(std::uint32_t bytes) noexcept = nullptr;
    Receipt (*detach)(std::uint32_t name) noexcept = nullptr;
    bool (*acquire)(Region&,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t) noexcept = nullptr;
    void (*release)(const Region&) noexcept = nullptr;
    std::uint64_t residentBytes{};
};
inline thread_local Supply* active = nullptr;

// Display thread, only on page eviction. An inactive VAO can keep GL
// storage resident after glDeleteBuffers has retired its numeric name.
void discardBindings(std::uint32_t vertices,std::uint32_t indices) noexcept;

// Build the same attribute formats for the display and viewer arrays.
// The caller owns the returned GL name. Requires the display context.
#if LL_HAS_GL46_DEVICE
std::uint32_t createArray(std::uint32_t mask) noexcept;
#endif

// Before removing the supply, return the display to its original VAO.
void restoreBindings() noexcept;
// No GL calls when shutdown cannot use the original context.
void abandonBindings() noexcept;

inline std::uint32_t allocate(std::uint32_t bytes) noexcept
{
    return active && active->epoch && active->allocate && active->detach ? active->allocate(bytes) : 0;
}

inline Receipt detach(std::uint32_t name) noexcept
{
    return name && active && active->detach ? active->detach(name) : Receipt{};
}

// Each bin holds either unfenced returns or ordered retirement serials.
// A foreign or quarantined bin may expire but must not be recycled.
template<class Entry>
auto oldestReady(std::list<Entry>& entries)
{
    if (entries.empty()) return entries.end();
    auto it = entries.end();
    const auto& r = (--it)->mReceipt;
    if ((!r.epoch && !r.serial) ||
        (active && r.epoch && r.epoch == active->epoch && r.serial && r.serial <= active->completed))
        return it;
    return entries.end();
}
}
