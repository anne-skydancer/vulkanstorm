// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "teleport_core.h"

#include <algorithm>
#include <utility>

namespace vkstorm::teleport
{
    namespace
    {
        [[nodiscard]] constexpr double computeWireExpirySec(const Config& cfg, int attachment_count) noexcept
        {
            const int clamped_attachments = attachment_count > 0 ? attachment_count : 0;
            return cfg.base_expiry_sec + cfg.per_attachment_expiry_sec * static_cast<double>(clamped_attachments);
        }

        [[nodiscard]] constexpr bool payloadKeepsLookAt(const RequestPayload& payload) noexcept
        {
            if (const auto* loc = std::get_if<LocationRequest>(&payload))
            {
                return loc->keep_camera_look_at;
            }
            return false;
        }

        [[nodiscard]] constexpr bool payloadDetachesCameraFocus(const RequestPayload& payload) noexcept
        {
            if (const auto* loc = std::get_if<LocationRequest>(&payload))
            {
                return loc->detach_camera_focus;
            }
            return false;
        }

        [[nodiscard]] constexpr bool payloadDisablesCancel(const RequestPayload& payload) noexcept
        {
            if (const auto* lure = std::get_if<LureRequest>(&payload))
            {
                return lure->godlike;
            }
            if (const auto* srv = std::get_if<ServerInitiatedRequest>(&payload))
            {
                return (srv->teleport_flags & kFlagDisableCancel) != 0;
            }
            return false;
        }
    } // namespace

    StartResult StateMachine::beginClientTeleport(
        RequestPayload payload,
        const RegionIdentity& current_region,
        bool is_local_target,
        HoldGate active_gates,
        bool rlv_locks_cancel,
        double now_sec,
        const Config& cfg)
    {
        if (!current_region.valid())
        {
            return StartResult{ .status = StartResult::Status::RejectedNoRegion };
        }

        if (mPhase != Phase::Idle)
        {
            return StartResult{
                .status     = StartResult::Status::RejectedBusy,
                .session_id = mSession.session_id,
                .phase      = mPhase
            };
        }

        mRestartableFailed.reset();
        mCancelledSnapshot.reset();
        mLastCompletedHandoff.reset();
        mEarlyMovingParcelInstance = 0;

        // If a previous teleport left an unconsumed parcel-arrival outfits check pending,
        // arming is handled before starting another cross-region session; keep pending parcel
        // only until the new region change supersedes it.

        const SessionId id = ++mNextSessionId;
        mSession = ActiveSession{};
        mSession.session_id                = id;
        mSession.payload                   = std::move(payload);
        mSession.source_region             = current_region;
        mSession.is_local_target           = is_local_target;
        mSession.started_at_sec            = now_sec;
        mSession.phase_entered_at_sec      = now_sec;
        mSession.cancel_disabled_by_server = payloadDisablesCancel(mSession.payload);
        mSession.effects.voice_hidden      = true;
        mSession.effects.rlv_cancel_locked = rlv_locks_cancel;

        // Same-region teleports do not hold on outfit attachment readiness.
        HoldGate effective_gates = active_gates;
        if (is_local_target)
        {
            effective_gates = effective_gates & HoldGate::MaturitySync;
        }

        if (effective_gates != HoldGate::None)
        {
            mPhase     = Phase::HeldPreSend;
            mHoldGates = effective_gates;
            mSession.status_text = hasGate(effective_gates, HoldGate::OutfitAttaching)
                ? cfg.msg_outfit_pending
                : cfg.msg_pending;
            mSession.effects.audio_faded = true;

            return StartResult{
                .status                = StartResult::Status::Accepted,
                .session_id            = id,
                .phase                 = mPhase,
                .hide_voice            = true,
                .fade_audio            = true,
                .detach_camera_focus   = payloadDetachesCameraFocus(mSession.payload),
                .send_wire_request_now = false
            };
        }

        mHoldGates = HoldGate::None;
        StartResult res = dispatchWirePhase(now_sec, cfg);
        res.detach_camera_focus = payloadDetachesCameraFocus(mSession.payload);
        return res;
    }

    StartResult StateMachine::dispatchWirePhase(double now_sec, const Config& cfg)
    {
        mSession.phase_entered_at_sec = now_sec;

        if (mSession.is_local_target)
        {
            mPhase = Phase::LocalPending;
            const bool use_bridge = cfg.lsl_bridge_available
                && std::holds_alternative<LocationRequest>(mSession.payload);
            mSession.effects.used_lsl_bridge_local = use_bridge;
            if (use_bridge)
            {
                mLastBridgeLocalSentSec = now_sec;
            }

            return StartResult{
                .status                = StartResult::Status::Accepted,
                .session_id            = mSession.session_id,
                .phase                 = mPhase,
                .hide_voice            = mSession.effects.voice_hidden,
                .fade_audio            = false,
                .prepare_common_tp     = true,
                .send_wire_request_now = true,
                .send_lsl_bridge_local = use_bridge,
                .wire_payload          = mSession.payload
            };
        }

        mPhase                            = Phase::Requesting;
        mSession.teleport_start_stamp_sec = now_sec;
        mSession.status_text              = cfg.msg_requesting;

        const bool newly_faded = !mSession.effects.audio_faded;
        mSession.effects.audio_faded = true;

        bool step_far_clip = false;
        if (cfg.far_clip_stepping_enabled && cfg.current_far_clip_m > cfg.stepped_far_clip_m)
        {
            mSession.effects.far_clip_stepped = true;
            mSession.effects.saved_far_clip_m = cfg.current_far_clip_m;
            step_far_clip                     = true;
        }

        return StartResult{
            .status                = StartResult::Status::Accepted,
            .session_id            = mSession.session_id,
            .phase                 = mPhase,
            .hide_voice            = mSession.effects.voice_hidden,
            .fade_audio            = newly_faded,
            .prepare_common_tp     = true,
            .step_far_clip         = step_far_clip,
            .stepped_far_clip_m    = cfg.stepped_far_clip_m,
            .saved_far_clip_m      = mSession.effects.saved_far_clip_m,
            .reset_mouselook_fov   = true,
            .select_next_motd      = true,
            .send_wire_request_now = true,
            .wire_payload          = mSession.payload
        };
    }

