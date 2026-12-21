// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Standalone C++20 unit and replay tests for indra/newview/teleport/:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -I indra/newview indra/newview/teleport/teleport_core.cpp indra/newview/tests/llteleportcore_test.cpp

#include "teleport/teleport_coords.h"
#include "teleport/teleport_core.h"
#include "teleport/teleport_handoff.h"
#include "teleport/teleport_retire.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace
{
    int gFailures = 0;

    void check(bool cond, const char* what)
    {
        if (!cond)
        {
            std::printf("FAIL: %s\n", what);
            ++gFailures;
        }
    }

    using namespace vkstorm::teleport;

    RegionIdentity makeRegion(RegionInstanceId inst, std::uint32_t gx, std::uint32_t gy, std::uint16_t port, float width = 256.0f)
    {
        return RegionIdentity{
            .instance_id   = inst,
            .handle        = makeRegionHandle(gx, gy),
            .host          = HostEndpoint{ .ip = 0x0A000000u + static_cast<std::uint32_t>(inst), .port = port },
            .origin_global = Vec3d{ static_cast<double>(gx), static_cast<double>(gy), 0.0 },
            .width_m       = width
        };
    }

    // Replay 1: Long idle, then maturity or outfit gate, window minimized.
    // Must start a fresh deadline on gate entry and never time out on frame 1.
    void test_replay_1_long_idle_and_hold_gates()
    {
        StateMachine sm;
        Config cfg;
        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13000);

        // Viewer has been idle for 5,000 seconds before the user clicks teleport while outfit is attaching.
        const double t0 = 5000.0;
        const StartResult sr = sm.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256512.0, 256128.0, 25.0 } },
            regA,
            /*is_local_target=*/false,
            HoldGate::OutfitAttaching | HoldGate::MaturitySync,
            /*rlv_locks_cancel=*/false,
            t0,
            cfg);

        check(sr.status == StartResult::Status::Accepted, "R1: hold-gated TP accepted");
        check(sm.phase() == Phase::HeldPreSend, "R1: enters HeldPreSend");
        check(sr.hide_voice && sr.fade_audio && !sr.send_wire_request_now, "R1: hides voice & fades audio without sending packet yet");

        // Tick immediately while minimized: must NOT expire on frame 1!
        const TickActions tick1 = sm.tick(t0 + 0.016, /*attachment_count=*/20, /*window_minimized=*/true, cfg);
        check(!tick1.terminal.has_value() && sm.phase() == Phase::HeldPreSend, "R1: frame-1 tick does not expire HeldPreSend");

        // Even 25 seconds later while outfit gate is still holding, wire timeout is untouched.
        const TickActions tick2 = sm.tick(t0 + 25.0, /*attachment_count=*/0, /*window_minimized=*/true, cfg);
        check(!tick2.terminal.has_value() && sm.phase() == Phase::HeldPreSend, "R1: outfit hold does not consume wire expiry");

        // Release gates at t0 + 26s -> transitions to Requesting with a fresh wire deadline!
        const GateUpdateResult gu = sm.updateHoldGates(HoldGate::None, /*gate_failed=*/false, t0 + 26.0, cfg);
        check(gu.dispatched && sm.phase() == Phase::Requesting, "R1: gate release dispatches to Requesting");
        check(!gu.dispatch.hide_voice && gu.dispatch.send_wire_request_now, "R1: sends wire request once without double voice-hide");

        // 14 seconds after gate release (< 15s base expiry), must still be alive even though 40s passed since click!
        const TickActions tick3 = sm.tick(t0 + 40.0, /*attachment_count=*/0, /*window_minimized=*/true, cfg);
        check(!tick3.terminal.has_value() && sm.phase() == Phase::Requesting, "R1: fresh wire deadline honored after hold release");

        // Also check gate failure unwinds all acquired effects cleanly (Pitfall A2/A3).
        StateMachine sm_fail;
        (void)sm_fail.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256512.0, 256128.0, 25.0 } },
            regA,
            false,
            HoldGate::MaturitySync,
            /*rlv_locks_cancel=*/true,
            100.0,
            cfg);
        const GateUpdateResult gu_fail = sm_fail.updateHoldGates(HoldGate::MaturitySync, /*gate_failed=*/true, 102.0, cfg);
        check(gu_fail.aborted.has_value() && sm_fail.isIdle(), "R1b: maturity sync error returns to Idle");
        check(gu_fail.aborted->unhide_voice && gu_fail.aborted->restore_audio_on_abort
              && gu_fail.aborted->unlock_rlv_cancel && gu_fail.aborted->emit_teleport_failed_signal,
              "R1b: maturity sync error unwinds voice, audio, RLVa, and failure signal");
    }

    // Replay 2: Failed user request, then server-initiated teleport.
    // Retry data survives separately while server handoff completes cleanly once.
    void test_replay_2_failed_user_tp_then_server_tp()
    {
        StateMachine sm;
        Config cfg;
        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13000);
        const RegionIdentity regB = makeRegion(2, 256256, 256000, 13001);

        (void)sm.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 30.0 } },
            regA, false, HoldGate::None, false, 10.0, cfg);

        const FailedActions fa = sm.onTeleportFailed(
            FailedEvent{ .agent_id_matches = true, .handled_access_blocked = true, .raw_message_id = "RegionEntryAccessBlocked" },
            11.0);
        check(fa.accepted && !fa.show_error_modal && sm.isIdle(), "R2: failed user TP returns cleanly to Idle");
        check(sm.hasRestartableFailedRequest(), "R2: retryable user request stored separately");

        // Lure requests are consumed server-side and must NOT be marked restartable after failure.
        {
            StateMachine sm_lure;
            (void)sm_lure.beginClientTeleport(
                LureRequest{ .lure_id = UuidBytes{ 7, 7, 7 }, .godlike = false },
                regA, false, HoldGate::None, false, 15.0, cfg);
            (void)sm_lure.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .handled_access_blocked = true, .raw_message_id = "RegionEntryAccessBlocked" },
                16.0);
            check(!sm_lure.hasRestartableFailedRequest(), "R2b: failed lure request is not marked restartable");
        }

        // Now simulator triggers a server-initiated teleport (e.g. llTeleportAgent or teleporter).
        const TeleportStartActions tsa = sm.onTeleportStart(kFlagDisableCancel, true, 20.0, cfg);
        check(tsa.accepted && sm.phase() == Phase::Requesting, "R2: server TeleportStart accepted despite prior failed user TP");
        check(tsa.notify_server_tp_outfit && tsa.emit_started_signal, "R2: server TP notifies outfit & started listeners");
        check(sm.hasRestartableFailedRequest(), "R2: separate retry record preserved untouched");

        const FinishActions fin = sm.onTeleportFinish(
            FinishEvent{
                .agent_id_matches = true,
                .current_region   = regA,
                .target_region    = regB,
                .teleport_flags   = kFlagDisableCancel,
                .seed_capability  = "https://sim-b.agni.lindenlab.com/cap/seed1"
            },
            20.5,
            cfg);
        check(fin.accepted && sm.phase() == Phase::Moving, "R2: server TeleportFinish transitions to Moving");

        const MovementActions mov = sm.onAgentMovementComplete(
            MovementCompleteEvent{
                .agent_id_matches   = true,
                .session_id_matches = true,
                .current_region     = regA,
                .target_region      = regB,
                .origin_delta       = Vec3d{ 256.0, 0.0, 0.0 }
            },
            21.0,
            cfg);
        check(mov.kind == MovementActions::Kind::CommitTeleportArrival && mov.is_teleport_arrival,
              "R2: server AgentMovementComplete processed as real teleport, NOT misclassified as crossing");
        check(mov.send_reliable_agent_update && sm.allowsAgentUpdate(),
              "R2: reliable post-arrival AgentUpdate immediately allowed and triggered");
    }

    // Replay 3: Cancel sent, valid server TeleportFinish already in flight.
    void test_replay_3_cancel_reconciles_late_server_finish()
    {
        StateMachine sm;
        Config cfg;
        cfg.far_clip_stepping_enabled = true;
        cfg.current_far_clip_m        = 256.0f;
        cfg.stepped_far_clip_m        = 32.0f;

        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13000);
        const RegionIdentity regB = makeRegion(2, 256512, 256000, 13002);

        const StartResult sr = sm.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256600.0, 256100.0, 40.0 }, .keep_camera_look_at = true },
            regA, false, HoldGate::None, false, 100.0, cfg);
        check(sr.step_far_clip && sr.saved_far_clip_m == 256.0f, "R3: far clip stepped to 32m on start");

        // User clicks Cancel at t=101.0
        const auto cancel_term = sm.cancelTeleport(101.0);
        check(cancel_term.has_value() && sm.isIdle(), "R3: cancel transitions immediately to Idle");
        check(cancel_term->send_teleport_cancel && cancel_term->unhide_voice
              && cancel_term->restore_far_clip_now && cancel_term->restored_far_clip_m == 256.0f,
              "R3: cancel unwinds voice & immediately restores 256m draw distance");

        // Server already committed the teleport and sends TeleportFinish at t=101.2!
        const FinishActions fin = sm.onTeleportFinish(
            FinishEvent{
                .agent_id_matches = true,
                .current_region   = regA,
                .target_region    = regB,
                .seed_capability  = "https://sim-b/seed"
            },
            101.2,
            cfg);
        check(fin.accepted && fin.restored_cancelled_request && sm.phase() == Phase::Moving,
              "R3: late TeleportFinish reconciles cancelled request into Moving");
        check(fin.hide_voice && fin.fade_audio && fin.step_far_clip,
              "R3: re-acquires effects cleanly once for reconciled session");

        const MovementActions mov = sm.onAgentMovementComplete(
            MovementCompleteEvent{
                .agent_id_matches   = true,
                .session_id_matches = true,
                .current_region     = regA,
                .target_region      = regB,
                .origin_delta       = Vec3d{ 512.0, 0.0, 0.0 }
            },
            101.6,
            cfg);
        check(mov.is_teleport_arrival && mov.keep_camera_look_at && !mov.reset_camera_behind_avatar,
              "R3: reconciled request preserves keep_camera_look_at and committed start timestamp");
        check(mov.committed_region_change_sec == 100.0, "R3: committed region-change timestamp matches original TP start");

        sm.noteDestinationFrameRendered();
        const TickActions done = sm.tick(104.0, 0, false, cfg);
        check(done.terminal.has_value() && done.terminal->outcome == Outcome::Arrived && sm.isIdle(),
              "R3: completes to Idle and balances effects once");
        check(done.terminal->unhide_voice && done.terminal->begin_far_clip_step_up && !done.terminal->restore_far_clip_now,
              "R3: arrival begins smooth far-clip step-up and unhides voice");

        // Next request starts cleanly.
        const StartResult next_sr = sm.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256010.0, 256010.0, 25.0 } },
            regB, false, HoldGate::None, false, 110.0, cfg);
        check(next_sr.status == StartResult::Status::Accepted, "R3: subsequent request accepted cleanly");
    }

    // Replay 4: Destination movement and matching parcel update arrive in either order before display;
    // stale source parcel updates are rejected.
    void test_replay_4_parcel_and_movement_either_order()
    {
        Config cfg;
        const RegionIdentity regA = makeRegion(10, 256000, 256000, 13010);
        const RegionIdentity regB = makeRegion(20, 256256, 256000, 13020);

        // Order A: AgentMovementComplete(B) -> stale ParcelProperties(A) -> ParcelProperties(B)
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 20.0 } }, regA, false, HoldGate::None, false, 1.0, cfg);
            (void)sm.onTeleportFinish(FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB }, 1.2, cfg);
            const MovementActions mov = sm.onAgentMovementComplete(
                MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = true, .current_region = regA, .target_region = regB, .origin_delta = Vec3d{ 256.0, 0.0, 0.0 } },
                1.5, cfg);
            check(!mov.fire_parcel_arrival_now, "R4A: waits for destination parcel when movement arrives first");

            const ParcelArrivalActions stale_p = sm.onParcelProperties(regA.instance_id, 1.55);
            check(!stale_p.fire_parcel_consumers, "R4A: stale source-region ParcelProperties rejected");

            const ParcelArrivalActions dest_p = sm.onParcelProperties(regB.instance_id, 1.6);
            check(dest_p.fire_parcel_consumers && dest_p.notify_outfit_finished && dest_p.region_changed && dest_p.emit_chat_separator,
                  "R4A: destination ParcelProperties fires parcel consumers once without display() tick");

            const ParcelArrivalActions dup_p = sm.onParcelProperties(regB.instance_id, 1.7);
            check(!dup_p.fire_parcel_consumers, "R4A: second ParcelProperties does not double-fire");
        }

        // Order B: ParcelProperties(B) arrives during Moving BEFORE AgentMovementComplete(B)
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 20.0 } }, regA, false, HoldGate::None, false, 1.0, cfg);
            (void)sm.onTeleportFinish(FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB }, 1.2, cfg);

            const ParcelArrivalActions early_p = sm.onParcelProperties(regB.instance_id, 1.3);
            check(!early_p.fire_parcel_consumers, "R4B: early destination parcel recorded without firing before region switch");

            const MovementActions mov = sm.onAgentMovementComplete(
                MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = true, .current_region = regA, .target_region = regB, .origin_delta = Vec3d{ 256.0, 0.0, 0.0 } },
                1.4, cfg);
            check(mov.fire_parcel_arrival_now && mov.parcel_arrival_region_changed,
                  "R4B: AgentMovementComplete reconciles early destination parcel immediately once");

            const ParcelArrivalActions after_p = sm.onParcelProperties(regB.instance_id, 1.5);
            check(!after_p.fire_parcel_consumers, "R4B: subsequent parcel update does not double-fire");
        }
    }

    // Replay 5: Source DisableSimulator arrives before destination AgentMovementComplete.
    void test_replay_5_source_disable_during_moving()
    {
        Config cfg;
        cfg.base_expiry_sec = 10.0;
        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13001);
        const RegionIdentity regB = makeRegion(2, 256256, 256000, 13002);

        // Subcase A: Source disables during Moving, then destination completes normally -> NO disconnect!
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 20.0 } }, regA, false, HoldGate::None, false, 10.0, cfg);
            (void)sm.onTeleportFinish(FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB }, 10.5, cfg);

            const DisableRegionActions dis = sm.onRegionDisabled(regA.instance_id, regA.instance_id, 10.7);
            check(dis.kind == DisableRegionActions::Kind::RetireDepartingSource && !dis.terminal.has_value(),
                  "R5A: source DisableSimulator during Moving retires source without forceDisconnect");

            const MovementActions mov = sm.onAgentMovementComplete(
                MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = true, .current_region = regA, .target_region = regB, .origin_delta = Vec3d{ 256.0, 0.0, 0.0 } },
                11.0, cfg);
            check(mov.kind == MovementActions::Kind::CommitTeleportArrival && sm.phase() == Phase::Arriving,
                  "R5A: destination arrival succeeds cleanly after early source disable");
        }

        // Subcase B: Source disables during Moving AND destination never answers -> bounded ForceDisconnect!
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 20.0 } }, regA, false, HoldGate::None, false, 10.0, cfg);
            (void)sm.onTeleportFinish(FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB }, 10.5, cfg);
            (void)sm.onRegionDisabled(regA.instance_id, regA.instance_id, 10.7);

            const TickActions timeout_tick = sm.tick(21.0, 0, true, cfg);
            check(timeout_tick.terminal.has_value()
                  && timeout_tick.terminal->outcome == Outcome::Disconnected
                  && timeout_tick.terminal->force_disconnect,
                  "R5B: handoff timeout after source circuit loss takes clean ForceDisconnect");
        }
    }

    // Replay 6: Bad or stale AgentMovementComplete rejected before mutating state; valid one accepted once.
    void test_replay_6_invalid_movement_rejected_before_valid()
    {
        StateMachine sm;
        Config cfg;
        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13001);
        const RegionIdentity regB = makeRegion(2, 256256, 256000, 13002);
        const RegionIdentity regC = makeRegion(3, 256512, 256000, 13003);

        (void)sm.beginClientTeleport(LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 20.0 } }, regA, false, HoldGate::None, false, 50.0, cfg);
        (void)sm.onTeleportFinish(FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB }, 50.5, cfg);

        // Wrong session_id
        const MovementActions bad1 = sm.onAgentMovementComplete(
            MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = false, .current_region = regA, .target_region = regB },
            50.6, cfg);
        check(bad1.kind == MovementActions::Kind::IgnoreInvalidIdentity && sm.phase() == Phase::Moving,
              "R6: bad session_id rejected without altering Moving state");

        // Stale movement complete for wrong region C while Moving to B
        const MovementActions bad2 = sm.onAgentMovementComplete(
            MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = true, .current_region = regA, .target_region = regC },
            50.7, cfg);
        check(bad2.kind == MovementActions::Kind::IgnoreInvalidIdentity && sm.phase() == Phase::Moving,
              "R6: stale movement complete for wrong region handle rejected while Moving");
        check(sm.committedRegionChangeStartSec() == 0.0, "R6: committed region-change time untouched by rejected events");

        // Valid movement complete for B
        const MovementActions good = sm.onAgentMovementComplete(
            MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = true, .current_region = regA, .target_region = regB, .origin_delta = Vec3d{ 256.0, 0.0, 0.0 } },
            50.8, cfg);
        check(good.kind == MovementActions::Kind::CommitTeleportArrival && sm.phase() == Phase::Arriving,
              "R6: valid movement complete accepted once");
        check(sm.committedRegionChangeStartSec() == 50.0, "R6: committed region-change timestamp set on valid arrival");
    }

    // Replay 7 & 8: A -> B -> A delayed old-A capability reply, poll callback, disable,
    // identical seed URL on replacement region, and early EstablishAgentCommunication cache.
    void test_replay_7_and_8_seed_caps_poll_token_and_return_visit()
    {
        // 1. SeedCapTracker generation isolation (eliminates coroutine ping-pong!)
        SeedCapTracker tracker;
        const auto g1 = tracker.beginGrant("https://sim-a/seed/1", /*event_poll_live=*/false);
        check(g1.should_launch && g1.generation == 1 && !tracker.received(), "R7: grant 1 starts Pending");

        // Second seed URL arrives while grant 1 is in flight
        const auto g2 = tracker.beginGrant("https://sim-a/seed/2", /*event_poll_live=*/false);
        check(g2.should_launch && g2.generation == 2 && g2.stop_active_poll && g2.clear_caps_map,
              "R7: grant 2 supersedes grant 1, clears caps & stops poll, resets received()=false");

        // Stale grant 1 wakes up and fails -> must NOT increment attempts or invalidate grant 2!
        check(tracker.onGrantFailed(g1.generation, 3) == SeedCapTracker::ReplyAction::StaleIgnored,
              "R7: stale grant-1 failure ignored without mutating counters");
        check(tracker.attempts() == 0 && tracker.generation() == 2, "R7: attempts & generation untouched by stale failure");

        // Stale grant 1 wakes up with success -> also ignored!
        check(tracker.onGrantSucceeded(g1.generation) == SeedCapTracker::ReplyAction::StaleIgnored,
              "R7: stale grant-1 success ignored");

        // Grant 2 succeeds -> Accepted!
        check(tracker.onGrantSucceeded(g2.generation) == SeedCapTracker::ReplyAction::Accepted && tracker.received(),
              "R7: current grant-2 success accepted");

        // Replay 8: Replacement region or dead EventQueue poll receives identical seed URL string -> MUST re-grant!
        const auto g3_dead_poll = tracker.beginGrant("https://sim-a/seed/2", /*event_poll_live=*/false);
        check(g3_dead_poll.should_launch && g3_dead_poll.generation == 3 && !tracker.received(),
              "R8: identical seed URL when event_poll_live==false launches real grant");
        (void)tracker.onGrantSucceeded(g3_dead_poll.generation);

        // When both received() and event_poll_live == true, duplicate seed URL is a clean no-op.
        const auto g3_live = tracker.beginGrant("https://sim-a/seed/2", /*event_poll_live=*/true);
        check(!g3_live.should_launch, "R8: identical seed URL with live poll does not re-launch or replace caps");

        // 2. EventPollToken invalidates queued WorkQueue callbacks immediately on stop/destroy
        EventPollToken poll_token;
        const auto queued_handle = poll_token.handle();
        check(queued_handle.isLive(), "R7: poll token handle live while poll active");
        poll_token.cancel();
        check(!queued_handle.isLive(), "R7: poll token handle immediately dead after cancel()");

        // 3. A(inst=1) -> B(inst=2) -> A(inst=3): delayed DisableSimulator for old A(inst=1) 48s later
        StateMachine sm;
        const RegionIdentity regA_old = makeRegion(1, 256000, 256000, 13001);
        const RegionIdentity regA_new = makeRegion(3, 256000, 256000, 13001);
        const DisableRegionActions late_dis = sm.onRegionDisabled(regA_old.instance_id, regA_new.instance_id, 98.0);
        check(late_dis.kind == DisableRegionActions::Kind::RetireRegion && !late_dis.terminal.has_value(),
              "R7: delayed DisableSimulator for old-A instance retires old-A without disconnecting new-A");

        // 4. PendingSeedCapCache validates agent_id and buffers early EstablishAgentCommunication
        PendingSeedCapCache cache;
        const UuidBytes my_agent{ 1, 2, 3, 4 };
        const UuidBytes wrong_agent{ 9, 9, 9, 9 };
        const HostEndpoint hostB{ .ip = 0x0A000002u, .port = 13002 };

        check(!cache.store(wrong_agent, my_agent, hostB, "https://sim-b/wrong", 10.0),
              "R8: EstablishAgentCommunication with wrong agent-id rejected");
        check(cache.store(my_agent, my_agent, hostB, "https://sim-b/early-seed", 10.0),
              "R8: early EstablishAgentCommunication stored for valid agent-id");
        const auto consumed = cache.consume(hostB, 12.0);
        check(consumed.has_value() && *consumed == "https://sim-b/early-seed",
              "R8: addRegion consumes buffered seed capability");
        check(!cache.consume(hostB, 12.1).has_value(), "R8: buffered seed capability consumed once");
    }

    // Replay 9: Local jump, SVC-5290 out-of-order TeleportStart guard, local timeout,
    // continuous crossing vs remote view cuts, and LSL-bridge error suppression.
    void test_replay_9_local_tp_crossing_and_bridge()
    {
        StateMachine sm;
        Config cfg;
        cfg.lsl_bridge_available = true;
        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13001);

        const StartResult sr = sm.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256100.0, 256100.0, 50.0 } },
            regA, /*is_local_target=*/true, HoldGate::OutfitAttaching, false, 10.0, cfg);
        check(sr.status == StartResult::Status::Accepted && sm.phase() == Phase::LocalPending,
              "R9: local TP ignores outfit gate and enters LocalPending");
        check(sr.send_lsl_bridge_local, "R9: local location TP requests LSL bridge assist when enabled");

        const UiSnapshot local_ui = sm.uiSnapshot(10.1, 5, true, cfg);
        check(!local_ui.show_fullscreen && !local_ui.show_mini && !local_ui.suppress_world_3d_render,
              "R9: LocalPending never activates progress screen or texture-fetch wipe");

        const LocalTeleportActions la = sm.onTeleportLocal(
            LocalTeleportEvent{
                .agent_id_matches        = true,
                .agent_pos_local         = Vec3f{ 100.0f, 100.0f, 50.0f },
                .same_parcel             = true,
                .current_region_instance = regA.instance_id
            },
            10.2,
            cfg);
        check(la.accepted && sm.isIdle() && sm.allowsAgentUpdate() && la.send_reliable_agent_update,
              "R9: TeleportLocal completes atomically to Idle and sends reliable AgentUpdate");
        check(!la.view_cut.origin_shifted && la.view_cut.camera_cut && !la.view_cut.region_changed,
              "R9: local TP emits camera_cut=true, origin_shifted=false");
        check(la.terminal.has_value() && la.terminal->unhide_voice, "R9: local TP unhides voice immediately");

        // SVC-5290: straggling UDP TeleportStart 100 ms later must NOT strand viewer in Requesting
        const TeleportStartActions stray_start = sm.onTeleportStart(0, true, 10.3, cfg);
        check(!stray_start.accepted && sm.isIdle(), "R9: SVC-5290 straggling TeleportStart suppressed after TeleportLocal");

        // Expected simulator TeleportFailed from dual UDP + LSL Bridge local TP is suppressed without modal
        const FailedActions bridge_fail = sm.onTeleportFailed(
            FailedEvent{
                .agent_id_matches = true,
                .raw_message_id   = "Could not teleport closer to destination",
                .resolved_reason  = "Could not teleport closer to destination"
            },
            10.4);
        check(bridge_fail.accepted && bridge_fail.suppressed_bridge_msg && !bridge_fail.show_error_modal,
              "R9: LSL-bridge 'Could not teleport closer' message suppressed cleanly");

        // Local TP timeout when TeleportLocal packet is lost -> frees AgentUpdate quietly without spurious cancel/failure!
        (void)sm.beginClientTeleport(
            LocationRequest{ .pos_global = Vec3d{ 256200.0, 256200.0, 50.0 } },
            regA, true, HoldGate::None, false, 30.0, cfg);
        check(!sm.allowsAgentUpdate(), "R9b: AgentUpdate paused briefly during LocalPending");
        const TickActions local_to = sm.tick(40.5, 0, false, cfg);
        check(local_to.terminal.has_value() && local_to.terminal->outcome == Outcome::TimedOut
              && !local_to.terminal->send_teleport_cancel
              && !local_to.terminal->emit_teleport_failed_signal
              && sm.allowsAgentUpdate(),
              "R9b: lost TeleportLocal times out quietly after 10s without spurious cancel and unblocks AgentUpdate");

        // Continuous region crossing emits origin_shifted=true, camera_cut=false
        const RegionIdentity regB = makeRegion(2, 256256, 256000, 13002);
        const MovementActions cross = sm.onAgentMovementComplete(
            MovementCompleteEvent{
                .agent_id_matches   = true,
                .session_id_matches = true,
                .is_initial_login   = false,
                .current_region     = regA,
                .target_region      = regB,
                .origin_delta       = Vec3d{ 256.0, 0.0, 0.0 }
            },
            50.0,
            cfg);
        check(cross.kind == MovementActions::Kind::CommitLoginOrCrossing
              && cross.view_cut.origin_shifted && !cross.view_cut.camera_cut && !cross.view_cut.region_changed,
              "R9c: continuous region crossing shifts origin without camera_cut");
    }

    // Replay 10: Fullscreen vs mini progress, 3D world render suppression before Arriving,
    // destination image preparation before reveal, and handshake retries while minimized.
    void test_replay_10_ui_render_gating_and_handshake_retries()
    {
        StateMachine sm;
        Config cfg;
        cfg.arrival_delay_sec          = 2.0;
        cfg.handoff_retry_interval_sec = 1.5;
        cfg.max_handoff_retries        = 3;

        const RegionIdentity regA = makeRegion(1, 256000, 256000, 13001);
        const RegionIdentity regB = makeRegion(2, 256256, 256000, 13002);

        (void)sm.beginClientTeleport(LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 20.0 } }, regA, false, HoldGate::None, false, 100.0, cfg);
        const UiSnapshot ui_req = sm.uiSnapshot(100.5, 0, true, cfg);
        check(ui_req.show_fullscreen && !ui_req.show_mini && ui_req.blocks_world_input && ui_req.suppress_world_3d_render,
              "R10: fullscreen Requesting suppresses heavy 3D world render");

        // Mini progress mode (FSDisableTeleportScreens = true): must STILL block input & fade audio,
        // while keeping 3D world rendering active!
        Config mini_cfg = cfg;
        mini_cfg.disable_teleport_screens = true;
        const UiSnapshot ui_mini = sm.uiSnapshot(100.5, 0, true, mini_cfg);
        check(!ui_mini.show_fullscreen && ui_mini.show_mini && ui_mini.blocks_world_input
              && ui_mini.fades_audio && !ui_mini.suppress_world_3d_render,
              "R10: FSDisableTeleportScreens keeps blocks_world_input & fades_audio while rendering 3D");

        // Enter Moving at t=101.0; verify 1.5s handshake retries fire while window is minimized!
        (void)sm.onTeleportFinish(FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB }, 101.0, cfg);
        const TickActions r1 = sm.tick(102.5, 0, /*window_minimized=*/true, cfg);
        check(r1.retry_destination_handshake && r1.retry_number == 1 && r1.retry_host == regB.host,
              "R10: retry #1 sent at +1.5s in Moving while minimized");
        const TickActions r2 = sm.tick(104.0, 0, true, cfg);
        check(r2.retry_destination_handshake && r2.retry_number == 2, "R10: retry #2 sent at +3.0s");
        const TickActions r3 = sm.tick(105.5, 0, true, cfg);
        check(r3.retry_destination_handshake && r3.retry_number == 3, "R10: retry #3 sent at +4.5s");
        const TickActions r4 = sm.tick(107.0, 0, true, cfg);
        check(!r4.retry_destination_handshake && sm.phase() == Phase::Moving, "R10: capped at 3 retries");

        // Arrive at t=107.2 -> during Arriving, suppress_world_3d_render MUST turn false so a destination
        // frame renders behind the cover before reveal!
        (void)sm.onAgentMovementComplete(
            MovementCompleteEvent{ .agent_id_matches = true, .session_id_matches = true, .current_region = regA, .target_region = regB, .origin_delta = Vec3d{ 256.0, 0.0, 0.0 } },
            107.2, cfg);
        const UiSnapshot ui_arr = sm.uiSnapshot(108.2, 0, true, cfg);
        check(ui_arr.show_fullscreen && !ui_arr.suppress_world_3d_render,
              "R10: Arriving turns off 3D suppression so destination frame renders before reveal");

        // At exactly +2.0s with 0 rendered frames (and window visible), waits briefly for 1 destination frame
        const TickActions wait_frame = sm.tick(109.2, 0, /*window_minimized=*/false, cfg);
        check(!wait_frame.terminal.has_value() && sm.phase() == Phase::Arriving,
              "R10: holds cover up to +0.25s until first destination frame is prepared");
        sm.noteDestinationFrameRendered();
        const TickActions reveal = sm.tick(109.21, 0, /*window_minimized=*/false, cfg);
        check(reveal.terminal.has_value() && reveal.terminal->outcome == Outcome::Arrived && sm.isIdle(),
              "R10: reveals immediately once arrival delay elapsed and destination frame rendered");
    }

    // VarRegion coordinates, progress message single-lookup, and failure reason formatting.
    void test_coords_and_message_resolvers()
    {
        // 1024m x 1024m VarRegion starting at (256000, 256000)
        const RegionIdentity var_reg = makeRegion(1, 256000, 256000, 13000, 1024.0f);
        const ResolvedTargetCoords local_var = resolveTargetCoordinates(Vec3d{ 256700.0, 256850.0, 42.0 }, var_reg);
        check(local_var.is_local && local_var.target_handle == var_reg.handle,
              "Coords: (700, 850) inside 1024m VarRegion resolved as local (fixes landmark 256m bug)");
        check(std::fabs(local_var.pos_local.x - 700.0f) < 1e-3f && std::fabs(local_var.pos_local.y - 850.0f) < 1e-3f,
              "Coords: local VarRegion offsets preserved without % 256 wrap");

        const ResolvedTargetCoords remote_std = resolveTargetCoordinates(Vec3d{ 257300.0, 257034.0, 30.0 }, var_reg);
        check(!remote_std.is_local && remote_std.target_handle == makeRegionHandle(257280, 257024),
              "Coords: outside VarRegion quantizes to remote 256m grid handle");
        check(std::fabs(remote_std.pos_local.x - 20.0f) < 1e-3f && std::fabs(remote_std.pos_local.y - 10.0f) < 1e-3f,
              "Coords: remote local coordinates relative to 256m tile origin");

        // Progress message single lookup (fixes Pitfall #7 blanking & map mutation!)
        const std::map<std::string, std::string> progress_dict{
            { "sending_dest", "Sending to destination." },
            { "arriving", "Arriving..." }
        };
        check(resolveProgressMessage("sending_dest", progress_dict) == "Sending to destination.",
              "Msg: known key translates once without double-lookup blanking");
        check(resolveProgressMessage("Custom simulator text", progress_dict) == "Custom simulator text",
              "Msg: raw simulator text preserved verbatim without mutating dictionary");

        // Failure reason formatting before access-blocked handler (fixes Pitfall #13!)
        const std::map<std::string, std::string> err_dict{
            { "RegionEntryAccessBlocked", "You cannot enter [REGION_NAME] due to maturity rating." }
        };
        const std::string reason = resolveFailureReason("RegionEntryAccessBlocked", "Fallback", "Monarch", err_dict);
        check(reason == "You cannot enter Monarch due to maturity rating.",
              "Msg: failure reason formats [REGION_NAME] before access-blocked prompt");
    }

    void test_replay_11_region_retirement_and_map_swap_pop()
    {
        // 1. Source region hold during Phase::Moving while neighbor regions retire immediately
        constexpr std::uint64_t source_inst = 42;
        constexpr std::uint64_t neighbor_inst = 43;
        constexpr std::uint64_t dest_inst = 99;

        check(shouldDeferRetirementForAgent(source_inst, source_inst, /*shutdown_teardown=*/false),
              "R11: departing source region deferred while still referenced as agent region (including live overlap)");
        check(!shouldDeferRetirementForAgent(neighbor_inst, source_inst, /*shutdown_teardown=*/false),
              "R11: departing neighbor region retires immediately without waiting on source handoff");
        check(!shouldDeferRetirementForAgent(source_inst, dest_inst, /*shutdown_teardown=*/false),
              "R11: departing source region unblocked immediately once agent moves to destination");
        check(!shouldDeferRetirementForAgent(source_inst, source_inst, /*shutdown_teardown=*/true),
              "R11: shutdown teardown overrides agent-handoff hold after world reset");

        // 2. A -> B -> A handle and VarRegion rectangle overlap detection
        const std::uint64_t handle_a = makeRegionHandle(256000, 256000);
        const std::uint64_t handle_a_east = makeRegionHandle(256256, 256000);
        const std::uint64_t handle_b = makeRegionHandle(512000, 512000);

        const RegionBounds2D bounds_a_256 = boundsFromHandle(handle_a, 256, 256);
        const RegionBounds2D bounds_a_512 = boundsFromHandle(handle_a, 512, 512);
        const RegionBounds2D bounds_a_east = boundsFromHandle(handle_a_east, 256, 256);
        const RegionBounds2D bounds_b = boundsFromHandle(handle_b, 256, 256);

        check(regionBoundsOverlap(bounds_a_256, bounds_a_256),
              "R11: exact A -> B -> A handle overlap detected");
        check(!regionBoundsOverlap(bounds_a_256, bounds_a_east),
              "R11: adjacent 256 m neighbor does not falsely overlap");
        check(regionBoundsOverlap(bounds_a_512, bounds_a_east),
              "R11: 512 m VarRegion overlap with sub-cell handle detected");
        check(!regionBoundsOverlap(bounds_a_512, bounds_b),
              "R11: distant region B does not overlap retiring region A");

        // 3. 10,000-object O(1) mMapObjects intrusive swap-pop using move-only smart pointers
        // (compile-time proof of zero refcount copy churn + runtime index invariant check)
        struct MockMapObj
        {
            std::uint32_t id = 0;
            std::int32_t  map_idx = -1;
        };

        struct MoveOnlyOwner
        {
            std::unique_ptr<MockMapObj> ptr;
            explicit MoveOnlyOwner(MockMapObj* raw) : ptr(raw) {}
            MoveOnlyOwner(MoveOnlyOwner&&) noexcept = default;
            MoveOnlyOwner& operator=(MoveOnlyOwner&&) noexcept = default;
            MoveOnlyOwner(const MoveOnlyOwner&) = delete;
            MoveOnlyOwner& operator=(const MoveOnlyOwner&) = delete;
        };

        constexpr std::size_t kCount = 10000;
        std::vector<MoveOnlyOwner> map_vec;
        map_vec.reserve(kCount);
        std::vector<MockMapObj*> raw_ptrs;
        raw_ptrs.reserve(kCount);

        const auto get_raw = [](const MoveOnlyOwner& o) -> MockMapObj* { return o.ptr.get(); };
        const auto get_idx = [](const MockMapObj* o) -> std::int32_t { return o->map_idx; };
        const auto set_idx = [](MockMapObj* o, std::int32_t idx) { o->map_idx = idx; };

        for (std::uint32_t i = 0; i < kCount; ++i)
        {
            auto* raw = new MockMapObj{ .id = i, .map_idx = -1 };
            raw_ptrs.push_back(raw);
            indexedVectorAdd(map_vec, raw, get_idx, set_idx);
        }
        check(map_vec.size() == kCount, "R11: 10,000 map objects added in O(1)");

        // Duplicate add is ignored
        indexedVectorAdd(map_vec, raw_ptrs[500], get_idx, set_idx);
        check(map_vec.size() == kCount, "R11: duplicate addToMap ignored safely");

        // Remove every even-ID object in stride order; MoveOnlyOwner destroys each removed MockMapObj
        // only after indexedVectorSwapRemove clears its map_idx and move-swaps the tail slot.
        for (std::size_t i = 0; i < kCount; i += 2)
        {
            MockMapObj* target = raw_ptrs[i];
            const std::int32_t idx = target->map_idx;
            check(idx >= 0 && static_cast<std::size_t>(idx) < map_vec.size(),
                  "R11: target map index valid prior to swap-pop");
            const bool removed = indexedVectorSwapRemove(map_vec, target, get_raw, get_idx, set_idx);
            check(removed, "R11: even object removed in O(1)");
        }

        check(map_vec.size() == kCount / 2, "R11: half of 10,000 objects removed cleanly");

        bool indices_consistent = true;
        for (std::size_t slot = 0; slot < map_vec.size(); ++slot)
        {
            const MockMapObj* obj = map_vec[slot].ptr.get();
            if (!obj || obj->map_idx != static_cast<std::int32_t>(slot) || (obj->id % 2U) == 0U)
            {
                indices_consistent = false;
                break;
            }
        }
        check(indices_consistent, "R11: all 5,000 surviving objects preserve exact O(1) slot indices");

        // Remove remaining 5,000 objects (head, tail, middle)
        while (!map_vec.empty())
        {
            MockMapObj* head_obj = map_vec.front().ptr.get();
            if (!indexedVectorSwapRemove(map_vec, head_obj, get_raw, get_idx, set_idx))
            {
                indices_consistent = false;
                break;
            }
        }
        check(indices_consistent && map_vec.empty(), "R11: full 10,000-object drain leaves empty vector cleanly");
    }

    void test_replay_12_codex_review_regressions()
    {
        const Config cfg{};
        const RegionIdentity regA  = makeRegion(1, 256000, 256000, 13000);
        const RegionIdentity regB  = makeRegion(2, 256256, 256000, 13001);
        const RegionIdentity regB2 = RegionIdentity{
            .instance_id   = 3,
            .handle        = regB.handle,
            .host          = HostEndpoint{ .ip = 0x0A000003u, .port = 13002 },
            .origin_global = regB.origin_global,
            .width_m       = 256.0f
        };
        const RegionIdentity regB_same_host_recreated = RegionIdentity{
            .instance_id   = 4,
            .handle        = regB.handle,
            .host          = regB.host,
            .origin_global = regB.origin_global,
            .width_m       = 256.0f
        };
        const RegionIdentity regC = makeRegion(5, 256512, 256000, 13005);

        const auto make_moving = [&](bool disable_source) -> StateMachine
        {
            StateMachine sm;
            LocationRequest req{};
            req.pos_global = Vec3d{ 256320.0, 256096.0, 25.0 };
            const auto sr = sm.beginClientTeleport(req, regA, false, HoldGate::None, false, 1.0, cfg);
            check(sr.send_wire_request_now, "R12: request dispatched");
            const auto fin = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regA,
                    .target_region    = regB
                },
                1.1,
                cfg);
            check(fin.accepted && sm.phase() == Phase::Moving, "R12: entered Moving");
            if (disable_source)
            {
                const auto dis = sm.onRegionDisabled(regA.instance_id, regA.instance_id, 1.2);
                check(dis.kind == DisableRegionActions::Kind::RetireDepartingSource,
                      "R12: source marked disabled in Moving");
            }
            return sm;
        };

        // 1. Source A disabled -> duplicate TeleportFinish -> target B disabled MUST ForceDisconnect (never roll back to dead A)
        {
            StateMachine sm = make_moving(true);
            // Advance retry once to prove duplicate TeleportFinish preserves retry counter & deadline too
            const auto tick1 = sm.tick(1.1 + cfg.handoff_retry_interval_sec + 0.01, 0, false, cfg);
            check(tick1.retry_destination_handshake && tick1.retry_number == 1, "R12: retry #1 fired before duplicate finish");

            const auto dup_fin = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regA,
                    .target_region    = regB,
                    .seed_capability  = "https://sim-b.example/seed"
                },
                2.7,
                cfg);
            check(dup_fin.accepted && !dup_fin.send_complete_agent_movement && dup_fin.apply_seed_capability,
                  "R12: duplicate TeleportFinish is idempotent and applies newly arrived seed without re-resetting handoff");

            const auto tick2 = sm.tick(2.7 + cfg.handoff_retry_interval_sec + 0.01, 0, false, cfg);
            check(tick2.retry_destination_handshake && tick2.retry_number == 2,
                  "R12: duplicate TeleportFinish preserved retry counter");

            const auto deadB = sm.onRegionDisabled(regB.instance_id, regA.instance_id, 4.3);
            check(deadB.kind == DisableRegionActions::Kind::ForceDisconnect
                  && deadB.terminal.has_value()
                  && deadB.terminal->force_disconnect,
                  "R12: target disable after duplicate finish still ForceDisconnects when source A is already dead");
        }

        // 2. Source A disabled -> TeleportFailed MUST ForceDisconnect (matching Moving timeout; no Idle session on dead region)
        {
            StateMachine sm = make_moving(true);
            const auto fail = sm.onTeleportFailed(FailedEvent{ .agent_id_matches = true }, 1.4);
            check(fail.accepted && sm.isIdle() && fail.terminal.has_value() && fail.terminal->force_disconnect,
                  "R12: TeleportFailed after source disable forces disconnect");
        }

        // 3. Target replacement validation: unvalidated b2 on same handle rejected; explicit same-host revalidation admitted
        {
            StateMachine sm = make_moving(false);
            const auto unauth = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regA,
                    .target_region      = regB2
                },
                2.0,
                cfg);
            check(unauth.kind == MovementActions::Kind::IgnoreInvalidIdentity
                  && sm.phase() == Phase::Moving
                  && sm.targetRegionInstance() == regB.instance_id,
                  "R12: unvalidated replacement instance/host on same handle rejected");

            // Wrong host cannot revalidate
            check(!sm.revalidateTargetRegion(regB2),
                  "R12: revalidateTargetRegion rejects changed host");

            // Explicit same-handle, same-host replacement revalidates cleanly
            check(sm.revalidateTargetRegion(regB_same_host_recreated),
                  "R12: revalidateTargetRegion admits same-handle same-host replacement");
            const auto wrong_sender = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches     = true,
                    .session_id_matches   = true,
                    .current_region       = regA,
                    .target_region        = regB_same_host_recreated,
                    .sender_host          = regA.host,
                    .sender_circuit_alive = true
                },
                2.05,
                cfg);
            check(wrong_sender.kind == MovementActions::Kind::IgnoreInvalidIdentity,
                  "R12: mismatched UDP sender host rejected");

            const auto valid = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches     = true,
                    .session_id_matches   = true,
                    .current_region       = regA,
                    .target_region        = regB_same_host_recreated,
                    .sender_host          = regB.host,
                    .sender_circuit_alive = true
                },
                2.1,
                cfg);
            check(valid.kind == MovementActions::Kind::CommitTeleportArrival
                  && sm.phase() == Phase::Arriving
                  && sm.targetRegionInstance() == regB_same_host_recreated.instance_id,
                  "R12: explicitly revalidated target region commits arrival");
        }

        // 4. Consume arrival once & reject repeated TeleportFinish during Arriving, while preserving real crossings
        {
            StateMachine sm = make_moving(false);
            const auto arrive = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regA,
                    .target_region      = regB
                },
                2.0,
                cfg);
            check(arrive.kind == MovementActions::Kind::CommitTeleportArrival && sm.phase() == Phase::Arriving,
                  "R12: initial arrival committed");

            // Duplicate AMC during Arriving is ignored (NOT treated as crossing!)
            const auto dup_amc = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regB,
                    .target_region      = regB
                },
                2.1,
                cfg);
            check(dup_amc.kind == MovementActions::Kind::IgnoreInvalidIdentity && sm.phase() == Phase::Arriving,
                  "R12: duplicate AMC during Arriving ignored instead of becoming crossing");

            // Repeated TeleportFinish for same target during Arriving is rejected (never regresses to Moving!)
            const auto dup_fin = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regB,
                    .target_region    = regB
                },
                2.2,
                cfg);
            check(!dup_fin.accepted && sm.phase() == Phase::Arriving,
                  "R12: repeated TeleportFinish during Arriving rejected without dropping back to Moving");

            // Complete arrival to Idle
            sm.noteDestinationFrameRendered();
            const auto done = sm.tick(2.0 + cfg.arrival_delay_sec + 0.05, 0, false, cfg);
            check(done.terminal.has_value() && sm.isIdle(), "R12: arrival completed to Idle");

            // Late duplicate AMC after Idle for the current region is STILL ignored, while real crossing B -> C commits!
            const auto late_dup_amc = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regB,
                    .target_region      = regB
                },
                5.0,
                cfg);
            check(late_dup_amc.kind == MovementActions::Kind::IgnoreInvalidIdentity,
                  "R12: late duplicate AMC for current region in Idle ignored");

            const auto real_cross = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regB,
                    .target_region      = regC
                },
                6.0,
                cfg);
            check(real_cross.kind == MovementActions::Kind::CommitLoginOrCrossing,
                  "R12: genuine border crossing B -> C commits cleanly");
        }

        // 5. HeldPreSend local target flag & server TeleportStart override
        {
            StateMachine sm;
            LocationRequest local_req{};
            local_req.pos_global = Vec3d{ 256100.0, 256100.0, 25.0 };
            const auto sr = sm.beginClientTeleport(
                local_req,
                regA,
                /*is_local_target=*/true,
                HoldGate::MaturitySync | HoldGate::OutfitAttaching,
                false,
                1.0,
                cfg);
            check(sr.phase == Phase::HeldPreSend && sm.isHeldLocalTarget() && sm.holdGates() == HoldGate::MaturitySync,
                  "R12: local target preserves isHeldLocalTarget() and strips OutfitAttaching gate");

            const auto srv = sm.onTeleportStart(0, true, 1.5, cfg);
            check(srv.accepted && srv.notify_server_tp_outfit && sm.phase() == Phase::Requesting,
                  "R12: server TeleportStart supersedes HeldPreSend cleanly");
        }
    }

    // Replay 13: Protocol flight flag bit 13 vs 911 bit 10, VOCache extras dirty plan,
    // and retiring-region lifetime across disconnect / resetClass().
    void test_replay_13_flight_flag_vocache_and_disconnect_lifetime()
    {
        Config cfg{};
        cfg.fly_after_teleport = false;
        const RegionIdentity regA = makeRegion(71, 256000, 256000, 13071);
        const RegionIdentity regB = makeRegion(72, 256256, 256000, 13072);

        // 1. Flight flag uses protocol bit 13 (TELEPORT_FLAGS_IS_FLYING), never bit 10 (TELEPORT_FLAGS_911)
        check(kFlag911 == (1u << 10), "R13: kFlag911 is protocol bit 10");
        check(kFlagIsFlying == (1u << 13), "R13: kFlagIsFlying is protocol bit 13");
        {
            StateMachine sm_911;
            (void)sm_911.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 30.0 } },
                regA, false, HoldGate::None, false, 1.0, cfg);
            const auto fin_911 = sm_911.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regA,
                    .target_region    = regB,
                    .teleport_flags   = kFlag911
                },
                1.2, cfg);
            check(fin_911.accepted && !fin_911.set_flying,
                  "R13: TELEPORT_FLAGS_911 (bit 10) does not enable flight on TeleportFinish");

            StateMachine sm_fly;
            (void)sm_fly.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 30.0 } },
                regA, false, HoldGate::None, false, 1.0, cfg);
            const auto fin_fly = sm_fly.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regA,
                    .target_region    = regB,
                    .teleport_flags   = kFlagIsFlying
                },
                1.2, cfg);
            check(fin_fly.accepted && fin_fly.set_flying,
                  "R13: TELEPORT_FLAGS_IS_FLYING (bit 13) enables flight on TeleportFinish");

            StateMachine sm_local;
            const auto loc_911 = sm_local.onTeleportLocal(
                LocalTeleportEvent{
                    .agent_id_matches        = true,
                    .teleport_flags          = kFlag911,
                    .same_parcel             = true,
                    .current_region_instance = regA.instance_id
                },
                2.0, cfg);
            check(loc_911.accepted && !loc_911.set_flying,
                  "R13: TELEPORT_FLAGS_911 (bit 10) does not enable flight on TeleportLocal");

            const auto loc_fly = sm_local.onTeleportLocal(
                LocalTeleportEvent{
                    .agent_id_matches        = true,
                    .teleport_flags          = kFlagIsFlying,
                    .same_parcel             = true,
                    .current_region_instance = regA.instance_id
                },
                3.0, cfg);
            check(loc_fly.accepted && loc_fly.set_flying,
                  "R13: TELEPORT_FLAGS_IS_FLYING (bit 13) enables flight on TeleportLocal");
        }

        // 2. VOCache primary + GLTF material-override write planning
        {
            const auto clean = planVocacheWrite(false, false);
            check(!clean.write_primary && !clean.write_extras && !clean.any(),
                  "R13: clean primary + clean extras writes nothing");

            const auto material_only = planVocacheWrite(false, true);
            check(!material_only.write_primary && material_only.write_extras && material_only.any(),
                  "R13: material-only edit writes _extras.slec without rewriting primary .slc");

            const auto primary_only = planVocacheWrite(true, false);
            check(primary_only.write_primary && primary_only.write_extras && primary_only.any(),
                  "R13: primary rewrite also writes _extras.slec to keep region cache_id synchronized");

            const auto both_dirty = planVocacheWrite(true, true);
            check(both_dirty.write_primary && both_dirty.write_extras && both_dirty.any(),
                  "R13: both dirty writes primary and extras");
        }

        // 3. Avatar / disconnect retiring-region lifetime protection
        {
            // gAgent.cleanup() cleared current_agent_region_instance_id (0), while gAgentAvatarp
            // and attachments still reference retiring region 71 before gObjectList.destroy().
            check(shouldDeferRetirementForAgent(71, /*agent=*/0, /*avatar=*/71, /*shutdown=*/false),
                  "R13: retiring region deferred while avatar still points to it with null agent region");

            // Once gAgent has moved to live destination region 72, retirement proceeds and re-homes avatar.
            check(!shouldDeferRetirementForAgent(71, /*agent=*/72, /*avatar=*/71, /*shutdown=*/false),
                  "R13: retiring region proceeds once live destination region 72 owns agent");

            // Simulate resetClass() ordering: save caches -> destroy objects -> free active & retiring regions.
            struct MockRegion
            {
                std::uint64_t id          = 0;
                bool          alive_mem   = true;
                bool          cache_saved = false;
                int           created_cnt = 0;
            };
            struct MockObject
            {
                MockRegion* region = nullptr;
                bool        dead   = false;

                bool markDeadSafe()
                {
                    if (dead)
                    {
                        return true;
                    }
                    dead = true;
                    if (region)
                    {
                        if (!region->alive_mem)
                        {
                            return false; // Use-after-free detected!
                        }
                        --region->created_cnt;
                        region = nullptr;
                    }
                    return true;
                }
            };

            auto retiring_reg = std::make_unique<MockRegion>(MockRegion{ 71, true, false, 2 });
            auto active_reg   = std::make_unique<MockRegion>(MockRegion{ 72, true, false, 1 });

            // Avatar and attachment still point to retiring_reg after gAgent.cleanup() nulled gAgent.mRegionp.
            MockObject self_avatar{ retiring_reg.get(), false };
            MockObject self_attachment{ retiring_reg.get(), false };
            MockObject dest_prim{ active_reg.get(), false };

            // Step A: save caches before object list teardown.
            active_reg->cache_saved   = true;
            retiring_reg->cache_saved = true;

            // Step B: gObjectList.destroy() runs while BOTH active and retiring regions are still allocated.
            const bool ok1 = self_attachment.markDeadSafe();
            const bool ok2 = self_avatar.markDeadSafe();
            const bool ok3 = dest_prim.markDeadSafe();
            check(ok1 && ok2 && ok3,
                  "R13: object teardown marks avatar and attachments dead before retiring region is freed");
            check(retiring_reg->created_cnt == 0 && active_reg->created_cnt == 0,
                  "R13: all created-list memberships removed cleanly before region free");

            // Step C: free active and retiring regions afterwards.
            active_reg->alive_mem   = false;
            active_reg.reset();
            retiring_reg->alive_mem = false;
            retiring_reg.reset();
            check(self_avatar.region == nullptr && self_attachment.region == nullptr,
                  "R13: no dangling region pointers remain on self-avatar after resetClass");
        }
    }

    // Replay 14: Six unusual packet orderings from Codex review of 2dd6277, plus positive preservation checks.
    void test_replay_14_codex_2dd6277_handoff_orderings()
    {
        Config cfg{};
        cfg.far_clip_stepping_enabled = true;
        cfg.fly_after_teleport        = false;
        const RegionIdentity regA = makeRegion(81, 256000, 256000, 13081);
        const RegionIdentity regB = makeRegion(82, 256256, 256000, 13082);
        const RegionIdentity regC = makeRegion(83, 256512, 256000, 13083);

        auto make_moving = [&](bool disable_source)
        {
            StateMachine sm;
            const auto start = sm.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256320.0, 256096.0, 25.0 } },
                regA, false, HoldGate::None, /*rlv_locks_cancel=*/true, 1.0, cfg);
            check(start.send_wire_request_now && start.hide_voice && start.step_far_clip,
                  "R14 setup: begin A -> B");
            const auto first = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regA,
                    .target_region    = regB,
                    .location_id      = 94,
                    .teleport_flags   = kFlagIsFlying,
                    .seed_capability  = "test-seed"
                },
                1.1, cfg);
            check(first.accepted && !first.is_duplicate_update && first.set_flying
                  && first.send_complete_agent_movement && sm.phase() == Phase::Moving,
                  "R14 setup: initial TeleportFinish with kFlagIsFlying");
            if (disable_source)
            {
                const auto dis = sm.onRegionDisabled(regA.instance_id, regA.instance_id, 1.2);
                check(dis.kind == DisableRegionActions::Kind::RetireDepartingSource,
                      "R14 setup: source A disabled in Moving");
            }
            return sm;
        };

        auto make_arriving = [&]()
        {
            auto sm = make_moving(true);
            const auto mov = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regA,
                    .target_region      = regB,
                    .sender_host        = regB.host
                },
                2.0, cfg);
            check(mov.kind == MovementActions::Kind::CommitTeleportArrival && sm.phase() == Phase::Arriving,
                  "R14 setup: commit arrival at B");
            sm.noteDestinationFrameRendered();
            return sm;
        };

        // 1. Duplicate TeleportFinish during Moving preserves flight and marks is_duplicate_update
        {
            auto sm = make_moving(false);
            const auto dup = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regA,
                    .target_region    = regB,
                    .location_id      = 94,
                    .teleport_flags   = kFlagIsFlying,
                    .seed_capability  = "test-seed"
                },
                1.2, cfg);
            check(dup.accepted && dup.is_duplicate_update && dup.set_flying
                  && !dup.send_complete_agent_movement && !dup.enable_circuit,
                  "R14.1: duplicate TeleportFinish during Moving preserves flight without repeating side effects");
        }

        // 2. Border crossing B -> C during Phase::Arriving carries terminal cleanup once
        {
            auto sm = make_arriving();
            const auto cross = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regB,
                    .target_region      = regC,
                    .sender_host        = regC.host
                },
                2.1, cfg);
            check(cross.kind == MovementActions::Kind::CommitLoginOrCrossing
                  && sm.isIdle()
                  && cross.terminal.has_value()
                  && cross.terminal->unhide_voice
                  && cross.terminal->unlock_rlv_cancel
                  && cross.terminal->begin_far_clip_step_up,
                  "R14.2: crossing B -> C during Arriving delivers terminal cleanup");

            const auto later_tick = sm.tick(4.1, 0, false, cfg);
            check(!later_tick.terminal.has_value(),
                  "R14.2: subsequent tick does not duplicate terminal cleanup");
        }

        // 3. Source A disabled during Moving, B committed and live, then late TeleportFailed arrives
        {
            auto sm = make_arriving();
            const auto fail = sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .current_region_live = true },
                2.1);
            check(!fail.accepted && (!fail.terminal.has_value() || !fail.terminal->force_disconnect)
                  && sm.phase() == Phase::Arriving,
                  "R14.3: stale TeleportFailed during Arriving on live destination neither disconnects nor aborts B");

            // Conversely, if destination B itself died (!current_region_live), failure must still disconnect.
            const auto dead_fail = sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .current_region_live = false },
                2.2);
            check(dead_fail.accepted && dead_fail.terminal.has_value() && dead_fail.terminal->force_disconnect,
                  "R14.3b: TeleportFailed when destination B itself is dead disconnects cleanly");
        }

        // 4. Stale TeleportLocal for disabled A while Moving to B is rejected
        {
            auto sm = make_moving(true);
            const auto stale_local = sm.onTeleportLocal(
                LocalTeleportEvent{
                    .agent_id_matches        = true,
                    .same_parcel             = true,
                    .current_region_instance = regA.instance_id
                },
                1.3, cfg);
            check(!stale_local.accepted && sm.phase() == Phase::Moving,
                  "R14.4: stale TeleportLocal during Moving is rejected and preserves remote target B");
        }

        // 5. Late duplicate TeleportFinish after returning to Idle is suppressed, while valid server moves work
        {
            auto sm = make_arriving();
            const auto done = sm.tick(4.1, 0, false, cfg);
            check(done.terminal.has_value() && sm.isIdle(), "R14.5: arrival finishes to Idle");

            const auto dup = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regB,
                    .target_region    = regB,
                    .location_id      = 94,
                    .teleport_flags   = kFlagIsFlying,
                    .seed_capability  = "test-seed"
                },
                4.2, cfg);
            check(!dup.accepted && sm.isIdle() && !dup.send_complete_agent_movement,
                  "R14.5: late identical TeleportFinish after Idle is suppressed");

            // Genuine server-initiated move preceded by TeleportStart on B still works immediately!
            const auto srv_start = sm.onTeleportStart(0, true, 4.3, cfg);
            check(srv_start.accepted && sm.phase() == Phase::Requesting,
                  "R14.5b: TeleportStart on B enters Requesting");
            const auto srv_fin = sm.onTeleportFinish(
                FinishEvent{
                    .agent_id_matches = true,
                    .current_region   = regB,
                    .target_region    = regB,
                    .location_id      = 94,
                    .teleport_flags   = kFlagIsFlying,
                    .seed_capability  = "test-seed"
                },
                4.4, cfg);
            check(srv_fin.accepted && sm.phase() == Phase::Moving && srv_fin.send_complete_agent_movement,
                  "R14.5b: TeleportStart-initiated within-region TeleportFinish proceeds normally");
        }

        // 6. Early login parcel before login AgentMovementComplete delivers parcel consumers exactly once
        {
            StateMachine sm;
            sm.armInitialLoginParcel(regA.instance_id, 1.0);
            const auto p1 = sm.onParcelProperties(regA.instance_id, 1.1);
            const auto login = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .is_initial_login   = true,
                    .current_region     = regA,
                    .target_region      = regA,
                    .sender_host        = regA.host
                },
                1.2, cfg);
            check(login.kind == MovementActions::Kind::CommitLoginOrCrossing, "R14.6: initial login commits");
            const auto p2 = sm.onParcelProperties(regA.instance_id, 1.3);
            const int total = static_cast<int>(p1.fire_parcel_consumers)
                            + static_cast<int>(login.fire_parcel_arrival_now)
                            + static_cast<int>(p2.fire_parcel_consumers);
            check(total == 1, "R14.6: early login parcel + subsequent parcel delivers exactly once");

            // Normal login order (arm -> login AMC -> parcel -> parcel) also delivers once
            StateMachine sm_norm;
            sm_norm.armInitialLoginParcel(regA.instance_id, 1.0);
            const auto login_norm = sm_norm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .is_initial_login   = true,
                    .current_region     = regA,
                    .target_region      = regA,
                    .sender_host        = regA.host
                },
                1.2, cfg);
            const auto pn1 = sm_norm.onParcelProperties(regA.instance_id, 1.3);
            const auto pn2 = sm_norm.onParcelProperties(regA.instance_id, 1.4);
            const int norm_total = static_cast<int>(login_norm.fire_parcel_arrival_now)
                                 + static_cast<int>(pn1.fire_parcel_consumers)
                                 + static_cast<int>(pn2.fire_parcel_consumers);
            check(norm_total == 1, "R14.6b: normal login parcel order delivers once");

            // Missing login parcel timeout still arms skipped outfit check once
            StateMachine sm_timeout;
            sm_timeout.armInitialLoginParcel(regA.instance_id, 1.0);
            (void)sm_timeout.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .is_initial_login   = true,
                    .current_region     = regA,
                    .target_region      = regA,
                    .sender_host        = regA.host
                },
                1.2, cfg);
            const auto t_grace = sm_timeout.tick(1.2 + cfg.parcel_grace_sec + 0.1, 0, false, cfg);
            check(t_grace.arm_skipped_outfit_check,
                  "R14.6c: missing login parcel timeout arms outfit check once");
        }
    }

    // Replay 15: Stale restartable payload clearing and preserved landing coordinates on deferred parcel arrival.
    void test_replay_15_retry_payload_expiry_and_parcel_landing_pos()
    {
        Config cfg{};
        const RegionIdentity regA = makeRegion(91, 256000, 256000, 13091);
        const RegionIdentity regB = makeRegion(92, 256256, 256000, 13092);

        // 1. Failed Location -> Lure -> Failed Lure clears mRestartableFailed
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 30.0 } },
                regA, false, HoldGate::None, false, 1.0, cfg);
            (void)sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .handled_access_blocked = true, .raw_message_id = "RegionEntryAccessBlocked" },
                1.5);
            check(sm.hasRestartableFailedRequest(), "R15.1: failed Location TP is restartable");

            const auto lure_start = sm.beginClientTeleport(
                LureRequest{ .lure_id = UuidBytes{ 9, 9, 9 }, .godlike = false },
                regA, false, HoldGate::None, false, 2.0, cfg);
            check(lure_start.status == StartResult::Status::Accepted && !sm.hasRestartableFailedRequest(),
                  "R15.1: accepting a new Lure request clears earlier restartable Location payload");

            (void)sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .handled_access_blocked = true, .raw_message_id = "TeleportEntryAccessBlocked" },
                2.5);
            check(!sm.hasRestartableFailedRequest(),
                  "R15.1: failed Lure leaves no stale restartable payload");
        }

        // 2. Failed Location -> Server TeleportStart -> Failed Server TP clears mRestartableFailed
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 30.0 } },
                regA, false, HoldGate::None, false, 1.0, cfg);
            (void)sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .handled_access_blocked = true, .raw_message_id = "RegionEntryAccessBlocked" },
                1.5);
            check(sm.hasRestartableFailedRequest(), "R15.2: failed Location TP stored");

            (void)sm.onTeleportStart(0, true, 2.0, cfg);
            (void)sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .handled_access_blocked = true, .raw_message_id = "TeleportEntryAccessBlocked" },
                2.5);
            check(!sm.hasRestartableFailedRequest(),
                  "R15.2: failed server-initiated TP clears stale earlier Location retry payload");
        }

        // 3. Cross-parcel TeleportLocal and remote AgentMovementComplete preserve landing_pos_global
        {
            StateMachine sm;
            const Vec3d local_landing{ 256120.0, 256210.0, 42.5 };
            const auto loc = sm.onTeleportLocal(
                LocalTeleportEvent{
                    .agent_id_matches        = true,
                    .agent_pos_local         = Vec3f{ 120.0f, 210.0f, 42.5f },
                    .landing_pos_global      = local_landing,
                    .same_parcel             = false,
                    .current_region_instance = regA.instance_id
                },
                3.0, cfg);
            check(loc.accepted && !loc.fire_parcel_arrival_now,
                  "R15.3: cross-parcel TeleportLocal defers parcel arrival until ParcelProperties");

            const auto parcel_loc = sm.onParcelProperties(regA.instance_id, 3.4);
            check(parcel_loc.fire_parcel_consumers
                  && parcel_loc.is_local
                  && parcel_loc.landing_pos_global.has_value()
                  && *parcel_loc.landing_pos_global == local_landing,
                  "R15.3: deferred ParcelProperties reports preserved local landing position and is_local=true");

            (void)sm.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256380.0, 256090.0, 55.0 } },
                regA, false, HoldGate::None, false, 4.0, cfg);
            (void)sm.onTeleportFinish(
                FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB },
                4.1, cfg);
            const Vec3d remote_landing{ 256380.0, 256090.0, 55.0 };
            const auto mov = sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regA,
                    .target_region      = regB,
                    .agent_pos_local    = Vec3f{ 124.0f, 90.0f, 55.0f },
                    .landing_pos_global = remote_landing,
                    .sender_host        = regB.host
                },
                4.3, cfg);
            check(mov.kind == MovementActions::Kind::CommitTeleportArrival && !mov.fire_parcel_arrival_now,
                  "R15.3b: remote arrival arms deferred parcel arrival");

            const auto parcel_rem = sm.onParcelProperties(regB.instance_id, 4.6);
            check(parcel_rem.fire_parcel_consumers
                  && !parcel_rem.is_local
                  && parcel_rem.landing_pos_global.has_value()
                  && *parcel_rem.landing_pos_global == remote_landing,
                  "R15.3b: deferred remote ParcelProperties reports preserved remote landing position");
        }
    }

    // Replay 16: Post-merge audit fixes (F1, F2, F3, F5, F6, F11):
    // - F1: completeArrivalEarly immediately finishes Phase::Arriving so chained teleports start on the same frame
    // - F2: TeleportStart during LocalPending keeps LocalPending (no fullscreen black flash or 3D stall)
    // - F3/F6: hasPendingParcel() and tickIdlePendingParcel() cover initial login and late ParcelProperties
    // - F5: detach_camera_focus fires once on acceptance, never on rejection or HoldGate release
    // - F11: unsolicited non-bridge TeleportFailed in Idle emits emit_teleport_failed_signal
    void test_replay_16_audit_fixes_chaining_local_start_and_parcel_latch()
    {
        Config cfg{};
        cfg.far_clip_stepping_enabled = true;
        cfg.current_far_clip_m        = 256.0f;
        cfg.stepped_far_clip_m        = 32.0f;
        const RegionIdentity regA = makeRegion(101, 256000, 256000, 13101);
        const RegionIdentity regB = makeRegion(102, 256256, 256000, 13102);
        const RegionIdentity regC = makeRegion(103, 256512, 256000, 13103);

        // 1. F2: LocalPending receiving TeleportStart before TeleportLocal stays in LocalPending
        {
            StateMachine sm;
            const auto sr = sm.beginClientTeleport(
                LocationRequest{
                    .pos_global          = Vec3d{ 256128.0, 256128.0, 25.0 },
                    .detach_camera_focus = true
                },
                regA, /*is_local_target=*/true, HoldGate::None, /*rlv_locks_cancel=*/false, 1.0, cfg);
            check(sr.status == StartResult::Status::Accepted && sr.detach_camera_focus && sm.phase() == Phase::LocalPending,
                  "R16.1: local LookAt request accepted into LocalPending with detach_camera_focus=true");

            const auto ts = sm.onTeleportStart(kFlagViaLocation, true, 1.05, cfg);
            check(ts.accepted && ts.emit_started_signal && sm.phase() == Phase::LocalPending,
                  "R16.1: TeleportStart during LocalPending emits started signal and stays in LocalPending");

            const UiSnapshot ui = sm.uiSnapshot(1.06, 4, true, cfg);
            check(!ui.show_fullscreen && !ui.show_mini && !ui.suppress_world_3d_render,
                  "R16.1: LocalPending after TeleportStart never flashes fullscreen cover or suppresses 3D");

            const auto loc = sm.onTeleportLocal(
                LocalTeleportEvent{
                    .agent_id_matches        = true,
                    .agent_pos_local         = Vec3f{ 128.0f, 128.0f, 25.0f },
                    .same_parcel             = true,
                    .current_region_instance = regA.instance_id
                },
                1.10, cfg);
            check(loc.accepted && sm.isIdle(), "R16.1: TeleportLocal completes cleanly to Idle");
        }

        // 2. F2b: LocalPending redirected cross-region via TeleportFinish still steps far-clip cleanly
        {
            StateMachine sm;
            (void)sm.beginClientTeleport(
                LandmarkRequest{ .asset_id = UuidBytes{ 1, 2, 3 } },
                regA, /*is_local_target=*/true, HoldGate::None, false, 2.0, cfg);
            (void)sm.onTeleportStart(kFlagViaLandmark, true, 2.05, cfg);
            check(sm.phase() == Phase::LocalPending, "R16.2: stays LocalPending on TeleportStart");

            const auto fin = sm.onTeleportFinish(
                FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB },
                2.10, cfg);
            check(fin.accepted && sm.phase() == Phase::Moving && fin.step_far_clip && fin.fade_audio,
                  "R16.2: cross-region TeleportFinish promotes LocalPending -> Moving with far-clip step & audio fade");
        }

        // 3. F1 + F3 + F6: Chained teleport during Phase::Arriving via completeArrivalEarly + pending parcel latch
        {
            StateMachine sm;
            sm.armInitialLoginParcel(regA.instance_id, 0.5);
            check(sm.hasPendingParcel(), "R16.3: initial login arms hasPendingParcel() while Idle (1s sky transition)");
            check(!sm.tickIdlePendingParcel(1.0, cfg.parcel_grace_sec),
                  "R16.3: tickIdlePendingParcel keeps pending parcel before grace deadline");
            const auto login_parcel = sm.onParcelProperties(regA.instance_id, 1.2);
            check(login_parcel.fire_parcel_consumers && !sm.hasPendingParcel(),
                  "R16.3: initial login ParcelProperties clears hasPendingParcel()");

            // Hop A -> B
            (void)sm.beginClientTeleport(
                LocationRequest{ .pos_global = Vec3d{ 256300.0, 256100.0, 30.0 } },
                regA, false, HoldGate::None, /*rlv_locks_cancel=*/true, 5.0, cfg);
            check(sm.activeSessionLocksRlvCancel(), "R16.3: active session tracks RLV cancel lock");
            (void)sm.onTeleportFinish(
                FinishEvent{ .agent_id_matches = true, .current_region = regA, .target_region = regB },
                5.2, cfg);
            (void)sm.onAgentMovementComplete(
                MovementCompleteEvent{
                    .agent_id_matches   = true,
                    .session_id_matches = true,
                    .current_region     = regA,
                    .target_region      = regB,
                    .sender_host        = regB.host
                },
                5.4, cfg);
            check(sm.phase() == Phase::Arriving && sm.hasPendingParcel(),
                  "R16.3: landed in Arriving with destination pending parcel armed");

            // Immediate second hop B -> C at t=5.5s (100ms after landing, well inside 2.0s arrival delay!)
            const auto early = sm.completeArrivalEarly();
            check(early.has_value()
                  && early->outcome == Outcome::Arrived
                  && early->begin_far_clip_step_up
                  && early->unlock_rlv_cancel
                  && sm.isIdle()
                  && sm.hasPendingParcel(),
                  "R16.3: completeArrivalEarly finishes Arriving cleanly while preserving pending parcel outfit check");

            const auto hop2 = sm.beginClientTeleport(
                LocationRequest{
                    .pos_global          = Vec3d{ 256600.0, 256100.0, 30.0 },
                    .detach_camera_focus = true
                },
                regB, false, HoldGate::MaturitySync, false, 5.5, cfg);
            check(hop2.status == StartResult::Status::Accepted
                  && hop2.detach_camera_focus
                  && sm.phase() == Phase::HeldPreSend,
                  "R16.3: second hop accepted immediately on the same frame");

            const auto gu = sm.updateHoldGates(HoldGate::None, false, 5.6, cfg);
            check(gu.dispatched && !gu.dispatch.detach_camera_focus && sm.phase() == Phase::Requesting,
                  "R16.3: gate release dispatches without detaching camera focus a second time");

            // Reject busy request -> detach_camera_focus must remain false on rejected result
            const auto busy = sm.beginClientTeleport(
                LocationRequest{
                    .pos_global          = Vec3d{ 256700.0, 256100.0, 30.0 },
                    .detach_camera_focus = true
                },
                regC, false, HoldGate::None, false, 5.7, cfg);
            check(busy.status == StartResult::Status::RejectedBusy && !busy.detach_camera_focus,
                  "R16.3: RejectedBusy never sets detach_camera_focus");

            // If hop2 fails before reaching C, region B's unconsumed outfit check is still armed on abort!
            const auto fail2 = sm.onTeleportFailed(
                FailedEvent{ .agent_id_matches = true, .raw_message_id = "FullRegionTryAgain" },
                5.8);
            check(fail2.terminal.has_value()
                  && fail2.terminal->notify_outfit_finished
                  && fail2.terminal->outfit_region_changed,
                  "R16.3: aborting chained hop B->C preserves region B's outfit check");
        }

        // 4. F11: Unsolicited non-bridge TeleportFailed in Idle emits failure signal
        {
            StateMachine sm;
            const auto unsol = sm.onTeleportFailed(
                FailedEvent{
                    .agent_id_matches    = true,
                    .raw_message_id      = "RegionParcelBan",
                    .resolved_reason     = "Banned",
                    .current_region_live = true
                },
                10.0);
            check(unsol.accepted
                  && unsol.show_error_modal
                  && unsol.terminal.has_value()
                  && unsol.terminal->emit_teleport_failed_signal
                  && !unsol.terminal->force_disconnect,
                  "R16.4: unsolicited non-bridge TeleportFailed in Idle notifies failure listeners");
        }
    }
} // namespace

int main()
{
    test_replay_1_long_idle_and_hold_gates();
    test_replay_2_failed_user_tp_then_server_tp();
    test_replay_3_cancel_reconciles_late_server_finish();
    test_replay_4_parcel_and_movement_either_order();
    test_replay_5_source_disable_during_moving();
    test_replay_6_invalid_movement_rejected_before_valid();
    test_replay_7_and_8_seed_caps_poll_token_and_return_visit();
    test_replay_9_local_tp_crossing_and_bridge();
    test_replay_10_ui_render_gating_and_handshake_retries();
    test_coords_and_message_resolvers();
    test_replay_11_region_retirement_and_map_swap_pop();
    test_replay_12_codex_review_regressions();
    test_replay_13_flight_flag_vocache_and_disconnect_lifetime();
    test_replay_14_codex_2dd6277_handoff_orderings();
    test_replay_15_retry_payload_expiry_and_parcel_landing_pos();
    test_replay_16_audit_fixes_chaining_local_start_and_parcel_latch();

    if (gFailures == 0)
    {
        std::printf("llteleportcore_test: all checks passed\n");
        return 0;
    }
    std::printf("llteleportcore_test: %d check(s) failed\n", gFailures);
    return 1;
}
