// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Pure C++20 VarRegion-aware coordinate resolution and non-mutating message lookup
// helpers for teleportation.

#ifndef VKSTORM_TELEPORT_COORDS_H
#define VKSTORM_TELEPORT_COORDS_H

#include "teleport_types.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vkstorm::teleport
{
    inline constexpr float  kStandardRegionWidthM = 256.0f;
    inline constexpr double kStandardRegionWidthD = 256.0;

    struct RegionMapTile
    {
        RegionHandle handle = 0;
        Vec3d        origin_global{};
        float        width_m = kStandardRegionWidthM;
    };

    struct ResolvedTargetCoords
    {
        RegionHandle target_handle = 0;
        Vec3f        pos_local{};
        bool         is_local      = false;
    };

    [[nodiscard]] constexpr RegionHandle makeRegionHandle(std::uint32_t x_origin, std::uint32_t y_origin) noexcept
    {
        return (static_cast<RegionHandle>(x_origin) << 32u) | static_cast<RegionHandle>(y_origin);
    }

    [[nodiscard]] constexpr Vec3d originFromRegionHandle(RegionHandle handle) noexcept
    {
        const auto x = static_cast<std::uint32_t>((handle >> 32u) & 0xFFFFFFFFu);
        const auto y = static_cast<std::uint32_t>(handle & 0xFFFFFFFFu);
        return Vec3d{ static_cast<double>(x), static_cast<double>(y), 0.0 };
    }

    [[nodiscard]] inline RegionHandle quantizeRegionHandle256(Vec3d pos_global) noexcept
    {
        const double clamped_x = pos_global.x > 0.0 ? pos_global.x : 0.0;
        const double clamped_y = pos_global.y > 0.0 ? pos_global.y : 0.0;
        const auto tile_x = static_cast<std::uint32_t>(std::floor(clamped_x / kStandardRegionWidthD) * kStandardRegionWidthD);
        const auto tile_y = static_cast<std::uint32_t>(std::floor(clamped_y / kStandardRegionWidthD) * kStandardRegionWidthD);
        return makeRegionHandle(tile_x, tile_y);
    }

    [[nodiscard]] constexpr bool isInsideRegionBounds(Vec3d pos_global, Vec3d origin_global, float width_m) noexcept
    {
        const double w = width_m > 0.0f ? static_cast<double>(width_m) : kStandardRegionWidthD;
        return pos_global.x >= origin_global.x && pos_global.x < (origin_global.x + w)
            && pos_global.y >= origin_global.y && pos_global.y < (origin_global.y + w);
    }

    // Unified coordinate resolver replacing the three diverging implementations in
    // doTeleportViaLocation, doTeleportViaLocationLookAt, and doTeleportViaLandmark.
    [[nodiscard]] inline ResolvedTargetCoords resolveTargetCoordinates(
        Vec3d pos_global,
        const RegionIdentity& current_region,
        std::optional<RegionMapTile> known_target_tile = std::nullopt) noexcept
    {
        if (current_region.valid() && isInsideRegionBounds(pos_global, current_region.origin_global, current_region.width_m))
        {
            return ResolvedTargetCoords{
                .target_handle = current_region.handle,
                .pos_local     = Vec3f{
                    static_cast<float>(pos_global.x - current_region.origin_global.x),
                    static_cast<float>(pos_global.y - current_region.origin_global.y),
                    static_cast<float>(pos_global.z) },
                .is_local      = true
            };
        }

        if (known_target_tile.has_value() && known_target_tile->handle != 0
            && isInsideRegionBounds(pos_global, known_target_tile->origin_global, known_target_tile->width_m))
        {
            // When we know the exact target region origin (including VarRegions), compute
            // local coordinates relative to that region's origin if its handle matches the
            // tile handle; for OpenSim quantized 256m non-local tiles without a VarRegion map
            // entry, fall through to 256m tile origin subtraction below.
            return ResolvedTargetCoords{
                .target_handle = known_target_tile->handle,
                .pos_local     = Vec3f{
                    static_cast<float>(pos_global.x - known_target_tile->origin_global.x),
                    static_cast<float>(pos_global.y - known_target_tile->origin_global.y),
                    static_cast<float>(pos_global.z) },
                .is_local      = current_region.valid() && (known_target_tile->handle == current_region.handle)
            };
        }

        const RegionHandle handle = quantizeRegionHandle256(pos_global);
        const Vec3d tile_origin = originFromRegionHandle(handle);
        return ResolvedTargetCoords{
            .target_handle = handle,
            .pos_local     = Vec3f{
                static_cast<float>(pos_global.x - tile_origin.x),
                static_cast<float>(pos_global.y - tile_origin.y),
                static_cast<float>(pos_global.z) },
            .is_local      = current_region.valid() && (handle == current_region.handle)
        };
    }

    // Single-lookup, non-mutating progress message translator.
    // Fixes process_teleport_progress's double operator[] lookup that always blanked
    // progress strings and polluted sTeleportProgressMessages with empty keys.
    template <typename MapType>
    [[nodiscard]] std::string resolveProgressMessage(std::string_view raw_key_or_text, const MapType& dictionary)
    {
        if (raw_key_or_text.empty())
        {
            return {};
        }
        const std::string key(raw_key_or_text);
        if (const auto it = dictionary.find(key); it != dictionary.end() && !it->second.empty())
        {
            return it->second;
        }
        return key;
    }

    inline void replaceAllInPlace(std::string& target, std::string_view needle, std::string_view replacement)
    {
        if (needle.empty())
        {
            return;
        }
        std::size_t pos = 0;
        while ((pos = target.find(needle, pos)) != std::string::npos)
        {
            target.replace(pos, needle.size(), replacement);
            pos += replacement.size();
        }
    }

    // Non-mutating failure message resolver. Computes the formatted reason string
    // BEFORE access-blocked handlers inspect it (fixing empty defaultMessage in process_teleport_failed).
    template <typename MapType>
    [[nodiscard]] std::string resolveFailureReason(
        std::string_view alert_message_id,
        std::string_view info_reason,
        std::string_view region_name,
        const MapType& error_dictionary)
    {
        std::string result;
        if (!alert_message_id.empty())
        {
            const std::string key(alert_message_id);
            if (const auto it = error_dictionary.find(key); it != error_dictionary.end() && !it->second.empty())
            {
                result = it->second;
            }
            else
            {
                result.assign(info_reason);
            }
            if (!region_name.empty() && !result.empty())
            {
                replaceAllInPlace(result, "[REGION_NAME]", region_name);
            }
            return result;
        }

        const std::string reason_key(info_reason);
        if (const auto it = error_dictionary.find(reason_key); it != error_dictionary.end() && !it->second.empty())
        {
            return it->second;
        }
        return reason_key;
    }
} // namespace vkstorm::teleport

#endif // VKSTORM_TELEPORT_COORDS_H