    GateUpdateResult StateMachine::updateHoldGates(
        HoldGate remaining_gates,
        bool gate_failed,
        double now_sec,
        const Config& cfg)
    {
        if (mPhase != Phase::HeldPreSend)
        {
            return {};
        }

        if (gate_failed)
        {
            return GateUpdateResult{
                .dispatched = false,
                .aborted    = finishSession(Outcome::Failed, /*send_cancel=*/false)
            };
        }

        HoldGate effective = remaining_gates;
        if (mSession.is_local_target)
        {
            effective = effective & HoldGate::MaturitySync;
        }

        const HoldGate prev_gates = mHoldGates;
        mHoldGates = effective;
        if (mHoldGates != HoldGate::None)
        {
            if (hasGate(prev_gates, HoldGate::OutfitAttaching)
                && !hasGate(mHoldGates, HoldGate::OutfitAttaching))
            {
                mSession.phase_entered_at_sec = now_sec;
            }
            mSession.status_text = hasGate(mHoldGates, HoldGate::OutfitAttaching)
                ? cfg.msg_outfit_pending
                : cfg.msg_pending;
            return {};
        }

        StartResult dispatched = dispatchWirePhase(now_sec, cfg);
        // Voice and camera focus were already handled on HeldPreSend entry; avoid duplicate actions.
        dispatched.hide_voice          = false;
        dispatched.detach_camera_focus = false;
        return GateUpdateResult{
            .dispatched = true,
            .dispatch   = std::move(dispatched)
        };
    }

    std::optional<TerminalActions> StateMachine::completeArrivalEarly()
    {
        if (mPhase != Phase::Arriving)
        {
            return std::nullopt;
        }
        return finishSession(Outcome::Arrived, /*send_cancel=*/false);
    }

    std::optional<TerminalActions> StateMachine::cancelTeleport(double now_sec)
    {
        if (mPhase == Phase::Idle || mPhase == Phase::Moving || mPhase == Phase::Arriving)
        {
            return std::nullopt;
        }

        const bool sent_on_wire = (mPhase == Phase::Requesting || mPhase == Phase::LocalPending);
        if (sent_on_wire)
        {
            mCancelledSnapshot = CancelledSnapshot{
                .session_id               = mSession.session_id,
                .payload                  = mSession.payload,
                .source_region            = mSession.source_region,
                .teleport_start_stamp_sec = mSession.teleport_start_stamp_sec > 0.0
                    ? mSession.teleport_start_stamp_sec
                    : now_sec,
                .cancelled_at_sec         = now_sec,
                .rlv_cancel_locked        = mSession.effects.rlv_cancel_locked
            };
        }

        return finishSession(Outcome::Cancelled, /*send_cancel=*/sent_on_wire);
    }

    TeleportStartActions StateMachine::onTeleportStart(
        std::uint32_t teleport_flags,
        bool /*rlv_allows_cancel*/,
        double now_sec,
        const Config& cfg)
    {
        if (mPhase == Phase::Moving || mPhase == Phase::Arriving)
        {
            return {};
        }

        // Guard against SVC-5290: out-of-order UDP TeleportStart arriving right after TeleportLocal
        // already completed the local teleport. (If a genuine inter-region server TP follows, its
        // TeleportFinish message transitions Idle -> Moving unconditionally.)
        if (mPhase == Phase::Idle
            && mLastLocalArrivalSec.has_value()
            && (now_sec - *mLastLocalArrivalSec) < cfg.svc5290_guard_sec)
        {
            return {};
        }

        TeleportStartActions actions{};
        actions.accepted = true;
        mLastCompletedHandoff.reset();

        if (mPhase == Phase::Idle)
        {
            // Server-initiated teleport: note that mRestartableFailed (if any) stays separate
            // and never blocks server teleports!
            const SessionId id = ++mNextSessionId;
            mSession = ActiveSession{};
            mSession.session_id                = id;
            mSession.payload                   = ServerInitiatedRequest{ teleport_flags };
            mSession.started_at_sec            = now_sec;
            mSession.teleport_start_stamp_sec  = now_sec;
            mSession.phase_entered_at_sec      = now_sec;
            mSession.teleport_flags            = teleport_flags;
            mSession.cancel_disabled_by_server = (teleport_flags & kFlagDisableCancel) != 0;
            mSession.status_text               = cfg.msg_requesting;
            mSession.effects.audio_faded       = true;
            mSession.effects.started_signal_emitted = true;

            mPhase     = Phase::Requesting;
            mHoldGates = HoldGate::None;

            actions.emit_started_signal     = true;
            actions.notify_server_tp_outfit = true;
            actions.fade_audio              = true;
            actions.play_teleport_out_sound = true;
            return actions;
        }

        // Existing client-initiated session (HeldPreSend, LocalPending, or Requesting).
        // If a server-initiated TeleportStart arrives while HeldPreSend, or if the simulator promoted
        // a LocalPending teleport to a full TeleportStart, upgrade it cleanly to Requesting.
        if (mPhase == Phase::HeldPreSend)
        {
            mPhase                            = Phase::Requesting;
            mHoldGates                        = HoldGate::None;
            mSession.payload                  = ServerInitiatedRequest{ teleport_flags };
            mSession.is_local_target          = false;
            mSession.teleport_start_stamp_sec = now_sec;
            mSession.phase_entered_at_sec     = now_sec;
            mSession.status_text              = cfg.msg_requesting;
            actions.notify_server_tp_outfit   = true;
            if (!mSession.effects.audio_faded)
            {
                mSession.effects.audio_faded = true;
                actions.fade_audio           = true;
            }
        }
        else if (mPhase == Phase::LocalPending)
        {
            // Simulators emit TeleportStart around in-region teleports (SVC-5290) right before
            // TeleportLocal. Stay in LocalPending so local teleports never flash the fullscreen
            // black cover or pause 3D rendering; if the simulator actually redirects cross-region,
            // onTeleportFinish promotes LocalPending -> Moving.
            if (mSession.teleport_start_stamp_sec <= 0.0)
            {
                mSession.teleport_start_stamp_sec = now_sec;
            }
        }

        mSession.teleport_flags = teleport_flags;
        mSession.cancel_disabled_by_server =
            mSession.cancel_disabled_by_server || ((teleport_flags & kFlagDisableCancel) != 0);

        if (!mSession.effects.started_signal_emitted)
        {
            mSession.effects.started_signal_emitted = true;
            actions.emit_started_signal             = true;
        }

        return actions;
    }

