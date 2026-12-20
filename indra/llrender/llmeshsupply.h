// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <list>

namespace llmesh
{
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
};
inline thread_local Supply* active = nullptr;

inline std::uint32_t allocate(std::uint32_t bytes) noexcept
{
    return active && active->epoch && active->allocate && active->detach ? active->allocate(bytes) : 0;
}

inline Receipt detach(std::uint32_t name) noexcept
{
    return name && active && active->detach ? active->detach(name) : Receipt{};
}

// A younger item can be ready before an older one, e.g. if it never
// reached a draw. Preserve age order for the pool's normal timeout sweep.
template<class Entry>
auto oldestReady(std::list<Entry>& entries)
{
    for (auto it = entries.end(); it != entries.begin(); )
    {
        const auto& r = (--it)->mReceipt;
        if ((!r.epoch && !r.serial) ||
            (active && r.epoch && r.epoch == active->epoch && r.serial && r.serial <= active->completed))
            return it;
    }
    return entries.end();
}
}
