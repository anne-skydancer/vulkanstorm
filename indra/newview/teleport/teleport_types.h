// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Pure C++20 value types for the clean-room teleport subsystem.
// No OpenGL, Boost, or viewer singletons: safe for standalone C++20 unit tests.

#ifndef VKSTORM_TELEPORT_TYPES_H
#define VKSTORM_TELEPORT_TYPES_H

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

// On Linux, the viewer precompiled header pulls in <GL/glx.h> -> <X11/Xlib.h> -> <X11/X.h>,
// which defines unscoped C macros (None, Status, Bool, Success) that collide with C++20 scoped enums.
#ifdef None
#undef None
#endif
#ifdef Status
#undef Status
#endif
#ifdef Bool
#undef Bool
#endif
#ifdef Success
#undef Success
#endif

namespace vkstorm::teleport
{
    using SessionId        = std::uint64_t;
    using RegionInstanceId = std::uint64_t;
    using RegionHandle     = std::uint64_t;
    using UuidBytes        = std::array<std::uint8_t, 16>;

    inline constexpr UuidBytes kNullUuid{};

    // Protocol teleport flags matching indra/llmessage/llteleportflags.h
    inline constexpr std::uint32_t kFlagDefault         = 0u;
    inline constexpr std::uint32_t kFlagSetHomeToTarget = 1u << 0;
    inline constexpr std::uint32_t kFlagSetLastToTarget = 1u << 1;
    inline constexpr std::uint32_t kFlagViaLure         = 1u << 2;
    inline constexpr std::uint32_t kFlagViaLandmark     = 1u << 3;
    inline constexpr std::uint32_t kFlagViaLocation     = 1u << 4;
    inline constexpr std::uint32_t kFlagViaHome         = 1u << 5;
    inline constexpr std::uint32_t kFlagViaTelehub      = 1u << 6;
    inline constexpr std::uint32_t kFlagViaLogin        = 1u << 7;
    inline constexpr std::uint32_t kFlagViaGodlikeLure  = 1u << 8;
    inline constexpr std::uint32_t kFlagGodlike         = 1u << 9;
    inline constexpr std::uint32_t kFlag911             = 1u << 10;
    inline constexpr std::uint32_t kFlagDisableCancel   = 1u << 11;
    inline constexpr std::uint32_t kFlagViaRegionId     = 1u << 12;
    inline constexpr std::uint32_t kFlagIsFlying        = 1u << 13;
    inline constexpr std::uint32_t kFlagShowResetHome   = 1u << 14;
    inline constexpr std::uint32_t kFlagForceRedirect   = 1u << 15;
    inline constexpr std::uint32_t kFlagViaGlobalCoords = 1u << 16;
    inline constexpr std::uint32_t kFlagWithinRegion    = 1u << 17;

    struct HostEndpoint
    {
        std::uint32_t ip   = 0;
        std::uint16_t port = 0;

        constexpr auto operator<=>(const HostEndpoint&) const = default;

        [[nodiscard]] constexpr bool valid() const noexcept
        {
            return ip != 0 && port != 0;
        }
    };

    struct Vec3f
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;

        constexpr auto operator<=>(const Vec3f&) const = default;