    void StateMachine::onTeleportProgress(
        std::uint32_t teleport_flags,
        std::string_view resolved_message,
        bool /*rlv_allows_cancel*/,
        const Config& /*cfg*/)
    {
        if (mPhase == Phase::Idle || mPhase == Phase::Arriving)
        {
            return;
        }

        mSession.teleport_flags = teleport_flags;
        mSession.cancel_disabled_by_server =
            mSession.cancel_disabled_by_server || ((teleport_flags & kFlagDisableCancel) != 0);

        if (!resolved_message.empty())
        {
            mSession.status_text.assign(resolved_message);
        }
    }

    bool StateMachine::revalidateTargetRegion(const RegionIdentity& replacement) noexcept
    {
        if (mPhase != Phase::Moving || !replacement.valid())
        {
            return false;
        }
        if (replacement.handle != mSession.target_region.handle
            || replacement.host != mSession.target_region.host)
        {
            return false;
        }
        if (replacement.instance_id != mSession.target_region.instance_id)
        {
            mEarlyMovingParcelInstance = 0;
        }
        mSession.target_region = replacement;
        return true;
    }

    FinishActions StateMachine::onTeleportFinish(
        const FinishEvent& ev,
        double now_sec,
        const Config& cfg)
    {
        if (!ev.agent_id_matches || !ev.target_region.valid())
        {
            return {};
        }

        const bool same_active_target =
            (ev.target_region.instance_id == mSession.target_region.instance_id)
            && (ev.target_region.handle == mSession.target_region.handle)
            && (ev.target_region.host == mSession.target_region.host);

        // Once arrival at target_region has already been committed (Phase::Arriving),
        // reject late/retransmitted TeleportFinish duplicates for that same target so the
        // session never regresses backwards into Phase::Moving.
        if (mPhase == Phase::Arriving && same_active_target)
        {
            return {};
        }

        FinishActions actions{};
        actions.accepted = true;

        // Idempotent duplicate TeleportFinish while already Moving to the exact same target:
        // preserve source-disabled liveness, phase deadline, flight intent, and handshake retry state.
        if (mPhase == Phase::Moving && same_active_target)
        {
            mSession.source_disabled_in_moving =
                mSession.source_disabled_in_moving || !ev.current_region.valid();
            mSession.location_id        = ev.location_id;
            mSession.teleport_flags     = ev.teleport_flags;
            actions.is_duplicate_update = true;
            actions.set_flying          = ((ev.teleport_flags & kFlagIsFlying) != 0) || cfg.fly_after_teleport;
            if (mSession.seed_capability.empty() && !ev.seed_capability.empty())
            {
                mSession.seed_capability      = ev.seed_capability;
                actions.apply_seed_capability = true;
                actions.target_host           = ev.target_region.host;
                actions.seed_capability       = ev.seed_capability;
            }
            return actions;
        }

        bool carry_source_disabled = !ev.current_region.valid();

        if (mPhase == Phase::Idle)
        {
            const bool can_restore_cancelled = mCancelledSnapshot.has_value()
                && (now_sec - mCancelledSnapshot->cancelled_at_sec) <= cfg.cancelled_reconcile_sec;

            if (!can_restore_cancelled && mLastCompletedHandoff.has_value())
            {
                const auto& last = *mLastCompletedHandoff;
                const bool within_window =
                    (now_sec >= last.finished_at_sec)
                    && ((now_sec - last.arrived_at_sec) <= cfg.duplicate_finish_window_sec);
                const bool matches_last_handoff =
                    (ev.target_region.instance_id == last.target_region.instance_id)
                    && (ev.target_region.handle == last.target_region.handle)
                    && (ev.target_region.host == last.target_region.host)
                    && (ev.location_id == last.location_id)
                    && (ev.teleport_flags == last.teleport_flags)
                    && (ev.seed_capability == last.seed_capability);
                if (within_window && matches_last_handoff)
                {
                    return {};
                }
            }

            mSession = ActiveSession{};
            if (can_restore_cancelled)
            {
                mSession.session_id                = mCancelledSnapshot->session_id;
                mSession.payload                   = std::move(mCancelledSnapshot->payload);
                mSession.source_region             = mCancelledSnapshot->source_region.valid()
                    ? mCancelledSnapshot->source_region
                    : ev.current_region;
                mSession.started_at_sec            = mCancelledSnapshot->teleport_start_stamp_sec;
                mSession.teleport_start_stamp_sec  = mCancelledSnapshot->teleport_start_stamp_sec;
                mSession.effects.rlv_cancel_locked = mCancelledSnapshot->rlv_cancel_locked;
                mCancelledSnapshot.reset();
                actions.restored_cancelled_request = true;
            }
            else
            {
                mSession.session_id               = ++mNextSessionId;
                mSession.payload                  = ServerInitiatedRequest{ ev.teleport_flags };
                mSession.source_region            = ev.current_region;
                mSession.started_at_sec           = now_sec;
                mSession.teleport_start_stamp_sec = now_sec;
                actions.synthesized_unsolicited_start = true;
            }

            mSession.effects.voice_hidden           = true;
            mSession.effects.audio_faded            = true;
            mSession.effects.started_signal_emitted = true;
            actions.hide_voice                      = true;
            actions.fade_audio                      = true;
            actions.emit_started_signal             = true;

            if (cfg.far_clip_stepping_enabled && cfg.current_far_clip_m > cfg.stepped_far_clip_m)
            {
                mSession.effects.far_clip_stepped = true;
                mSession.effects.saved_far_clip_m = cfg.current_far_clip_m;
                actions.step_far_clip             = true;
                actions.stepped_far_clip_m        = cfg.stepped_far_clip_m;
                actions.saved_far_clip_m          = cfg.current_far_clip_m;
            }
        }
        else
        {
            carry_source_disabled = carry_source_disabled || mSession.source_disabled_in_moving;
            if (mPhase == Phase::Arriving)
            {
                // Server redirect during post-arrival delay: current region is the region we arrived into.
                mSession.source_region = ev.current_region.valid() ? ev.current_region : mSession.target_region;
                carry_source_disabled  = !ev.current_region.valid();
            }
            else if (!mSession.source_region.valid())
            {
                mSession.source_region = ev.current_region;
            }
            if (mSession.teleport_start_stamp_sec <= 0.0)
            {
                mSession.teleport_start_stamp_sec = now_sec;
            }
            if (!mSession.effects.audio_faded)
            {
                mSession.effects.audio_faded = true;
                actions.fade_audio           = true;
            }
            if (!mSession.effects.started_signal_emitted)
            {
                mSession.effects.started_signal_emitted = true;
                actions.emit_started_signal             = true;
            }
            if (!mSession.effects.far_clip_stepped
                && cfg.far_clip_stepping_enabled
                && cfg.current_far_clip_m > cfg.stepped_far_clip_m)
            {
                mSession.effects.far_clip_stepped = true;
                mSession.effects.saved_far_clip_m = cfg.current_far_clip_m;
                actions.step_far_clip             = true;
                actions.stepped_far_clip_m        = cfg.stepped_far_clip_m;
                actions.saved_far_clip_m          = cfg.current_far_clip_m;
            }
        }

        mHoldGates                          = HoldGate::None;
        mPhase                              = Phase::Moving;
        mEarlyMovingParcelInstance          = 0;
        mSession.is_local_target            = false;
        mSession.target_region              = ev.target_region;
        mSession.location_id                = ev.location_id;
        mSession.teleport_flags             = ev.teleport_flags;
        mSession.seed_capability            = ev.seed_capability;
        mSession.phase_entered_at_sec       = now_sec;
        mSession.finish_received_at_sec     = now_sec;
        mSession.last_handshake_sent_at_sec = now_sec;
        mSession.handshake_retries          = 0;
        mSession.cancel_disabled_by_server  = true;
        mSession.source_disabled_in_moving  = carry_source_disabled;
        mSession.status_text                = cfg.msg_contacting;

        actions.save_back_slurl              = true;
        actions.set_home_to_target           = (ev.teleport_flags & kFlagSetHomeToTarget) != 0;
        actions.enable_circuit               = ev.target_region.host.valid();
        actions.send_use_circuit_code        = ev.target_region.host.valid();
        actions.send_complete_agent_movement = ev.target_region.host.valid();
        actions.apply_seed_capability        = !ev.seed_capability.empty();
        actions.set_flying                   = ((ev.teleport_flags & kFlagIsFlying) != 0) || cfg.fly_after_teleport;
        actions.target_host                  = ev.target_region.host;
        actions.seed_capability              = ev.seed_capability;
        return actions;
    }

