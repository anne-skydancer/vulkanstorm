// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Vulkanstorm Contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace vkstorm::teleport
{

enum class RetireStage : std::uint8_t
{
    WaitingForAgentHandoff,
    SavingObjectCache,
    CollectingObjects,
    KillingObjects,
    CompactingDead,
    DestroyingRegion,
    ReadyToDestroy,
};

struct RegionBounds2D
{
    std::uint32_t origin_x = 0;
    std::uint32_t origin_y = 0;
    std::uint32_t width_x  = 256;
    std::uint32_t width_y  = 256;

    [[nodiscard]] constexpr bool operator==(const RegionBounds2D&) const noexcept = default;
};

[[nodiscard]] constexpr RegionBounds2D boundsFromHandle(
    std::uint64_t handle,
    std::uint32_t width_x = 256,
    std::uint32_t width_y = 256) noexcept
{
    return RegionBounds2D{
        .origin_x = static_cast<std::uint32_t>(handle >> 32U),
        .origin_y = static_cast<std::uint32_t>(handle & 0xFFFFFFFFULL),
        .width_x  = width_x == 0 ? 256U : width_x,
        .width_y  = width_y == 0 ? 256U : width_y,
    };
}

[[nodiscard]] constexpr bool regionBoundsOverlap(const RegionBounds2D& a, const RegionBounds2D& b) noexcept
{
    const std::uint64_t a_end_x = static_cast<std::uint64_t>(a.origin_x) + a.width_x;
    const std::uint64_t a_end_y = static_cast<std::uint64_t>(a.origin_y) + a.width_y;
    const std::uint64_t b_end_x = static_cast<std::uint64_t>(b.origin_x) + b.width_x;
    const std::uint64_t b_end_y = static_cast<std::uint64_t>(b.origin_y) + b.width_y;

    return (static_cast<std::uint64_t>(a.origin_x) < b_end_x)
        && (static_cast<std::uint64_t>(b.origin_x) < a_end_x)
        && (static_cast<std::uint64_t>(a.origin_y) < b_end_y)
        && (static_cast<std::uint64_t>(b.origin_y) < a_end_y);
}

// Holds a retiring source region alive while it is still referenced as gAgent.getRegion()
// (including during a live A -> B -> A or same-handle overlap flush while Phase::Moving awaits
// AgentMovementComplete). Overridden ONLY during full world/application shutdown after agent teardown.
[[nodiscard]] constexpr bool shouldDeferRetirementForAgent(
    std::uint64_t retiring_instance_id,
    std::uint64_t current_agent_region_instance_id,
    bool          shutdown_teardown) noexcept
{
    return !shutdown_teardown
        && retiring_instance_id != 0
        && retiring_instance_id == current_agent_region_instance_id;
}

// O(1) intrusive-index append into a flat pointer/smart-pointer vector (e.g. mMapObjects).
template <typename ElemT, typename RawPtrT, typename GetIndexFn, typename SetIndexFn>
inline void indexedVectorAdd(
    std::vector<ElemT>& vec,
    RawPtrT             raw_item,
    GetIndexFn&&        get_index,
    SetIndexFn&&        set_index)
{
    if (!raw_item || get_index(raw_item) != -1)
    {
        return;
    }
    set_index(raw_item, static_cast<std::int32_t>(vec.size()));
    vec.emplace_back(raw_item);
}

// O(1) intrusive-index swap-pop removal from a flat pointer/smart-pointer vector.
// Moves (never copies) the tail slot into the vacated slot so smart-pointer refcounts are not churned.
template <typename ElemT, typename RawPtrT, typename RawGetterFn, typename GetIndexFn, typename SetIndexFn>
inline bool indexedVectorSwapRemove(
    std::vector<ElemT>& vec,
    RawPtrT             raw_item,
    RawGetterFn&&       get_raw,
    GetIndexFn&&        get_index,
    SetIndexFn&&        set_index)
{
    if (!raw_item)
    {
        return false;
    }
    const std::int32_t idx = get_index(raw_item);
    if (idx < 0)
    {
        return false;
    }
    set_index(raw_item, -1);

    const std::size_t u_idx = static_cast<std::size_t>(idx);
    if (u_idx >= vec.size() || get_raw(vec[u_idx]) != raw_item)
    {
        return false;
    }

    const std::size_t last = vec.size() - 1;
    if (u_idx != last)
    {
        vec[u_idx] = std::move(vec[last]);
        if (RawPtrT moved_raw = get_raw(vec[u_idx]); moved_raw != nullptr)
        {
            set_index(moved_raw, idx);
        }
    }
    vec.pop_back();
    return true;
}

} // namespace vkstorm::teleport