        [[nodiscard]] constexpr bool isZero() const noexcept
        {
            return x == 0.0f && y == 0.0f && z == 0.0f;
        }
    };

    struct Vec3d
    {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;

        constexpr auto operator<=>(const Vec3d&) const = default;
    };

    enum class Phase : std::uint8_t
    {
        Idle = 0,
        HeldPreSend,
        Requesting,
        LocalPending,
        Moving,
        Arriving
    };

    [[nodiscard]] constexpr const char* phaseName(Phase phase) noexcept
    {
        switch (phase)
        {
            case Phase::Idle:         return "Idle";
            case Phase::HeldPreSend:  return "HeldPreSend";
            case Phase::Requesting:   return "Requesting";
            case Phase::LocalPending: return "LocalPending";
            case Phase::Moving:       return "Moving";
            case Phase::Arriving:     return "Arriving";
        }
        return "Unknown";
    }

    enum class Outcome : std::uint8_t
    {
        Arrived = 0,
        ArrivedLocal,
        Failed,
        Cancelled,
        TimedOut,
        Disconnected
    };

    [[nodiscard]] constexpr const char* outcomeName(Outcome outcome) noexcept
    {
        switch (outcome)
        {
            case Outcome::Arrived:      return "Arrived";
            case Outcome::ArrivedLocal: return "ArrivedLocal";
            case Outcome::Failed:       return "Failed";
            case Outcome::Cancelled:    return "Cancelled";
            case Outcome::TimedOut:     return "TimedOut";
            case Outcome::Disconnected: return "Disconnected";
        }
        return "Unknown";
    }

    enum class HoldGate : std::uint8_t
    {
        None            = 0,
        MaturitySync    = 1u << 0,
        OutfitAttaching = 1u << 1
    };

    [[nodiscard]] constexpr HoldGate operator|(HoldGate a, HoldGate b) noexcept
    {
        return static_cast<HoldGate>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
    }

    [[nodiscard]] constexpr HoldGate operator&(HoldGate a, HoldGate b) noexcept
    {
        return static_cast<HoldGate>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
    }

    [[nodiscard]] constexpr bool hasGate(HoldGate mask, HoldGate bit) noexcept
    {
        return (mask & bit) != HoldGate::None;
    }

    struct LocationRequest
    {
        Vec3d                       pos_global{};
        std::optional<RegionHandle> explicit_region_handle{};
        std::optional<Vec3f>        explicit_pos_local{};
        std::optional<Vec3f>        explicit_look_at{};
        bool                        keep_camera_look_at = false;
        bool                        detach_camera_focus = false;
    };

    struct LandmarkRequest
    {
        UuidBytes            asset_id{};
        bool                 is_home = false;
        std::optional<Vec3d> known_global_pos{};
    };

    struct LureRequest
    {
        UuidBytes lure_id{};
        bool      godlike = false;
    };

    struct ServerInitiatedRequest
    {
        std::uint32_t teleport_flags = 0;
    };

    using RequestPayload = std::variant<LocationRequest, LandmarkRequest, LureRequest, ServerInitiatedRequest>;

    [[nodiscard]] constexpr bool canRestartAfterFailure(const RequestPayload& payload) noexcept
    {
        // Location and Landmark requests can be retried after a maturity change;
        // Lures (paired server-side and consumed on first attempt) and server TPs cannot.
        return std::holds_alternative<LocationRequest>(payload)
            || std::holds_alternative<LandmarkRequest>(payload);
    }

    struct RegionIdentity
    {
        RegionInstanceId instance_id = 0;
        RegionHandle     handle      = 0;
        HostEndpoint     host{};
        Vec3d            origin_global{};
        float            width_m = 256.0f;

        [[nodiscard]] constexpr bool valid() const noexcept
        {
            return instance_id != 0 && handle != 0;
        }
    };

    // Renderer notification contract: separates coordinate origin shifts from camera cuts.
    // - Local teleport:      origin_shifted = false, camera_cut = true,  region_changed = false
    // - Region crossing:     origin_shifted = true,  camera_cut = false, region_changed = false
    // - Inter-region TP:     origin_shifted = true,  camera_cut = true,  region_changed = true
    struct WorldViewCut
    {
        Vec3d origin_delta{};
        bool  origin_shifted = false;
        bool  camera_cut     = false;
        bool  region_changed = false;
    };

    // Read-only UI and render-gate snapshot projected from the controller.
    struct UiSnapshot
    {
        SessionId   session_id               = 0;
        Phase       phase                    = Phase::Idle;
        bool        active                   = false;
        bool        show_fullscreen          = false;
        bool        show_mini                = false;
        bool        blocks_world_input       = false;
        bool        suppress_world_3d_render = false;
        bool        fades_audio              = false;
        bool        cancel_visible           = false;
        float       percent                  = 0.0f;
        std::string status_text{};
    };

    // Reversible side effects acquired during a session and guaranteed to unwind once.
    struct SessionEffects
    {
        bool  voice_hidden             = false;
        bool  audio_faded              = false;
        bool  rlv_cancel_locked        = false;
        bool  far_clip_stepped         = false;
        float saved_far_clip_m         = 0.0f;
        bool  started_signal_emitted   = false;
        bool  region_change_committed  = false;
        bool  used_lsl_bridge_local    = false;
    };

    // Exact unwind and completion actions emitted by the single terminal funnel.
    struct TerminalActions
    {
        SessionId   session_id                  = 0;
        Outcome     outcome                     = Outcome::Arrived;
        bool        unhide_voice                = false;
        bool        restore_audio_on_abort      = false;
        bool        unlock_rlv_cancel           = false;
        bool        restore_far_clip_now        = false;
        float       restored_far_clip_m         = 0.0f;
        bool        begin_far_clip_step_up      = false;
        bool        notify_outfit_finished      = false;
        bool        notify_outfit_failed        = false;
        bool        outfit_region_changed       = false;
        bool        emit_teleport_failed_signal = false;
        bool        reset_crossing_flag         = false;
        bool        send_teleport_cancel        = false;
        bool        force_disconnect            = false;
        std::string disconnect_reason_key{};
    };
} // namespace vkstorm::teleport

#endif // VKSTORM_TELEPORT_TYPES_H