    MovementActions StateMachine::onAgentMovementComplete(
        const MovementCompleteEvent& ev,
        double now_sec,
        const Config& cfg)
    {
        // Pre-validate agent and session BEFORE touching any global shift/login/region flags.
        if (!ev.agent_id_matches || !ev.session_id_matches)
        {
            return MovementActions{ .kind = MovementActions::Kind::IgnoreInvalidIdentity };
        }

        if (!ev.target_region.valid())
        {
            std::optional<TerminalActions> term;
            if (mPhase != Phase::Idle)
            {
                term = finishSession(Outcome::Disconnected, /*send_cancel=*/false, /*force_disconnect=*/true, "SentToInvalidRegion", /*current_region_live=*/false);
            }
            return MovementActions{
                .kind                  = MovementActions::Kind::DisconnectInvalidTarget,
                .disconnect_reason_key = "SentToInvalidRegion",
                .terminal              = std::move(term)
            };
        }

        if (!ev.current_region.valid())
        {
            std::optional<TerminalActions> term;
            if (mPhase != Phase::Idle)
            {
                term = finishSession(Outcome::Disconnected, /*send_cancel=*/false, /*force_disconnect=*/true, "YouHaveBeenDisconnected", /*current_region_live=*/false);
            }
            return MovementActions{
                .kind                  = MovementActions::Kind::DisconnectNoCurrentRegion,
                .disconnect_reason_key = "YouHaveBeenDisconnected",
                .terminal              = std::move(term)
            };
        }

        if (ev.sender_host.valid()
            && (!ev.sender_circuit_alive || ev.sender_host != ev.target_region.host))
        {
            return MovementActions{ .kind = MovementActions::Kind::IgnoreInvalidIdentity };
        }

        const bool origin_shifted = (ev.origin_delta != Vec3d{});
        const bool matches_moving_tp = (mPhase == Phase::Moving)
            && (mSession.target_region.handle == ev.target_region.handle)
            && (mSession.target_region.instance_id == ev.target_region.instance_id)
            && (mSession.target_region.host == ev.target_region.host);

        if (!matches_moving_tp)
        {
            // While Moving, reject any mismatched handle, unvalidated replacement instance, or wrong host.
            if (mPhase == Phase::Moving)
            {
                return MovementActions{ .kind = MovementActions::Kind::IgnoreInvalidIdentity };
            }

            // Consume arrival once: reject duplicate AgentMovementComplete for an already-arrived region.
            if (mPhase == Phase::Arriving
                && ev.target_region.instance_id == mSession.target_region.instance_id)
            {
                return MovementActions{ .kind = MovementActions::Kind::IgnoreInvalidIdentity };
            }

            std::optional<TerminalActions> crossing_terminal;
            if (ev.is_initial_login)
            {
                if (mConsumedLoginInstance != 0
                    && mConsumedLoginInstance == ev.target_region.instance_id)
                {
                    return MovementActions{ .kind = MovementActions::Kind::IgnoreInvalidIdentity };
                }
                mConsumedLoginInstance = ev.target_region.instance_id;
                if (mConsumedInitialParcelInstance != ev.target_region.instance_id)
                {
                    const Vec3d login_landing_pos = ev.landing_pos_global.has_value()
                        ? *ev.landing_pos_global
                        : Vec3d{
                            ev.target_region.origin_global.x + static_cast<double>(ev.agent_pos_local.x),
                            ev.target_region.origin_global.y + static_cast<double>(ev.agent_pos_local.y),
                            ev.target_region.origin_global.z + static_cast<double>(ev.agent_pos_local.z)
                        };
                    mPendingParcel = PendingParcelArrival{
                        .region_instance     = ev.target_region.instance_id,
                        .region_changed      = true,
                        .emit_chat_separator = false,
                        .is_initial_login    = true,
                        .is_local            = false,
                        .landing_pos_global  = login_landing_pos,
                        .armed_at_sec        = now_sec
                    };
                }
            }
            else
            {
                // Outside initial login and active Moving handoff, only an actual region-instance
                // change is a continuous crossing; duplicate arrivals to the current region are ignored.
                if (ev.target_region.instance_id == ev.current_region.instance_id)
                {
                    return MovementActions{ .kind = MovementActions::Kind::IgnoreInvalidIdentity };
                }
                if (mPhase == Phase::Arriving)
                {
                    crossing_terminal = finishSession(Outcome::Arrived, /*send_cancel=*/false);
                }
                mLastCompletedHandoff.reset();
            }

            return MovementActions{
                .kind                       = MovementActions::Kind::CommitLoginOrCrossing,
                .is_teleport_arrival        = false,
                .send_reliable_agent_update = true,
                .committed_region_change_sec = mCommittedRegionChangeStartSec,
                .view_cut                   = WorldViewCut{
                    .origin_delta   = ev.origin_delta,
                    .origin_shifted = origin_shifted,
                    .camera_cut     = ev.is_initial_login,
                    .region_changed = ev.is_initial_login
                },
                .terminal                   = std::move(crossing_terminal)
            };
        }

        // Valid teleport arrival for the active Moving session!
        const RegionIdentity departing = mSession.source_region.valid()
            ? mSession.source_region
            : ev.current_region;
        const bool region_changed = (departing.instance_id != ev.target_region.instance_id)
            || (departing.handle != ev.target_region.handle);

        if (region_changed && mSession.teleport_start_stamp_sec > mCommittedRegionChangeStartSec)
        {
            mCommittedRegionChangeStartSec          = mSession.teleport_start_stamp_sec;
            mSession.effects.region_change_committed = true;
        }
        else if (region_changed)
        {
            mSession.effects.region_change_committed = true;
        }

        mSession.target_region             = ev.target_region;
        mSession.source_disabled_in_moving = false;
        mSession.phase_entered_at_sec      = now_sec;
        mSession.arrival_rendered_frames   = 0;
        mSession.status_text               = cfg.msg_arriving;
        mPhase                             = Phase::Arriving;
        mLastRemoteArrivalSec              = now_sec;
        mLastCompletedHandoff              = CompletedHandoffSignature{
            .target_region   = ev.target_region,
            .location_id     = mSession.location_id,
            .teleport_flags  = mSession.teleport_flags,
            .seed_capability = mSession.seed_capability,
            .finished_at_sec = mSession.finish_received_at_sec > 0.0
                ? mSession.finish_received_at_sec
                : now_sec,
            .arrived_at_sec  = now_sec
        };

        const bool keep_look_at = payloadKeepsLookAt(mSession.payload);
        bool fire_parcel_now    = false;

        if (mEarlyMovingParcelInstance != 0 && mEarlyMovingParcelInstance == ev.target_region.instance_id)
        {
            // Destination ParcelProperties beat AgentMovementComplete: reconcile immediately once!
            fire_parcel_now            = true;
            mEarlyMovingParcelInstance = 0;
            mPendingParcel.reset();
        }
        else
        {
            const Vec3d remote_landing_pos = ev.landing_pos_global.has_value()
                ? *ev.landing_pos_global
                : Vec3d{
                    ev.target_region.origin_global.x + static_cast<double>(ev.agent_pos_local.x),
                    ev.target_region.origin_global.y + static_cast<double>(ev.agent_pos_local.y),
                    ev.target_region.origin_global.z + static_cast<double>(ev.agent_pos_local.z)
                };
            mPendingParcel = PendingParcelArrival{
                .region_instance     = ev.target_region.instance_id,
                .region_changed      = region_changed,
                .emit_chat_separator = true,
                .is_initial_login    = false,
                .is_local            = false,
                .landing_pos_global  = remote_landing_pos,
                .armed_at_sec        = now_sec
            };
        }

        return MovementActions{
            .kind                          = MovementActions::Kind::CommitTeleportArrival,
            .is_teleport_arrival           = true,
            .keep_camera_look_at           = keep_look_at,
            .reset_camera_behind_avatar    = !keep_look_at,
            .send_reliable_agent_update    = true,
            .reset_texture_stats           = true,
            .arm_kill_object_delay         = true,
            .fire_parcel_arrival_now       = fire_parcel_now,
            .parcel_arrival_region_changed = region_changed,
            .committed_region_change_sec   = mCommittedRegionChangeStartSec,
            .view_cut                      = WorldViewCut{
                .origin_delta   = ev.origin_delta,
                .origin_shifted = origin_shifted,
                .camera_cut     = true,
                .region_changed = region_changed
            }
        };
    }

