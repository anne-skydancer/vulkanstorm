// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Viewer-facing teleport orchestrator bridging UDP/EventQueue message handlers,
// RLVa, outfit attachment gates, parcel readiness, and progress UI onto the pure
// C++20 vkstorm::teleport::StateMachine.

#ifndef VKSTORM_LLTELEPORTCONTROLLER_H
#define VKSTORM_LLTELEPORTCONTROLLER_H

#include "teleport/teleport_core.h"

#include "llagent.h"

class LLHost;
class LLMessageSystem;
class LLUUID;
class LLVector3;
class LLVector3d;
class LLViewerRegion;

namespace vkstorm::teleport
{
    class Controller
    {
    public:
        [[nodiscard]] static Controller& instance() noexcept;

        Controller(const Controller&)            = delete;
        Controller& operator=(const Controller&) = delete;

        void reset() noexcept;

        // Client-initiated teleport requests
        void requestViaLocation(const LLVector3d& pos_global);
        void requestViaLocationLookAt(const LLVector3d& pos_global, const LLVector3& look_at);
        void requestDirectRegionLocation(U64 region_handle, const LLVector3& pos_local, const LLVector3& look_at);
        void requestViaLandmark(const LLUUID& landmark_asset_id);
        void requestViaLure(const LLUUID& lure_id, bool godlike);

        void cancel();

        [[nodiscard]] bool hasRestartableFailedRequest() const noexcept
        {
            return mCore.hasRestartableFailedRequest();
        }
        void restartFailedRequest();
        void clearRestartableFailedRequest() noexcept
        {
            mCore.clearRestartableFailedRequest();
        }

        [[nodiscard]] bool hasHeldTeleport() const noexcept
        {
            return mCore.isHeldPreSend();
        }
        void resumeHeldTeleport();

        void onMaturitySyncSuccess();
        void onMaturitySyncError();

        // Protocol & world event handlers
        void handleTeleportStart(LLMessageSystem* msg);
        void handleTeleportProgress(LLMessageSystem* msg);
        void handleTeleportFinish(LLMessageSystem* msg);
        void handleAgentMovementComplete(LLMessageSystem* msg);
        void handleTeleportLocal(LLMessageSystem* msg);
        void handleTeleportFailed(LLMessageSystem* msg);

        void onInitialLoginRegionAssigned(const LLViewerRegion* regionp) noexcept;
        void onAgentParcelPropertiesReceived(const LLHost& sender_host, const LLVector3d& arrival_pos);
        [[nodiscard]] bool isActiveTargetRegion(const LLViewerRegion* regionp) const noexcept;
        [[nodiscard]] bool revalidateTargetRegion(const LLViewerRegion* replacement) noexcept;
        [[nodiscard]] DisableRegionActions::Kind onRegionDisabled(const LLViewerRegion* regionp);

        // Main-loop tick (runs every frame regardless of minimization/rendering) & read-only display sync
        void tickMainLoop();
        void syncProgressUi(bool window_minimized);
        void noteDestinationFrameRendered() noexcept;

        // State queries
        [[nodiscard]] Phase phase() const noexcept { return mCore.phase(); }
        [[nodiscard]] LLAgent::ETeleportState legacyTeleportState() const noexcept;
        [[nodiscard]] const UiSnapshot& uiSnapshot() const noexcept { return mUiSnapshot; }
        [[nodiscard]] bool allowsAgentUpdate() const noexcept { return mCore.allowsAgentUpdate(); }
        [[nodiscard]] bool blocksWorldInput() const noexcept { return mUiSnapshot.blocks_world_input; }
        [[nodiscard]] bool suppressWorld3DRender() const noexcept { return mUiSnapshot.suppress_world_3d_render; }
        [[nodiscard]] bool fadesAudio() const noexcept { return mUiSnapshot.fades_audio; }
        [[nodiscard]] bool isNonLocalActive() const noexcept
        {
            return mCore.phase() != Phase::Idle && mCore.phase() != Phase::LocalPending;
        }
        [[nodiscard]] bool hasPendingParcelArrival() const noexcept
        {
            return mCore.hasPendingParcel();
        }
        [[nodiscard]] bool keepsCameraLookAt() const noexcept { return mCore.keepsCameraLookAt(); }
        [[nodiscard]] double committedRegionChangeStartSec() const noexcept
        {
            return mCore.committedRegionChangeStartSec();
        }
        [[nodiscard]] bool isWithinPostArrivalKillGuard(double guard_window_sec) const noexcept;

    private:
        struct QueuedClientRequest
        {
            RequestPayload payload          = ServerInitiatedRequest{};
            bool           is_local_target  = false;
            bool           rlv_locks_cancel = false;
        };

        struct CachedProgressMessages
        {
            std::size_t source_size    = 0;
            bool        initialized    = false;
            std::string pending        = "Teleport pending...";
            std::string outfit_pending = "Waiting for outfit attachments...";
            std::string requesting     = "Requesting teleport...";
            std::string contacting     = "Contacting new region...";
            std::string arriving       = "Arriving...";
        };

        Controller() = default;

        [[nodiscard]] Config buildConfig() const;
        [[nodiscard]] static RegionIdentity makeRegionIdentity(const LLViewerRegion* regionp) noexcept;
        [[nodiscard]] static bool recomputeIsLocalTarget(
            const RequestPayload& payload,
            const RegionIdentity& current,
            bool fallback_is_local);
        [[nodiscard]] HoldGate evaluateActiveHoldGates(bool is_local_target, bool arm_outfit_hold) const;
        [[nodiscard]] static bool rlvAllowsCancel() noexcept;
        [[nodiscard]] static int currentAttachmentCount() noexcept;

        void startPayload(RequestPayload payload, bool is_local_target, bool rlv_locks_cancel);
        void clearQueuedClientRequest(bool unlock_rlv_if_needed) noexcept;
        void drainQueuedClientRequest();
        void applyStartResult(const StartResult& sr);
        void applyCommonTeleportPreparation();
        void sendWirePayload(const RequestPayload& payload, bool send_lsl_bridge_local);
        static void sendDestinationHandshake(const HostEndpoint& host, bool enable_circuit);
        void applyTerminalActions(const TerminalActions& term, bool allow_queue_drain = true);
        void applyParcelArrival(
            bool notify_outfit_finished,
            bool emit_chat_separator,
            bool region_changed,
            bool same_parcel_local,
            bool within_region_local,
            const LLVector3d& arrival_pos);
        void refreshUiSnapshot(const Config& cfg);

        StateMachine                       mCore{};
        UiSnapshot                         mUiSnapshot{};
        std::optional<QueuedClientRequest> mQueuedClientRequest{};
        mutable CachedProgressMessages     mCachedMessages{};
        bool                               mWasShowingProgress    = false;
        bool                               mWasShowingFullscreen  = false;
        bool                               mDrainingQueuedRequest = false;
    };
} // namespace vkstorm::teleport

using LLTeleportController = vkstorm::teleport::Controller;

#endif // VKSTORM_LLTELEPORTCONTROLLER_H
