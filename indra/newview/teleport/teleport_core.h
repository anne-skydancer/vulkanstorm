// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Layer 1 clean-room C++20 teleport state machine.
// Pure deterministic logic with explicit timestamps and command outputs:
// zero globals, zero OpenGL, zero Boost, zero LLMessageSystem calls.

#ifndef VKSTORM_TELEPORT_CORE_H
#define VKSTORM_TELEPORT_CORE_H

#include "teleport_types.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vkstorm::teleport
{
    struct Config
    {
        double      base_expiry_sec            = 15.0;
        double      per_attachment_expiry_sec  = 3.0;
        double      local_timeout_sec          = 10.0;
        double      hold_maturity_timeout_sec  = 30.0;
        double      handoff_retry_interval_sec = 1.5;
        std::uint32_t max_handoff_retries      = 3;
        double      arrival_delay_sec          = 2.0;
        double      parcel_grace_sec           = 15.0;
        double      cancelled_reconcile_sec     = 30.0;
        double      svc5290_guard_sec           = 0.5;
        double      duplicate_finish_window_sec = 15.0;
        bool        disable_teleport_screens   = false;
        bool        always_show_cancel         = false;
        bool        far_clip_stepping_enabled  = false;
        float       current_far_clip_m         = 128.0f;
        float       stepped_far_clip_m         = 32.0f;
        bool        lsl_bridge_available       = false;
        bool        fly_after_teleport         = false;
        bool        reset_camera_on_tp         = false;

        std::string msg_pending        = "Teleport pending...";
        std::string msg_outfit_pending = "Waiting for outfit attachments...";
        std::string msg_requesting     = "Requesting teleport...";
        std::string msg_contacting     = "Contacting new region...";
        std::string msg_arriving       = "Arriving...";
    };

    struct StartResult
    {
        enum class Status : std::uint8_t
        {
            Accepted = 0,
            RejectedNoRegion,
            RejectedBusy
        };

        Status                      status                  = Status::RejectedNoRegion;
        SessionId                   session_id              = 0;
        Phase                       phase                   = Phase::Idle;
        bool                        hide_voice              = false;
        bool                        fade_audio              = false;
        bool                        detach_camera_focus     = false;
        bool                        prepare_common_tp       = false;
        bool                        step_far_clip           = false;
        float                       stepped_far_clip_m      = 32.0f;
        float                       saved_far_clip_m        = 0.0f;
        bool                        reset_mouselook_fov     = false;
        bool                        select_next_motd        = false;
        bool                        send_wire_request_now   = false;
        bool                        send_lsl_bridge_local   = false;
        std::optional<RequestPayload> wire_payload{};
    };

    struct GateUpdateResult
    {
        bool                          dispatched            = false;
        StartResult                   dispatch{};
        std::optional<TerminalActions> aborted{};
    };

    struct TeleportStartActions
    {
        bool accepted                = false;
        bool emit_started_signal     = false;
        bool notify_server_tp_outfit = false;
        bool fade_audio              = false;
        bool play_teleport_out_sound = false;
    };

    struct FinishEvent
    {
        bool           agent_id_matches = false;
        RegionIdentity current_region{};
        RegionIdentity target_region{};
        std::uint32_t  location_id      = 0;
        std::uint32_t  teleport_flags   = 0;
        std::string    seed_capability{};
    };

    struct FinishActions
    {
        bool         accepted                       = false;
        bool         is_duplicate_update            = false;
        bool         restored_cancelled_request     = false;
        bool         synthesized_unsolicited_start  = false;
        bool         emit_started_signal            = false;
        bool         hide_voice                     = false;
        bool         fade_audio                     = false;
        bool         step_far_clip                  = false;
        float        stepped_far_clip_m             = 32.0f;
        float        saved_far_clip_m               = 0.0f;
        bool         save_back_slurl                = false;
        bool         set_home_to_target             = false;
        bool         enable_circuit                 = false;
        bool         send_use_circuit_code          = false;
        bool         send_complete_agent_movement   = false;
        bool         apply_seed_capability          = false;
        bool         set_flying                     = false;
        HostEndpoint target_host{};
        std::string  seed_capability{};
    };

    struct MovementCompleteEvent
    {
        bool           agent_id_matches     = false;
        bool           session_id_matches   = false;
        bool           is_initial_login     = false;
        RegionIdentity current_region{};
        RegionIdentity target_region{};
        Vec3f                agent_pos_local{};
        Vec3f                sim_look_at{};
        Vec3d                origin_delta{};
        std::optional<Vec3d> landing_pos_global{};
        HostEndpoint         sender_host{};
        bool                 sender_circuit_alive = true;
    };

    struct MovementActions
    {
        enum class Kind : std::uint8_t
        {
            IgnoreInvalidIdentity = 0,
            DisconnectInvalidTarget,
            DisconnectNoCurrentRegion,
            CommitTeleportArrival,
            CommitLoginOrCrossing
        };

        Kind         kind                           = Kind::IgnoreInvalidIdentity;
        bool         is_teleport_arrival            = false;
        bool         keep_camera_look_at            = false;
        bool         reset_camera_behind_avatar     = false;
        bool         send_reliable_agent_update     = false;
        bool         reset_texture_stats            = false;
        bool         arm_kill_object_delay          = false;
        bool         fire_parcel_arrival_now        = false;
        bool         parcel_arrival_region_changed  = false;
        double       committed_region_change_sec    = 0.0;
        WorldViewCut                  view_cut{};
        std::string                   disconnect_reason_key{};
        std::optional<TerminalActions> terminal{};
    };

    struct LocalTeleportEvent
    {
        bool                 agent_id_matches              = false;
        std::uint32_t        location_id                   = 0;
        Vec3f                agent_pos_local{};
        Vec3f                sim_look_at{};
        std::optional<Vec3d> landing_pos_global{};
        std::uint32_t        teleport_flags                = 0;
        bool                 same_parcel                   = true;
        RegionInstanceId     current_region_instance       = 0;
        bool                 current_region_live           = true;
        bool                 sender_matches_current_region = true;
    };

    struct LocalTeleportActions
    {
        bool                          accepted                    = false;
        bool                          set_flying                  = false;
        bool                          keep_camera_look_at         = false;
        bool                          reset_camera_behind_avatar  = false;
        bool                          send_reliable_agent_update  = false;
        bool                          fire_parcel_arrival_now     = false;
        WorldViewCut                  view_cut{};
        std::optional<TerminalActions> terminal{};
    };

    struct FailedEvent
    {
        bool        agent_id_matches       = false;
        bool        handled_access_blocked = false;
        std::string raw_message_id{};
        std::string resolved_reason{};
        bool        current_region_live    = true;
    };

    struct FailedActions
    {
        bool                          accepted              = false;
        bool                          show_error_modal      = false;
        bool                          suppressed_bridge_msg = false;
        std::string                   modal_reason{};
        std::optional<TerminalActions> terminal{};
    };

    struct ParcelArrivalActions
    {
        bool                 fire_parcel_consumers  = false;
        bool                 notify_outfit_finished = false;
        bool                 region_changed         = false;
        bool                 emit_chat_separator    = false;
        bool                 is_local               = false;
        std::optional<Vec3d> landing_pos_global{};
    };

    struct DisableRegionActions
    {
        enum class Kind : std::uint8_t
        {
            RetireRegion = 0,
            RetireDepartingSource,
            FailTargetToLiveSource,
            ForceDisconnect
        };

        Kind                          kind = Kind::RetireRegion;
        std::optional<TerminalActions> terminal{};
    };

    struct TickActions
    {
        bool                          retry_destination_handshake = false;
        HostEndpoint                  retry_host{};
        std::uint32_t                 retry_number                = 0;
        bool                          arm_skipped_outfit_check    = false;
        std::optional<TerminalActions> terminal{};
    };

    class StateMachine
    {
    public:
        StateMachine() = default;

        [[nodiscard]] StartResult beginClientTeleport(
            RequestPayload payload,
            const RegionIdentity& current_region,
            bool is_local_target,
            HoldGate active_gates,
            bool rlv_locks_cancel,
            double now_sec,
            const Config& cfg);

        [[nodiscard]] GateUpdateResult updateHoldGates(
            HoldGate remaining_gates,
            bool gate_failed,
            double now_sec,
            const Config& cfg);

        [[nodiscard]] std::optional<TerminalActions> cancelTeleport(double now_sec);
        [[nodiscard]] std::optional<TerminalActions> completeArrivalEarly();

        [[nodiscard]] bool hasRestartableFailedRequest() const noexcept
        {
            return mRestartableFailed.has_value();
        }

        [[nodiscard]] const std::optional<RequestPayload>& restartableFailedRequest() const noexcept
        {
            return mRestartableFailed;
        }

        void clearRestartableFailedRequest() noexcept
        {
            mRestartableFailed.reset();
        }

        [[nodiscard]] std::optional<RequestPayload> takeRestartableFailedRequest() noexcept
        {
            auto out = std::move(mRestartableFailed);
            mRestartableFailed.reset();
            return out;
        }

        [[nodiscard]] TeleportStartActions onTeleportStart(
            std::uint32_t teleport_flags,
            bool rlv_allows_cancel,
            double now_sec,
            const Config& cfg);

        void onTeleportProgress(
            std::uint32_t teleport_flags,
            std::string_view resolved_message,
            bool rlv_allows_cancel,
            const Config& cfg);

        [[nodiscard]] FinishActions onTeleportFinish(
            const FinishEvent& ev,
            double now_sec,
            const Config& cfg);

        [[nodiscard]] MovementActions onAgentMovementComplete(
            const MovementCompleteEvent& ev,
            double now_sec,
            const Config& cfg);

        [[nodiscard]] LocalTeleportActions onTeleportLocal(
            const LocalTeleportEvent& ev,
            double now_sec,
            const Config& cfg);

        [[nodiscard]] FailedActions onTeleportFailed(
            const FailedEvent& ev,
            double now_sec);

        [[nodiscard]] ParcelArrivalActions onParcelProperties(
            RegionInstanceId parcel_region_instance,
            double now_sec);

        [[nodiscard]] DisableRegionActions onRegionDisabled(
            RegionInstanceId disabled_instance,
            RegionInstanceId current_agent_region_instance,
            double now_sec);

        void noteDestinationFrameRendered() noexcept;
        void armInitialLoginParcel(RegionInstanceId login_region_instance, double now_sec) noexcept;
        [[nodiscard]] constexpr bool hasPendingParcel() const noexcept { return mPendingParcel.has_value(); }
        [[nodiscard]] bool tickIdlePendingParcel(double now_sec, double parcel_grace_sec = 15.0) noexcept;
        void reset() noexcept;

        [[nodiscard]] TickActions tick(
            double now_sec,
            int attachment_count,
            bool window_minimized,
            const Config& cfg);

        [[nodiscard]] UiSnapshot uiSnapshot(
            double now_sec,
            int attachment_count,
            bool rlv_allows_cancel,
            const Config& cfg) const;

        [[nodiscard]] constexpr Phase phase() const noexcept { return mPhase; }
        [[nodiscard]] constexpr bool isIdle() const noexcept { return mPhase == Phase::Idle; }
        [[nodiscard]] constexpr bool isHeldPreSend() const noexcept { return mPhase == Phase::HeldPreSend; }
        [[nodiscard]] constexpr bool isHeldLocalTarget() const noexcept
        {
            return mPhase == Phase::HeldPreSend && mSession.is_local_target;
        }
        [[nodiscard]] bool revalidateTargetRegion(const RegionIdentity& replacement) noexcept;
        [[nodiscard]] constexpr bool allowsAgentUpdate() const noexcept
        {
            return mPhase == Phase::Idle || mPhase == Phase::Arriving;
        }
        [[nodiscard]] constexpr SessionId activeSessionId() const noexcept { return mSession.session_id; }
        [[nodiscard]] constexpr HoldGate holdGates() const noexcept { return mHoldGates; }
        [[nodiscard]] constexpr bool activeSessionLocksRlvCancel() const noexcept
        {
            return mPhase != Phase::Idle && mSession.effects.rlv_cancel_locked;
        }
        [[nodiscard]] constexpr double committedRegionChangeStartSec() const noexcept
        {
            return mCommittedRegionChangeStartSec;
        }
        [[nodiscard]] constexpr RegionInstanceId departingRegionInstance() const noexcept
        {
            return mPhase == Phase::Moving ? mSession.source_region.instance_id : 0;
        }
        [[nodiscard]] constexpr RegionInstanceId targetRegionInstance() const noexcept
        {
            return (mPhase == Phase::Moving || mPhase == Phase::Arriving) ? mSession.target_region.instance_id : 0;
        }
        [[nodiscard]] bool keepsCameraLookAt() const noexcept;
        [[nodiscard]] bool isWithinPostArrivalKillGuard(double now_sec, double guard_window_sec) const noexcept;

    private:
        struct ActiveSession
        {
            SessionId      session_id                 = 0;
            RequestPayload payload                    = ServerInitiatedRequest{};
            RegionIdentity source_region{};
            RegionIdentity target_region{};
            bool           is_local_target            = false;
            double         started_at_sec             = 0.0;
            double         teleport_start_stamp_sec   = 0.0;
            double         phase_entered_at_sec       = 0.0;
            double         finish_received_at_sec     = 0.0;
            double         last_handshake_sent_at_sec = 0.0;
            std::uint32_t  handshake_retries          = 0;
            std::uint32_t  location_id                = 0;
            std::uint32_t  teleport_flags             = 0;
            std::uint32_t  arrival_rendered_frames    = 0;
            bool           cancel_disabled_by_server  = false;
            bool           source_disabled_in_moving  = false;
            std::string    seed_capability{};
            std::string    status_text{};
            SessionEffects effects{};
        };

        struct CancelledSnapshot
        {
            SessionId      session_id               = 0;
            RequestPayload payload                  = ServerInitiatedRequest{};
            RegionIdentity source_region{};
            double         teleport_start_stamp_sec = 0.0;
            double         cancelled_at_sec         = 0.0;
            bool           rlv_cancel_locked        = false;
        };

        struct PendingParcelArrival
        {
            RegionInstanceId     region_instance       = 0;
            bool                 region_changed        = false;
            bool                 emit_chat_separator   = false;
            bool                 is_initial_login      = false;
            bool                 is_local              = false;
            std::optional<Vec3d> landing_pos_global{};
            double               armed_at_sec          = 0.0;
        };

        struct CompletedHandoffSignature
        {
            RegionIdentity target_region{};
            std::uint32_t  location_id     = 0;
            std::uint32_t  teleport_flags  = 0;
            std::string    seed_capability{};
            double         finished_at_sec = 0.0;
            double         arrived_at_sec  = 0.0;
        };

        [[nodiscard]] StartResult dispatchWirePhase(double now_sec, const Config& cfg);
        [[nodiscard]] TerminalActions finishSession(
            Outcome outcome,
            bool send_cancel,
            bool force_disconnect = false,
            std::string_view disconnect_key = {},
            bool current_region_live = true,
            bool suppress_failed_signal = false);
        [[nodiscard]] bool canCancelInCurrentState(bool rlv_allows_cancel, const Config& cfg) const noexcept;

        SessionId                        mNextSessionId                = 0;
        Phase                            mPhase                        = Phase::Idle;
        HoldGate                         mHoldGates                    = HoldGate::None;
        ActiveSession                    mSession{};
        std::optional<RequestPayload>    mRestartableFailed{};
        std::optional<CancelledSnapshot> mCancelledSnapshot{};
        std::optional<PendingParcelArrival>      mPendingParcel{};
        std::optional<CompletedHandoffSignature> mLastCompletedHandoff{};
        RegionInstanceId                         mEarlyMovingParcelInstance     = 0;
        RegionInstanceId                         mConsumedLoginInstance         = 0;
        RegionInstanceId                         mConsumedInitialParcelInstance = 0;
        double                           mCommittedRegionChangeStartSec = 0.0;
        std::optional<double>            mLastLocalArrivalSec{};
        std::optional<double>            mLastBridgeLocalSentSec{};
        std::optional<double>            mLastRemoteArrivalSec{};
    };
} // namespace vkstorm::teleport

#endif // VKSTORM_TELEPORT_CORE_H