    LocalTeleportActions StateMachine::onTeleportLocal(
        const LocalTeleportEvent& ev,
        double now_sec,
        const Config& cfg)
    {
        if (!ev.agent_id_matches || !ev.current_region_live || !ev.sender_matches_current_region)
        {
            return {};
        }

        // Phase::Moving exclusively awaits remote AgentMovementComplete on target_region;
        // reject late TeleportLocal packets from a departing or disabled source region.
        if (mPhase == Phase::Moving)
        {
            return {};
        }

        // During Phase::Arriving, only accept a local teleport on the committed destination region.
        if (mPhase == Phase::Arriving
            && (ev.current_region_instance == 0
                || ev.current_region_instance != mSession.target_region.instance_id))
        {
            return {};
        }

        const bool keep_look_at = (mPhase != Phase::Idle) && payloadKeepsLookAt(mSession.payload);
        mLastLocalArrivalSec    = now_sec;
        mLastCompletedHandoff.reset();

        std::optional<TerminalActions> terminal;
        if (mPhase != Phase::Idle)
        {
            terminal = finishSession(Outcome::ArrivedLocal, /*send_cancel=*/false);
        }

        bool fire_parcel_now = false;
        if (ev.same_parcel)
        {
            fire_parcel_now = true;
            mPendingParcel.reset();
        }
        else if (ev.current_region_instance != 0)
        {
            mPendingParcel = PendingParcelArrival{
                .region_instance     = ev.current_region_instance,
                .region_changed      = false,
                .emit_chat_separator = false,
                .is_initial_login    = false,
                .is_local            = true,
                .landing_pos_global  = ev.landing_pos_global,
                .armed_at_sec        = now_sec
            };
        }

        return LocalTeleportActions{
            .accepted                   = true,
            .set_flying                 = ((ev.teleport_flags & kFlagIsFlying) != 0) || cfg.fly_after_teleport,
            .keep_camera_look_at        = keep_look_at,
            .reset_camera_behind_avatar = !keep_look_at && cfg.reset_camera_on_tp,
            .send_reliable_agent_update = true,
            .fire_parcel_arrival_now    = fire_parcel_now,
            .view_cut                   = WorldViewCut{
                .origin_delta   = Vec3d{},
                .origin_shifted = false,
                .camera_cut     = true,
                .region_changed = false
            },
            .terminal                   = std::move(terminal)
        };
    }

    FailedActions StateMachine::onTeleportFailed(
        const FailedEvent& ev,
        double now_sec)
    {
        if (!ev.agent_id_matches)
        {
            return {};
        }

        // Once destination arrival has committed (Phase::Arriving) and the destination region is live,
        // ignore stale out-of-order TeleportFailed packets from the departed source handoff.
        if (mPhase == Phase::Arriving && ev.current_region_live)
        {
            return {};
        }

        // Suppress expected simulator "Could not teleport closer to destination" notices
        // generated when FSLSLBridge assisted a local teleport.
        const bool bridge_recent = mLastBridgeLocalSentSec.has_value()
            && (now_sec - *mLastBridgeLocalSentSec) <= 5.0;
        const bool used_bridge = (mPhase != Phase::Idle && mSession.effects.used_lsl_bridge_local)
            || bridge_recent;
        const bool is_bridge_closer_msg =
            (ev.raw_message_id == "Could not teleport closer to destination");

        if (mPhase == Phase::Idle && used_bridge && is_bridge_closer_msg)
        {
            return FailedActions{
                .accepted              = true,
                .show_error_modal      = false,
                .suppressed_bridge_msg = true
            };
        }

        // Save restartable payload in its own field (NEVER keeping active Phase in a failed state),
        // and explicitly clear any earlier retry payload when a non-restartable or unsolicited failure arrives.
        if (mPhase != Phase::Idle)
        {
            if (canRestartAfterFailure(mSession.payload))
            {
                mRestartableFailed = mSession.payload;
            }
            else
            {
                mRestartableFailed.reset();
            }
        }
        else
        {
            mRestartableFailed.reset();
        }

        std::optional<TerminalActions> terminal;
        if (mPhase != Phase::Idle)
        {
            terminal = finishSession(
                Outcome::Failed,
                /*send_cancel=*/false,
                /*force_disconnect=*/!ev.current_region_live,
                !ev.current_region_live ? "YouHaveBeenDisconnected" : std::string_view{},
                ev.current_region_live);
        }
        else
        {
            // Unsolicited TeleportFailed while Idle clears any stale pending parcel latch,
            // notifies failure listeners (matching 7.2.5 for server-rejected llTeleportAgent),
            // and never leaves an Idle session attached to a dead region.
            mPendingParcel.reset();
            if (!ev.current_region_live)
            {
                terminal = TerminalActions{
                    .session_id            = 0,
                    .outcome               = Outcome::Disconnected,
                    .force_disconnect      = true,
                    .disconnect_reason_key = "YouHaveBeenDisconnected"
                };
            }
            else
            {
                terminal = TerminalActions{
                    .session_id                  = 0,
                    .outcome                     = Outcome::Failed,
                    .emit_teleport_failed_signal = true
                };
            }
        }

        const bool suppress_modal = ev.handled_access_blocked || (used_bridge && is_bridge_closer_msg);
        return FailedActions{
            .accepted              = true,
            .show_error_modal      = !suppress_modal,
            .suppressed_bridge_msg = used_bridge && is_bridge_closer_msg,
            .modal_reason          = ev.resolved_reason,
            .terminal              = std::move(terminal)
        };
    }

    ParcelArrivalActions StateMachine::onParcelProperties(
        RegionInstanceId parcel_region_instance,
        double /*now_sec*/)
    {
        if (parcel_region_instance == 0)
        {
            return {};
        }

        // Case 1: Destination ParcelProperties arrived during Moving BEFORE AgentMovementComplete.
        // Remember it so onAgentMovementComplete fires parcel consumers immediately upon region switch.
        if (mPhase == Phase::Moving
            && mSession.target_region.instance_id != 0
            && parcel_region_instance == mSession.target_region.instance_id)
        {
            mEarlyMovingParcelInstance = parcel_region_instance;
            return {};
        }

        // Reject any ParcelProperties while a cross-region teleport is in HeldPreSend/Requesting/Moving
        // (prevents a late login/source parcel update from consuming a subsequent teleport's arrival!).
        if (mPhase == Phase::HeldPreSend || mPhase == Phase::Requesting || mPhase == Phase::Moving)
        {
            return {};
        }

        // Case 2: Match against the committed arrival region instance (rejects stale source parcels!).
        if (mPendingParcel.has_value() && mPendingParcel->region_instance == parcel_region_instance)
        {
            const PendingParcelArrival matched = *mPendingParcel;
            mPendingParcel.reset();
            if (matched.is_initial_login)
            {
                mConsumedInitialParcelInstance = parcel_region_instance;
            }
            return ParcelArrivalActions{
                .fire_parcel_consumers  = true,
                .notify_outfit_finished = true,
                .region_changed         = matched.region_changed,
                .emit_chat_separator    = matched.emit_chat_separator,
                .is_local               = matched.is_local,
                .landing_pos_global     = matched.landing_pos_global
            };
        }

        return {};
    }

    DisableRegionActions StateMachine::onRegionDisabled(
        RegionInstanceId disabled_instance,
        RegionInstanceId current_agent_region_instance,
        double /*now_sec*/)
    {
        if (disabled_instance == 0)
        {
            return {};
        }

        if (mPhase == Phase::Moving)
        {
            const bool is_source = (disabled_instance == mSession.source_region.instance_id);
            const bool is_target = (disabled_instance == mSession.target_region.instance_id);

            if (is_source && !is_target)
            {
                mSession.source_disabled_in_moving = true;
                return DisableRegionActions{ .kind = DisableRegionActions::Kind::RetireDepartingSource };
            }

            if (is_target)
            {
                if (mSession.source_disabled_in_moving || is_source)
                {
                    return DisableRegionActions{
                        .kind     = DisableRegionActions::Kind::ForceDisconnect,
                        .terminal = finishSession(
                            Outcome::Disconnected,
                            /*send_cancel=*/false,
                            /*force_disconnect=*/true,
                            "YouHaveBeenDisconnected")
                    };
                }

                return DisableRegionActions{
                    .kind     = DisableRegionActions::Kind::FailTargetToLiveSource,
                    .terminal = finishSession(Outcome::Failed, /*send_cancel=*/false)
                };
            }
        }

        if (disabled_instance == current_agent_region_instance)
        {
            std::optional<TerminalActions> term;
            if (mPhase != Phase::Idle)
            {
                term = finishSession(
                    Outcome::Disconnected,
                    /*send_cancel=*/false,
                    /*force_disconnect=*/true,
                    "YouHaveBeenDisconnected");
            }
            return DisableRegionActions{
                .kind     = DisableRegionActions::Kind::ForceDisconnect,
                .terminal = std::move(term)
            };
        }

        return DisableRegionActions{ .kind = DisableRegionActions::Kind::RetireRegion };
    }

    void StateMachine::noteDestinationFrameRendered() noexcept
    {
        if (mPhase == Phase::Arriving)
        {
            ++mSession.arrival_rendered_frames;
        }
    }

    void StateMachine::armInitialLoginParcel(RegionInstanceId login_region_instance, double now_sec) noexcept
    {
        if (login_region_instance == 0
            || mPhase != Phase::Idle
            || mConsumedInitialParcelInstance == login_region_instance)
        {
            return;
        }
        if (!mPendingParcel.has_value())
        {
            mPendingParcel = PendingParcelArrival{
                .region_instance     = login_region_instance,
                .region_changed      = true,
                .emit_chat_separator = false,
                .is_initial_login    = true,
                .armed_at_sec        = now_sec
            };
        }
    }

    void StateMachine::reset() noexcept
    {
        mPhase                         = Phase::Idle;
        mHoldGates                     = HoldGate::None;
        mSession                       = ActiveSession{};
        mRestartableFailed.reset();
        mCancelledSnapshot.reset();
        mPendingParcel.reset();
        mLastCompletedHandoff.reset();
        mEarlyMovingParcelInstance     = 0;
        mConsumedLoginInstance         = 0;
        mConsumedInitialParcelInstance = 0;
        mCommittedRegionChangeStartSec = 0.0;
        mLastLocalArrivalSec.reset();
        mLastBridgeLocalSentSec.reset();
        mLastRemoteArrivalSec.reset();
    }

    bool StateMachine::tickIdlePendingParcel(double now_sec, double parcel_grace_sec) noexcept
    {
        if (mPhase != Phase::Idle || !mPendingParcel.has_value())
        {
            return false;
        }
        if ((now_sec - mPendingParcel->armed_at_sec) < parcel_grace_sec)
        {
            return false;
        }
        const PendingParcelArrival expired = *mPendingParcel;
        mPendingParcel.reset();
        if (expired.is_initial_login)
        {
            mConsumedInitialParcelInstance = expired.region_instance;
        }
        return expired.region_changed;
    }

    TickActions StateMachine::tick(
        double now_sec,
        int attachment_count,
        bool window_minimized,
        const Config& cfg)
    {
        TickActions out{};

        // Guard pending post-arrival parcel check: if ParcelProperties never arrived within
        // parcel_grace_sec after arrival completed to Idle, arm the outfit check so attachments
        // are never left unchecked.
        if (mPhase == Phase::Idle && mPendingParcel.has_value())
        {
            out.arm_skipped_outfit_check = tickIdlePendingParcel(now_sec, cfg.parcel_grace_sec);
            return out;
        }

        const double phase_elapsed = now_sec - mSession.phase_entered_at_sec;

        switch (mPhase)
        {
            case Phase::Idle:
                break;

            case Phase::HeldPreSend:
            {
                // Outfit attachment gate manages its own user prompt (LLOutfitCheck::GATE_LIMIT);
                // only enforce the safety deadline when waiting solely on server maturity sync.
                if (hasGate(mHoldGates, HoldGate::MaturitySync)
                    && !hasGate(mHoldGates, HoldGate::OutfitAttaching)
                    && phase_elapsed > cfg.hold_maturity_timeout_sec)
                {
                    out.terminal = finishSession(Outcome::TimedOut, /*send_cancel=*/false);
                }
                break;
            }

            case Phase::LocalPending:
            {
                if (phase_elapsed > cfg.local_timeout_sec)
                {
                    // Return quietly to Idle without sending a spurious TeleportCancel or failure
                    // signal (covers FSLSLBridge local moves and dropped local UDP responses).
                    out.terminal = finishSession(
                        Outcome::TimedOut,
                        /*send_cancel=*/false,
                        /*force_disconnect=*/false,
                        /*disconnect_key=*/{},
                        /*current_region_live=*/true,
                        /*suppress_failed_signal=*/true);
                }
                break;
            }

            case Phase::Requesting:
            {
                if (phase_elapsed > computeWireExpirySec(cfg, attachment_count))
                {
                    out.terminal = finishSession(Outcome::TimedOut, /*send_cancel=*/true);
                }
                break;
            }

            case Phase::Moving:
            {
                if (phase_elapsed > computeWireExpirySec(cfg, attachment_count))
                {
                    if (mSession.source_disabled_in_moving)
                    {
                        out.terminal = finishSession(
                            Outcome::Disconnected,
                            /*send_cancel=*/false,
                            /*force_disconnect=*/true,
                            "YouHaveBeenDisconnected");
                    }
                    else
                    {
                        out.terminal = finishSession(Outcome::TimedOut, /*send_cancel=*/false);
                    }
                    break;
                }

                if (cfg.handoff_retry_interval_sec > 0.0
                    && mSession.handshake_retries < cfg.max_handoff_retries
                    && mSession.target_region.host.valid()
                    && (now_sec - mSession.last_handshake_sent_at_sec) >= cfg.handoff_retry_interval_sec)
                {
                    ++mSession.handshake_retries;
                    mSession.last_handshake_sent_at_sec = now_sec;
                    out.retry_destination_handshake     = true;
                    out.retry_host                      = mSession.target_region.host;
                    out.retry_number                    = mSession.handshake_retries;
                }
                break;
            }

            case Phase::Arriving:
            {
                const double target_delay = std::max(0.0, cfg.arrival_delay_sec);
                if (phase_elapsed >= target_delay)
                {
                    // Prepare at least one destination image before lifting an opaque cover when visible,
                    // bounded by a +0.25 s ceiling so stalled/headless rendering never blocks completion.
                    const bool frame_ready = window_minimized
                        || cfg.disable_teleport_screens
                        || (mSession.arrival_rendered_frames >= 1)
                        || (phase_elapsed >= target_delay + 0.25);
                    if (frame_ready)
                    {
                        out.terminal = finishSession(Outcome::Arrived, /*send_cancel=*/false);
                    }
                }
                break;
            }
        }

        return out;
    }

    UiSnapshot StateMachine::uiSnapshot(
        double now_sec,
        int attachment_count,
        bool rlv_allows_cancel,
        const Config& cfg) const
    {
        if (mPhase == Phase::Idle || mPhase == Phase::LocalPending)
        {
            return UiSnapshot{
                .session_id = mPhase == Phase::Idle ? 0 : mSession.session_id,
                .phase      = mPhase,
                .active     = (mPhase != Phase::Idle)
            };
        }

        const bool fullscreen = !cfg.disable_teleport_screens;
        const bool mini       = cfg.disable_teleport_screens;
        const double elapsed  = std::max(0.0, now_sec - mSession.phase_entered_at_sec);
        const double expiry   = std::max(0.001, computeWireExpirySec(cfg, attachment_count));

        float pct = 0.0f;
        switch (mPhase)
        {
            case Phase::HeldPreSend:
                pct = 0.0f;
                break;
            case Phase::Requesting:
                pct = std::min(static_cast<float>((elapsed / expiry) * 100.0), 37.5f);
                break;
            case Phase::Moving:
                pct = std::min(37.5f + static_cast<float>((elapsed / expiry) * 37.5), 75.0f);
                break;
            case Phase::Arriving:
            {
                const double delay = cfg.arrival_delay_sec > 0.001 ? cfg.arrival_delay_sec : 0.001;
                const float frac   = std::clamp(static_cast<float>(elapsed / delay), 0.0f, 1.0f);
                pct                = 75.0f + frac * 25.0f;
                break;
            }
            case Phase::Idle:
            case Phase::LocalPending:
                break;
        }

        // Suppress heavy 3D world passes only while under an opaque fullscreen cover AND before Arriving.
        // During Arriving, the destination scene renders behind the cover so a clean image is ready before reveal.
        const bool suppress_3d = fullscreen
            && (mPhase == Phase::HeldPreSend || mPhase == Phase::Requesting || mPhase == Phase::Moving);

        return UiSnapshot{
            .session_id               = mSession.session_id,
            .phase                    = mPhase,
            .active                   = true,
            .show_fullscreen          = fullscreen,
            .show_mini                = mini,
            .blocks_world_input       = true,
            .suppress_world_3d_render = suppress_3d,
            .fades_audio              = mSession.effects.audio_faded,
            .cancel_visible           = canCancelInCurrentState(rlv_allows_cancel, cfg),
            .percent                  = pct,
            .status_text              = mSession.status_text
        };
    }

    bool StateMachine::keepsCameraLookAt() const noexcept
    {
        return mPhase != Phase::Idle && payloadKeepsLookAt(mSession.payload);
    }

    bool StateMachine::isWithinPostArrivalKillGuard(double now_sec, double guard_window_sec) const noexcept
    {
        if (mPhase != Phase::Idle)
        {
            return true;
        }
        if (!mLastRemoteArrivalSec.has_value() || guard_window_sec <= 0.0)
        {
            return false;
        }
        return (now_sec - *mLastRemoteArrivalSec) <= guard_window_sec;
    }

    bool StateMachine::canCancelInCurrentState(bool rlv_allows_cancel, const Config& cfg) const noexcept
    {
        if (mPhase != Phase::HeldPreSend && mPhase != Phase::Requesting && mPhase != Phase::LocalPending)
        {
            return false;
        }
        if (!rlv_allows_cancel || mSession.effects.rlv_cancel_locked)
        {
            return false;
        }
        if (cfg.always_show_cancel)
        {
            return true;
        }
        return !mSession.cancel_disabled_by_server;
    }

    TerminalActions StateMachine::finishSession(
        Outcome outcome,
        bool send_cancel,
        bool force_disconnect,
        std::string_view disconnect_key,
        bool current_region_live,
        bool suppress_failed_signal)
    {
        const SessionEffects fx = mSession.effects;
        const SessionId      id = mSession.session_id;
        const bool is_abort = (outcome == Outcome::Failed
                            || outcome == Outcome::Cancelled
                            || outcome == Outcome::TimedOut
                            || outcome == Outcome::Disconnected);

        // No aborted session may return to Idle while the current/source agent region is already dead.
        if (is_abort && (mSession.source_disabled_in_moving || !current_region_live))
        {
            outcome          = Outcome::Disconnected;
            force_disconnect = true;
            if (disconnect_key.empty())
            {
                disconnect_key = "YouHaveBeenDisconnected";
            }
            send_cancel = false;
        }

        // If an earlier arrival left an unconsumed parcel-arrival outfit check and this subsequent
        // teleport aborted before reaching a new arrival, arm that outfit check now so it is never lost.
        bool arm_outfit_on_end = false;
        bool outfit_region_changed = fx.region_change_committed;
        if (is_abort && mPendingParcel.has_value() && mPendingParcel->region_changed)
        {
            arm_outfit_on_end     = true;
            outfit_region_changed = true;
            mPendingParcel.reset();
        }
        else if (outcome == Outcome::ArrivedLocal)
        {
            // Local teleport within the same parcel notifies outfit check (region_changed = false);
            // cross-parcel local teleport notifies when ParcelProperties arrives.
        }

        TerminalActions out{
            .session_id                  = id,
            .outcome                     = outcome,
            .unhide_voice                = fx.voice_hidden,
            .restore_audio_on_abort      = is_abort && fx.audio_faded,
            .unlock_rlv_cancel           = fx.rlv_cancel_locked,
            .restore_far_clip_now        = is_abort && fx.far_clip_stepped,
            .restored_far_clip_m         = fx.saved_far_clip_m,
            .begin_far_clip_step_up      = (outcome == Outcome::Arrived) && fx.far_clip_stepped,
            .notify_outfit_finished      = arm_outfit_on_end,
            .notify_outfit_failed        = is_abort && !arm_outfit_on_end,
            .outfit_region_changed       = outfit_region_changed,
            .emit_teleport_failed_signal = !suppress_failed_signal
                                        && (outcome == Outcome::Failed
                                         || outcome == Outcome::Cancelled
                                         || outcome == Outcome::TimedOut),
            .reset_crossing_flag         = true,
            .send_teleport_cancel        = send_cancel,
            .force_disconnect            = force_disconnect,
            .disconnect_reason_key       = std::string(disconnect_key)
        };

        mPhase                     = Phase::Idle;
        mHoldGates                 = HoldGate::None;
        mEarlyMovingParcelInstance = 0;
        mSession                   = ActiveSession{};
        return out;
    }
} // namespace vkstorm::teleport
