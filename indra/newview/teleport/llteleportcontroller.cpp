// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "llviewerprecompiledheaders.h"

#include "teleport/llteleportcontroller.h"

#include "teleport/teleport_coords.h"

#include "fscommon.h"
#include "fsdata.h"
#include "fslslbridge.h"
#include "llagentcamera.h"
#include "llagentui.h"
#include "llappviewer.h"
#include "llattachmentsmgr.h"
#include "llcachename.h"
#include "llfirstuse.h"
#include "llfloaterreg.h"
#include "llhudeffecttrail.h"
#include "llhudmanager.h"
#include "lllandmark.h"
#include "lllandmarklist.h"
#include "llnotificationsutil.h"
#include "llperfstats.h"
#include "llpresetsmanager.h"
#include "llprogressview.h"
#include "llregionhandle.h"
#include "llsdserialize.h"
#include "llslurl.h"
#include "llstartup.h"
#include "llteleportflags.h"
#include "lltimer.h"
#include "lltracker.h"
#include "lltrans.h"
#include "lluiusage.h"
#include "llvieweraudio.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerdisplay.h"
#include "llviewerjoystick.h"
#include "llviewermediafocus.h"
#include "llviewermessage.h"
#include "llviewernetwork.h"
#include "llviewerobjectlist.h"
#include "llviewerparcelmgr.h"
#include "llviewerregion.h"
#include "llviewerstats.h"
#include "llviewertexturelist.h"
#include "llviewerthrottle.h"
#include "llviewerwindow.h"
#include "llvoavatarself.h"
#include "llvoiceclient.h"
#include "llwindow.h"
#include "llworld.h"
#include "llworldmap.h"
#include "pipeline.h"
#include "rlvactions.h"
#include "rlvhandler.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <sstream>

extern bool gShiftFrame;

namespace vkstorm::teleport
{
    static_assert(kFlagDefault         == TELEPORT_FLAGS_DEFAULT);
    static_assert(kFlagSetHomeToTarget == TELEPORT_FLAGS_SET_HOME_TO_TARGET);
    static_assert(kFlagSetLastToTarget == TELEPORT_FLAGS_SET_LAST_TO_TARGET);
    static_assert(kFlagViaLure         == TELEPORT_FLAGS_VIA_LURE);
    static_assert(kFlagViaLandmark     == TELEPORT_FLAGS_VIA_LANDMARK);
    static_assert(kFlagViaLocation     == TELEPORT_FLAGS_VIA_LOCATION);
    static_assert(kFlagViaHome         == TELEPORT_FLAGS_VIA_HOME);
    static_assert(kFlagViaTelehub      == TELEPORT_FLAGS_VIA_TELEHUB);
    static_assert(kFlagViaLogin        == TELEPORT_FLAGS_VIA_LOGIN);
    static_assert(kFlagViaGodlikeLure  == TELEPORT_FLAGS_VIA_GODLIKE_LURE);
    static_assert(kFlagGodlike         == TELEPORT_FLAGS_GODLIKE);
    static_assert(kFlag911             == TELEPORT_FLAGS_911);
    static_assert(kFlagDisableCancel   == TELEPORT_FLAGS_DISABLE_CANCEL);
    static_assert(kFlagViaRegionId     == TELEPORT_FLAGS_VIA_REGION_ID);
    static_assert(kFlagIsFlying        == TELEPORT_FLAGS_IS_FLYING);
    static_assert(kFlagShowResetHome   == TELEPORT_FLAGS_SHOW_RESET_HOME);
    static_assert(kFlagForceRedirect   == TELEPORT_FLAGS_FORCE_REDIRECT);
    static_assert(kFlagViaGlobalCoords == TELEPORT_FLAGS_VIA_GLOBAL_COORDS);
    static_assert(kFlagWithinRegion    == TELEPORT_FLAGS_WITHIN_REGION);

    namespace
    {
        constexpr F32 kTeleportExpiryBaseSec          = 15.0f;
        constexpr F32 kTeleportExpiryPerAttachmentSec = 3.0f;

        [[nodiscard]] UuidBytes uuidToBytes(const LLUUID& id) noexcept
        {
            UuidBytes out{};
            std::copy_n(id.mData, out.size(), out.begin());
            return out;
        }

        [[nodiscard]] LLUUID bytesToUuid(const UuidBytes& bytes) noexcept
        {
            LLUUID id;
            std::copy_n(bytes.begin(), bytes.size(), id.mData);
            return id;
        }

        [[nodiscard]] Vec3d toVec3d(const LLVector3d& v) noexcept
        {
            return Vec3d{ v.mdV[VX], v.mdV[VY], v.mdV[VZ] };
        }

        [[nodiscard]] LLVector3d toLLVector3d(Vec3d v) noexcept
        {
            return LLVector3d(v.x, v.y, v.z);
        }

        [[nodiscard]] Vec3f toVec3f(const LLVector3& v) noexcept
        {
            return Vec3f{ v.mV[VX], v.mV[VY], v.mV[VZ] };
        }

        [[nodiscard]] LLVector3 toLLVector3(Vec3f v) noexcept
        {
            return LLVector3(v.x, v.y, v.z);
        }

        [[nodiscard]] std::optional<RegionMapTile> lookupKnownMapTile(Vec3d pos_global)
        {
            const U64 tile_handle = quantizeRegionHandle256(pos_global);
            if (LLSimInfo* info = LLWorldMap::getInstance()->simInfoFromHandle(tile_handle))
            {
                return RegionMapTile{
                    .handle        = info->getHandle(),
                    .origin_global = toVec3d(info->getGlobalOrigin()),
                    .width_m       = static_cast<float>(info->getSizeX())
                };
            }
            return std::nullopt;
        }

        void spawnTeleportSpiralEffect(const LLVector3d& global_pos)
        {
            auto* effectp = static_cast<LLHUDEffectSpiral*>(
                LLHUDManager::getInstance()->createViewerEffect(LLHUDObject::LL_HUD_EFFECT_POINT, true));
            if (effectp)
            {
                effectp->setPositionGlobal(global_pos);
                effectp->setColor(LLColor4U(gAgent.getEffectColor()));
                LLHUDManager::getInstance()->sendEffects();
            }
        }
    } // namespace

    Controller& Controller::instance() noexcept
    {
        static Controller sInstance;
        return sInstance;
    }

    void Controller::reset() noexcept
    {
        clearQueuedClientRequest(/*unlock_rlv_if_needed=*/true);
        mCore.reset();
        mUiSnapshot            = UiSnapshot{};
        mWasShowingProgress    = false;
        mWasShowingFullscreen  = false;
        mDrainingQueuedRequest = false;
        gTeleportDisplay       = false;
    }

    Config Controller::buildConfig() const
    {
        static LLCachedControl<F32>  arrival_delay(gSavedSettings, "TeleportArrivalDelay", 2.0f);
        static LLCachedControl<bool> disable_tp_screens(gSavedSettings, "FSDisableTeleportScreens", false);
        static LLCachedControl<bool> always_show_cancel(gSavedSettings, "FSAlwaysShowTPCancel", false);
        static LLCachedControl<bool> far_clip_stepping(gSavedSettings, "FSRenderFarClipStepping", false);
        static LLCachedControl<F32>  render_far_clip(gSavedSettings, "RenderFarClip", 128.0f);
        static LLCachedControl<bool> fly_after_tp(gSavedSettings, "FSFlyAfterTeleport", false);
        static LLCachedControl<bool> reset_cam_on_tp(gSavedSettings, "FSResetCameraOnTP", false);

        Config cfg{};
        cfg.base_expiry_sec           = kTeleportExpiryBaseSec;
        cfg.per_attachment_expiry_sec = kTeleportExpiryPerAttachmentSec;
        cfg.arrival_delay_sec         = std::max(0.0f, arrival_delay());
        cfg.disable_teleport_screens  = disable_tp_screens();
        cfg.always_show_cancel        = always_show_cancel();
        cfg.far_clip_stepping_enabled = far_clip_stepping();
        cfg.current_far_clip_m        = render_far_clip();
        cfg.stepped_far_clip_m        = 32.0f;
        cfg.lsl_bridge_available      = FSLSLBridge::instance().canUseBridge();
        cfg.fly_after_teleport        = fly_after_tp();
        cfg.reset_camera_on_tp        = reset_cam_on_tp();

        const std::size_t map_size = LLAgent::sTeleportProgressMessages.size();
        if (!mCachedMessages.initialized || mCachedMessages.source_size != map_size)
        {
            const auto lookup_msg = [](const char* key, const char* fallback) -> std::string
            {
                const auto it = LLAgent::sTeleportProgressMessages.find(key);
                if (it != LLAgent::sTeleportProgressMessages.end() && !it->second.empty())
                {
                    return it->second;
                }
                return fallback;
            };

            mCachedMessages.pending        = lookup_msg("pending", "Teleport pending...");
            mCachedMessages.outfit_pending = lookup_msg("outfit_pending", mCachedMessages.pending.c_str());
            mCachedMessages.requesting     = lookup_msg("requesting", "Requesting teleport...");
            mCachedMessages.contacting     = lookup_msg("contacting", "Contacting new region...");
            mCachedMessages.arriving       = lookup_msg("arriving", "Arriving...");
            mCachedMessages.source_size    = map_size;
            mCachedMessages.initialized    = (map_size > 0);
        }

        cfg.msg_pending        = mCachedMessages.pending;
        cfg.msg_outfit_pending = mCachedMessages.outfit_pending;
        cfg.msg_requesting     = mCachedMessages.requesting;
        cfg.msg_contacting     = mCachedMessages.contacting;
        cfg.msg_arriving       = mCachedMessages.arriving;
        return cfg;
    }

    RegionIdentity Controller::makeRegionIdentity(const LLViewerRegion* regionp) noexcept
    {
        if (!regionp)
        {
            return {};
        }
        return RegionIdentity{
            .instance_id   = regionp->getRegionInstanceId(),
            .handle        = regionp->getHandle(),
            .host          = HostEndpoint{
                .ip   = regionp->getHost().getAddress(),
                .port = static_cast<std::uint16_t>(regionp->getHost().getPort())
            },
            .origin_global = toVec3d(regionp->getOriginGlobal()),
            .width_m       = regionp->getWidth()
        };
    }

    HoldGate Controller::evaluateActiveHoldGates(bool is_local_target, bool arm_outfit_hold) const
    {
        HoldGate gates = HoldGate::None;
        if (!gAgent.isMaturityPreferenceSyncedWithServer())
        {
            gates = gates | HoldGate::MaturitySync;
        }
        if (!is_local_target)
        {
            const bool should_check_outfit = arm_outfit_hold
                || hasGate(mCore.holdGates(), HoldGate::OutfitAttaching)
                || LLAttachmentsMgr::instance().isGateHolding();
            const bool outfit_holding = should_check_outfit
                ? LLAttachmentsMgr::instance().holdTeleport()
                : false;
            if (outfit_holding)
            {
                gates = gates | HoldGate::OutfitAttaching;
            }
        }
        return gates;
    }

    bool Controller::rlvAllowsCancel() noexcept
    {
        return !rlv_handler_t::isEnabled() || gRlvHandler.getCanCancelTp();
    }

    int Controller::currentAttachmentCount() noexcept
    {
        return isAgentAvatarValid() ? gAgentAvatarp->getAttachmentCount() : 0;
    }

    LLAgent::ETeleportState Controller::legacyTeleportState() const noexcept
    {
        switch (mCore.phase())
        {
            case Phase::Idle:         return LLAgent::TELEPORT_NONE;
            case Phase::HeldPreSend:  return LLAgent::TELEPORT_PENDING;
            case Phase::Requesting:   return LLAgent::TELEPORT_REQUESTED;
            case Phase::LocalPending: return LLAgent::TELEPORT_LOCAL;
            case Phase::Moving:       return LLAgent::TELEPORT_MOVING;
            case Phase::Arriving:     return LLAgent::TELEPORT_ARRIVING;
        }
        return LLAgent::TELEPORT_NONE;
    }

    bool Controller::isWithinPostArrivalKillGuard(double guard_window_sec) const noexcept
    {
        return mCore.isWithinPostArrivalKillGuard(LLTimer::getTotalSeconds(), guard_window_sec);
    }

    void Controller::requestViaLocation(const LLVector3d& pos_global)
    {
        bool rlv_locks_cancel = false;
        if (RlvActions::isRlvEnabled() && !RlvUtil::isForceTp())
        {
            if (LLStartUp::getStartupState() < STATE_STARTED)
            {
                return;
            }
            const bool allowed = RlvActions::isLocalTp(pos_global)
                ? RlvActions::canTeleportToLocal(pos_global)
                : RlvActions::canTeleportToLocation();
            if (!allowed)
            {
                RlvUtil::notifyBlocked(RlvStringKeys::Blocked::Teleport);
                return;
            }
            if (gRlvHandler.getCurrentCommand()
                && RLV_BHVR_TPTO == gRlvHandler.getCurrentCommand()->getBehaviourType())
            {
                gRlvHandler.setCanCancelTp(false);
                rlv_locks_cancel = true;
            }
        }

        const RegionIdentity current = makeRegionIdentity(gAgent.getRegion());
        const Vec3d pos_d            = toVec3d(pos_global);
        const ResolvedTargetCoords resolved = resolveTargetCoordinates(pos_d, current, lookupKnownMapTile(pos_d));

        startPayload(
            LocationRequest{
                .pos_global          = pos_d,
                .keep_camera_look_at = false
            },
            resolved.is_local,
            rlv_locks_cancel);
    }

    void Controller::requestViaLocationLookAt(const LLVector3d& pos_global, const LLVector3& look_at)
    {
        bool rlv_locks_cancel = false;
        if (RlvActions::isRlvEnabled() && !RlvUtil::isForceTp())
        {
            if (LLStartUp::getStartupState() < STATE_STARTED)
            {
                return;
            }
            const bool allowed = RlvActions::isLocalTp(pos_global)
                ? RlvActions::canTeleportToLocal(pos_global)
                : RlvActions::canTeleportToLocation();
            if (!allowed)
            {
                RlvUtil::notifyBlocked(RlvStringKeys::Blocked::Teleport);
                return;
            }
            if (gRlvHandler.getCurrentCommand()
                && RLV_BHVR_TPTO == gRlvHandler.getCurrentCommand()->getBehaviourType())
            {
                gRlvHandler.setCanCancelTp(false);
                rlv_locks_cancel = true;
            }
        }

        const bool keep_look_at = look_at.isExactlyZero();
        const LLVector3 effective_look_at = keep_look_at
            ? LLViewerCamera::getInstance()->getAtAxis()
            : look_at;

        const RegionIdentity current = makeRegionIdentity(gAgent.getRegion());
        const Vec3d pos_d            = toVec3d(pos_global);
        const ResolvedTargetCoords resolved = resolveTargetCoordinates(pos_d, current, lookupKnownMapTile(pos_d));

        startPayload(
            LocationRequest{
                .pos_global          = pos_d,
                .explicit_look_at    = toVec3f(effective_look_at),
                .keep_camera_look_at = keep_look_at,
                .detach_camera_focus = true
            },
            resolved.is_local,
            rlv_locks_cancel);
    }

    void Controller::requestDirectRegionLocation(U64 region_handle, const LLVector3& pos_local, const LLVector3& look_at)
    {
        const LLViewerRegion* regionp = gAgent.getRegion();
        if (!regionp)
        {
            return;
        }
        const bool is_local = (region_handle == regionp->getHandle());
        const LLVector3d origin = is_local ? regionp->getOriginGlobal() : from_region_handle(region_handle);
        const LLVector3d pos_global = origin + LLVector3d(pos_local);

        startPayload(
            LocationRequest{
                .pos_global             = toVec3d(pos_global),
                .explicit_region_handle = region_handle,
                .explicit_pos_local     = toVec3f(pos_local),
                .explicit_look_at       = toVec3f(look_at),
                .keep_camera_look_at    = false
            },
            is_local,
            /*rlv_locks_cancel=*/false);
    }

    void Controller::requestViaLandmark(const LLUUID& landmark_asset_id)
    {
        if (RlvActions::isRlvEnabled() && LLStartUp::getStartupState() < STATE_STARTED)
        {
            return;
        }

        if (rlv_handler_t::isEnabled()
            && ((landmark_asset_id.notNull()
                    ? gRlvHandler.hasBehaviour(RLV_BHVR_TPLM)
                    : (gRlvHandler.hasBehaviour(RLV_BHVR_TPLM) && gRlvHandler.hasBehaviour(RLV_BHVR_TPLOC)))
                || (gRlvHandler.hasBehaviour(RLV_BHVR_UNSIT) && isAgentAvatarValid() && gAgentAvatarp->isSitting())))
        {
            RlvUtil::notifyBlocked(RlvStringKeys::Blocked::Teleport);
            return;
        }

        if (landmark_asset_id.isNull())
        {
            gAgentCamera.resetView();
            gAgent.stopTyping();
        }

        const RegionIdentity current = makeRegionIdentity(gAgent.getRegion());
        bool is_local = false;
        std::optional<Vec3d> known_pos;
        if (landmark_asset_id.notNull())
        {
            if (LLLandmark* landmark = gLandmarkList.getAsset(landmark_asset_id, nullptr))
            {
                LLVector3d lm_global;
                if (landmark->getGlobalPos(lm_global))
                {
                    known_pos = toVec3d(lm_global);
                    is_local  = resolveTargetCoordinates(*known_pos, current, lookupKnownMapTile(*known_pos)).is_local;
                }
            }
        }

        startPayload(
            LandmarkRequest{
                .asset_id         = uuidToBytes(landmark_asset_id),
                .is_home          = landmark_asset_id.isNull(),
                .known_global_pos = known_pos
            },
            is_local,
            /*rlv_locks_cancel=*/false);
    }

    void Controller::requestViaLure(const LLUUID& lure_id, bool godlike)
    {
        startPayload(
            LureRequest{
                .lure_id = uuidToBytes(lure_id),
                .godlike = godlike
            },
            /*is_local_target=*/false,
            /*rlv_locks_cancel=*/false);
    }

    bool Controller::recomputeIsLocalTarget(
        const RequestPayload& payload,
        const RegionIdentity& current,
        bool fallback_is_local)
    {
        if (!current.valid())
        {
            return false;
        }
        if (const auto* loc = std::get_if<LocationRequest>(&payload))
        {
            if (loc->explicit_region_handle.has_value())
            {
                return *loc->explicit_region_handle == current.handle;
            }
            return resolveTargetCoordinates(loc->pos_global, current, lookupKnownMapTile(loc->pos_global)).is_local;
        }
        if (const auto* lm = std::get_if<LandmarkRequest>(&payload))
        {
            if (lm->known_global_pos.has_value())
            {
                return resolveTargetCoordinates(*lm->known_global_pos, current, lookupKnownMapTile(*lm->known_global_pos)).is_local;
            }
            return false;
        }
        if (std::holds_alternative<LureRequest>(payload) || std::holds_alternative<ServerInitiatedRequest>(payload))
        {
            return false;
        }
        return fallback_is_local;
    }

    void Controller::clearQueuedClientRequest(bool unlock_rlv_if_needed) noexcept
    {
        if (!mQueuedClientRequest.has_value())
        {
            return;
        }
        const bool had_rlv_lock = mQueuedClientRequest->rlv_locks_cancel;
        mQueuedClientRequest.reset();
        if (unlock_rlv_if_needed
            && had_rlv_lock
            && !mCore.activeSessionLocksRlvCancel()
            && rlv_handler_t::isEnabled())
        {
            gRlvHandler.setCanCancelTp(true);
        }
    }

    void Controller::drainQueuedClientRequest()
    {
        if (mDrainingQueuedRequest
            || !mQueuedClientRequest.has_value()
            || !mCore.isIdle()
            || gDisconnected
            || gDoDisconnect)
        {
            return;
        }

        mDrainingQueuedRequest = true;
        QueuedClientRequest next = std::move(*mQueuedClientRequest);
        mQueuedClientRequest.reset();

        const RegionIdentity current = makeRegionIdentity(gAgent.getRegion());
        const bool is_local = recomputeIsLocalTarget(next.payload, current, next.is_local_target);
        LL_INFOS("Teleport") << "Dispatching queued teleport request now that previous session finished" << LL_ENDL;
        startPayload(std::move(next.payload), is_local, next.rlv_locks_cancel);
        mDrainingQueuedRequest = false;
    }

    void Controller::startPayload(RequestPayload payload, bool is_local_target, bool rlv_locks_cancel)
    {
        RegionIdentity current = makeRegionIdentity(gAgent.getRegion());
        if (!current.valid())
        {
            if (rlv_locks_cancel
                && !mCore.activeSessionLocksRlvCancel()
                && !(mQueuedClientRequest.has_value() && mQueuedClientRequest->rlv_locks_cancel)
                && rlv_handler_t::isEnabled())
            {
                gRlvHandler.setCanCancelTp(true);
            }
            LL_WARNS("Teleport") << "Cannot initiate teleport: current agent region is null" << LL_ENDL;
            return;
        }

        // If the previous destination arrival is already committed (Phase::Arriving post-landing delay),
        // complete Arriving immediately so rapid hops and RLV @tpto chains proceed on the same frame.
        if (mCore.phase() == Phase::Arriving)
        {
            if (const auto early_term = mCore.completeArrivalEarly())
            {
                applyTerminalActions(*early_term, /*allow_queue_drain=*/false);
            }
            current = makeRegionIdentity(gAgent.getRegion());
            if (!current.valid() || gDisconnected || gDoDisconnect)
            {
                if (rlv_locks_cancel && !mCore.activeSessionLocksRlvCancel() && rlv_handler_t::isEnabled())
                {
                    gRlvHandler.setCanCancelTp(true);
                }
                return;
            }
            is_local_target = recomputeIsLocalTarget(payload, current, is_local_target);
        }

        // If another session is still in flight (HeldPreSend, LocalPending, Requesting, or Moving),
        // retain the latest client request in a single pending slot and dispatch it upon reaching Idle.
        if (!mCore.isIdle())
        {
            if (mQueuedClientRequest.has_value()
                && mQueuedClientRequest->rlv_locks_cancel
                && !rlv_locks_cancel
                && !mCore.activeSessionLocksRlvCancel()
                && rlv_handler_t::isEnabled())
            {
                gRlvHandler.setCanCancelTp(true);
            }
            mQueuedClientRequest = QueuedClientRequest{
                .payload          = std::move(payload),
                .is_local_target  = is_local_target,
                .rlv_locks_cancel = rlv_locks_cancel
            };
            LL_INFOS("Teleport") << "Queuing overlapping teleport request while session "
                                 << mCore.activeSessionId() << " is in phase " << phaseName(mCore.phase()) << LL_ENDL;
            return;
        }

        LLUIUsage::instance().logCommand("Agent.StartTeleportRequest");
        const Config cfg      = buildConfig();
        const HoldGate gates  = evaluateActiveHoldGates(is_local_target, /*arm_outfit_hold=*/true);
        const StartResult res = mCore.beginClientTeleport(
            std::move(payload),
            current,
            is_local_target,
            gates,
            rlv_locks_cancel,
            LLTimer::getTotalSeconds(),
            cfg);

        if (res.status != StartResult::Status::Accepted)
        {
            if (rlv_locks_cancel
                && !(mQueuedClientRequest.has_value() && mQueuedClientRequest->rlv_locks_cancel)
                && rlv_handler_t::isEnabled())
            {
                gRlvHandler.setCanCancelTp(true);
            }
            return;
        }

        applyStartResult(res);
    }

    void Controller::restartFailedRequest()
    {
        auto retry = mCore.takeRestartableFailedRequest();
        if (!retry.has_value())
        {
            return;
        }

        const RegionIdentity current = makeRegionIdentity(gAgent.getRegion());
        const bool is_local          = recomputeIsLocalTarget(*retry, current, false);

        LL_INFOS("Teleport") << "Restarting previously failed teleport request." << LL_ENDL;
        startPayload(std::move(*retry), is_local, /*rlv_locks_cancel=*/false);
    }

    void Controller::resumeHeldTeleport()
    {
        if (!mCore.isHeldPreSend())
        {
            return;
        }
        const Config cfg      = buildConfig();
        const HoldGate gates  = evaluateActiveHoldGates(mCore.isHeldLocalTarget(), /*arm_outfit_hold=*/false);
        const auto gu         = mCore.updateHoldGates(gates, /*gate_failed=*/false, LLTimer::getTotalSeconds(), cfg);
        if (gu.dispatched)
        {
            applyStartResult(gu.dispatch);
        }
        else
        {
            refreshUiSnapshot(cfg);
            syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
        }
    }

    void Controller::onMaturitySyncSuccess()
    {
        resumeHeldTeleport();
    }

    void Controller::onMaturitySyncError()
    {
        if (!mCore.isHeldPreSend())
        {
            return;
        }
        LL_WARNS("Teleport") << "Aborting held teleport due to preferred maturity sync error" << LL_ENDL;
        const Config cfg = buildConfig();
        const auto gu    = mCore.updateHoldGates(HoldGate::MaturitySync, /*gate_failed=*/true, LLTimer::getTotalSeconds(), cfg);
        if (gu.aborted.has_value())
        {
            applyTerminalActions(*gu.aborted);
        }
    }

    void Controller::cancel()
    {
        LL_INFOS("Teleport") << "User requested teleport cancel in phase " << phaseName(mCore.phase()) << LL_ENDL;
        clearQueuedClientRequest(/*unlock_rlv_if_needed=*/true);
        if (const auto term = mCore.cancelTeleport(LLTimer::getTotalSeconds()))
        {
            applyTerminalActions(*term, /*allow_queue_drain=*/false);
        }
    }

    void Controller::applyCommonTeleportPreparation()
    {
        if (isAgentAvatarValid() && gAgentAvatarp->getParent() && gAgentAvatarp->isSitting())
        {
            gAgentAvatarp->getOffObject();
        }

        if (!gSavedSettings.getBOOL("FSDoNotHideMapOnTeleport"))
        {
            LLFloaterReg::hideInstance("world_map");
        }
        LLFloaterReg::hideInstance("about_land");
        LLFloaterReg::hideInstance("region_info");
        if (gSavedSettings.getBOOL("FreezeTime"))
        {
            LLFloaterReg::hideInstance("snapshot");
        }

        LLViewerParcelMgr::getInstance()->deselectLand();
        LLViewerMediaFocus::getInstance()->clearFocus();
        gAgentCamera.resetView(false);
        LLVOAvatar::resetEarlyAppearanceList();
        add(LLStatViewer::TELEPORT, 1);
        make_ui_sound("UISndTeleportOut");
        gObjectList.resetDerenderList();
    }

    void Controller::applyStartResult(const StartResult& sr)
    {
        if (sr.detach_camera_focus && !gAgentCamera.isfollowCamLocked())
        {
            gAgentCamera.setFocusOnAvatar(false, ANIMATE);
        }

        if (sr.hide_voice && LLVoiceClient::instanceExists())
        {
            LLVoiceClient::getInstance()->setHidden(true);
        }

        if (sr.prepare_common_tp)
        {
            applyCommonTeleportPreparation();
        }

        if (sr.step_far_clip)
        {
            LLPresetsManager::instance().setIsDrawDistanceSteppingActive(true);
            if (gSavedDrawDistance < sr.saved_far_clip_m)
            {
                gSavedDrawDistance = sr.saved_far_clip_m;
            }
            gSavedSettings.setF32("FSSavedRenderFarClip", gSavedDrawDistance);
            gSavedSettings.setF32("RenderFarClip", sr.stepped_far_clip_m);
            gLastDrawDistanceStep = sr.stepped_far_clip_m;
        }

        if (sr.reset_mouselook_fov && gAgentCamera.cameraMouselook())
        {
            LLViewerCamera::instance().setDefaultFOV(DEFAULT_FIELD_OF_VIEW);
            if (gSavedSettings.getBOOL("FSResetCameraOnTP"))
            {
                gSavedSettings.setF32("CameraAngle", LLViewerCamera::instance().getView());
            }
            LLVector3 ml_fov = gSavedSettings.getVector3("_NACL_MLFovValues");
            ml_fov.mV[VZ]    = 0.0f;
            gSavedSettings.setVector3("_NACL_MLFovValues", ml_fov);
        }

        if (sr.select_next_motd)
        {
            FSData::instance().selectNextMOTD();
            if (gViewerWindow)
            {
                gViewerWindow->setProgressMessage(gAgent.mMOTD);
            }
        }

        if (sr.send_wire_request_now && sr.wire_payload.has_value())
        {
            sendWirePayload(*sr.wire_payload, sr.send_lsl_bridge_local);
        }

        const Config cfg = buildConfig();
        refreshUiSnapshot(cfg);
        syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
    }

    void Controller::sendWirePayload(const RequestPayload& payload, bool send_lsl_bridge_local)
    {
        LLViewerRegion* regionp = gAgent.getRegion();
        if (!regionp || !gMessageSystem)
        {
            return;
        }

        if (const auto* loc = std::get_if<LocationRequest>(&payload))
        {
            U64 target_handle = 0;
            LLVector3 pos_local;
            if (loc->explicit_region_handle.has_value() && loc->explicit_pos_local.has_value())
            {
                target_handle = *loc->explicit_region_handle;
                pos_local     = toLLVector3(*loc->explicit_pos_local);
            }
            else
            {
                const RegionIdentity current = makeRegionIdentity(regionp);
                const ResolvedTargetCoords resolved = resolveTargetCoordinates(
                    loc->pos_global,
                    current,
                    lookupKnownMapTile(loc->pos_global));
                target_handle = resolved.target_handle;
                pos_local     = toLLVector3(resolved.pos_local);
            }

            LLVector3 look_at = pos_local;
            look_at.mV[VX] += 1.0f;
            if (loc->explicit_look_at.has_value())
            {
                look_at = toLLVector3(*loc->explicit_look_at);
            }

            LL_INFOS("Teleport") << "Sending TeleportLocationRequest to handle " << target_handle
                                 << " local " << pos_local << LL_ENDL;
            LLMessageSystem* msg = gMessageSystem;
            msg->newMessageFast(_PREHASH_TeleportLocationRequest);
            msg->nextBlockFast(_PREHASH_AgentData);
            msg->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
            msg->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
            msg->nextBlockFast(_PREHASH_Info);
            msg->addU64Fast(_PREHASH_RegionHandle, target_handle);
            msg->addVector3Fast(_PREHASH_Position, pos_local);
            msg->addVector3Fast(_PREHASH_LookAt, look_at);
            gAgent.sendReliableMessage();

            if (send_lsl_bridge_local && FSLSLBridge::instance().canUseBridge())
            {
                gAgent.teleportBridgeLocal(pos_local);
            }
        }
        else if (const auto* lm = std::get_if<LandmarkRequest>(&payload))
        {
            const LLUUID asset_id = bytesToUuid(lm->asset_id);
            LL_INFOS("Teleport") << "Sending TeleportLandmarkRequest for landmark " << asset_id << LL_ENDL;
            LLMessageSystem* msg = gMessageSystem;
            msg->newMessageFast(_PREHASH_TeleportLandmarkRequest);
            msg->nextBlockFast(_PREHASH_Info);
            msg->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
            msg->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
            msg->addUUIDFast(_PREHASH_LandmarkID, asset_id);
            gAgent.sendReliableMessage();
        }
        else if (const auto* lure = std::get_if<LureRequest>(&payload))
        {
            const LLUUID lure_id = bytesToUuid(lure->lure_id);
            U32 flags = lure->godlike
                ? (kFlagViaGodlikeLure | kFlagDisableCancel)
                : kFlagViaLure;
            LL_INFOS("Teleport") << "Sending TeleportLureRequest for lure " << lure_id << LL_ENDL;
            LLMessageSystem* msg = gMessageSystem;
            msg->newMessageFast(_PREHASH_TeleportLureRequest);
            msg->nextBlockFast(_PREHASH_Info);
            msg->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
            msg->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
            msg->addUUIDFast(_PREHASH_LureID, lure_id);
            msg->addU32("TeleportFlags", flags);
            gAgent.sendReliableMessage();
        }
    }

    void Controller::sendDestinationHandshake(const HostEndpoint& host, bool enable_circuit)
    {
        if (!host.valid() || !gMessageSystem)
        {
            return;
        }
        const LLHost sim_host(host.ip, host.port);
        if (enable_circuit)
        {
            gMessageSystem->enableCircuit(sim_host, true);
        }

        gMessageSystem->newMessageFast(_PREHASH_UseCircuitCode);
        gMessageSystem->nextBlockFast(_PREHASH_CircuitCode);
        gMessageSystem->addU32Fast(_PREHASH_Code, gMessageSystem->getOurCircuitCode());
        gMessageSystem->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
        gMessageSystem->addUUIDFast(_PREHASH_ID, gAgent.getID());
        gMessageSystem->sendReliable(sim_host);

        send_complete_agent_movement(sim_host);
    }

    void Controller::handleTeleportStart(LLMessageSystem* msg)
    {
        if (!msg)
        {
            return;
        }

        // Reject stray TeleportStart packets from non-current simulator hosts.
        if (gAgent.getRegion() && msg->getSender().isOk() && msg->getSender() != gAgent.getRegionHost())
        {
            LL_WARNS("Teleport", "Messaging") << "Ignoring TeleportStart from non-active region host "
                                              << msg->getSender() << LL_ENDL;
            return;
        }

        LLFirstUse::notUsingDestinationGuide(false);
        U32 teleport_flags = 0;
        msg->getU32("Info", "TeleportFlags", teleport_flags);

        const Config cfg = buildConfig();
        const TeleportStartActions act = mCore.onTeleportStart(
            teleport_flags,
            rlvAllowsCancel(),
            LLTimer::getTotalSeconds(),
            cfg);

        if (!act.accepted)
        {
            return;
        }

        if (act.notify_server_tp_outfit)
        {
            LLAttachmentsMgr::instance().onServerTeleportStart();
        }
        if (act.emit_started_signal)
        {
            LLViewerMessage::getInstance()->mTeleportStartedSignal();
        }
        if (act.play_teleport_out_sound)
        {
            make_ui_sound("UISndTeleportOut");
            FSData::instance().selectNextMOTD();
            if (gViewerWindow)
            {
                gViewerWindow->setProgressMessage(gAgent.mMOTD);
            }
        }

        refreshUiSnapshot(cfg);
        syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
    }

    void Controller::handleTeleportProgress(LLMessageSystem* msg)
    {
        if (!msg)
        {
            return;
        }

        LLUUID agent_id;
        msg->getUUID("AgentData", "AgentID", agent_id);
        if (gAgent.getID() != agent_id || mCore.isIdle())
        {
            LL_WARNS("Teleport", "Messaging") << "Ignoring unexpected TeleportProgress message." << LL_ENDL;
            return;
        }

        U32 teleport_flags = 0;
        msg->getU32("Info", "TeleportFlags", teleport_flags);
        std::string raw_message;
        msg->getString("Info", "Message", raw_message);

        const std::string resolved = resolveProgressMessage(raw_message, LLAgent::sTeleportProgressMessages);
        const Config cfg           = buildConfig();
        mCore.onTeleportProgress(teleport_flags, resolved, rlvAllowsCancel(), cfg);

        refreshUiSnapshot(cfg);
        syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
    }

    void Controller::handleTeleportFinish(LLMessageSystem* msg)
    {
        if (!msg)
        {
            return;
        }

        LLUUID agent_id;
        msg->getUUIDFast(_PREHASH_Info, _PREHASH_AgentID, agent_id);
        if (agent_id != gAgent.getID())
        {
            LL_WARNS("Teleport", "Messaging") << "Got TeleportFinish for wrong agent " << agent_id << ", ignoring!" << LL_ENDL;
            return;
        }

        U32 location_id    = 0;
        U32 sim_ip         = 0;
        U16 sim_port       = 0;
        U64 region_handle  = 0;
        U32 teleport_flags = 0;
        std::string seed_cap;

        msg->getU32Fast(_PREHASH_Info, _PREHASH_LocationID, location_id);
        msg->getIPAddrFast(_PREHASH_Info, _PREHASH_SimIP, sim_ip);
        msg->getIPPortFast(_PREHASH_Info, _PREHASH_SimPort, sim_port);
        msg->getU64Fast(_PREHASH_Info, _PREHASH_RegionHandle, region_handle);
        msg->getU32Fast(_PREHASH_Info, _PREHASH_TeleportFlags, teleport_flags);
        msg->getStringFast(_PREHASH_Info, _PREHASH_SeedCapability, seed_cap);

        U32 region_size_x = 256;
        U32 region_size_y = 256;
#ifdef OPENSIM
        if (LLGridManager::getInstance()->isInOpenSim())
        {
            msg->getU32Fast(_PREHASH_Info, _PREHASH_RegionSizeX, region_size_x);
            msg->getU32Fast(_PREHASH_Info, _PREHASH_RegionSizeY, region_size_y);
            if (region_size_x == 0 || region_size_y == 0)
            {
                region_size_x = 256;
                region_size_y = 256;
            }
        }
#endif

        const LLHost sim_host(sim_ip, sim_port);
        if (!sim_host.isOk() || region_handle == 0)
        {
            LL_WARNS("Teleport", "Messaging") << "Ignoring TeleportFinish with invalid destination host or handle" << LL_ENDL;
            return;
        }

        const RegionIdentity departing = makeRegionIdentity(gAgent.getRegion());
        LLViewerRegion* existing_regionp = LLWorld::getInstance()->getRegion(sim_host);
        if (existing_regionp && (existing_regionp->isDead() || existing_regionp->getHandle() != region_handle))
        {
            existing_regionp = nullptr;
        }

        LLViewerRegion* target_regionp = existing_regionp;
        if (!target_regionp)
        {
            msg->enableCircuit(sim_host, true);
            target_regionp = LLWorld::getInstance()->addRegion(region_handle, sim_host, region_size_x, region_size_y);
        }
        const RegionIdentity target = makeRegionIdentity(target_regionp);

        const Config cfg = buildConfig();
        const FinishActions act = mCore.onTeleportFinish(
            FinishEvent{
                .agent_id_matches = true,
                .current_region   = departing,
                .target_region    = target,
                .location_id      = location_id,
                .teleport_flags   = teleport_flags,
                .seed_capability  = seed_cap
            },
            LLTimer::getTotalSeconds(),
            cfg);

        if (!act.accepted)
        {
            return;
        }

        if (act.is_duplicate_update)
        {
            if (target_regionp && act.apply_seed_capability)
            {
                target_regionp->setSeedCapability(act.seed_capability);
            }
            refreshUiSnapshot(cfg);
            syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
            return;
        }

        // Accepted initial TeleportFinish: emit departure spiral at source coordinates and ensure circuit/region are active.
        spawnTeleportSpiralEffect(gAgent.getPositionGlobal());
        if (!departing.valid() || target.handle != departing.handle)
        {
            // Clear stale source-region HTTP texture fetches once a cross-region departure is committed
            // (never on start/cancel/fail or same-region teleports, and leaving gPipeline rebuild groups intact).
            gTextureList.clearFetchingRequests();
        }
        if (existing_regionp)
        {
            msg->enableCircuit(sim_host, true);
            target_regionp = LLWorld::getInstance()->addRegion(region_handle, sim_host, region_size_x, region_size_y);
            if (target_regionp && target_regionp != existing_regionp)
            {
                (void)mCore.revalidateTargetRegion(makeRegionIdentity(target_regionp));
            }
        }

        if (act.hide_voice && LLVoiceClient::instanceExists())
        {
            LLVoiceClient::getInstance()->setHidden(true);
        }
        if (act.emit_started_signal)
        {
            LLViewerMessage::getInstance()->mTeleportStartedSignal();
        }
        if (act.synthesized_unsolicited_start)
        {
            make_ui_sound("UISndTeleportOut");
        }
        if (act.step_far_clip)
        {
            LLPresetsManager::instance().setIsDrawDistanceSteppingActive(true);
            if (gSavedDrawDistance < act.saved_far_clip_m)
            {
                gSavedDrawDistance = act.saved_far_clip_m;
            }
            gSavedSettings.setF32("FSSavedRenderFarClip", gSavedDrawDistance);
            gSavedSettings.setF32("RenderFarClip", act.stepped_far_clip_m);
            gLastDrawDistanceStep = act.stepped_far_clip_m;
        }
        if (act.save_back_slurl)
        {
            gAgent.captureTeleportSourceSLURL();
        }
        if (act.set_home_to_target && !gAgent.isGodlike())
        {
            gAgent.setHomePosRegion(region_handle, LLVector3::zero);
            schedule_post_teleport_notifiers();
        }
        if (gSavedSettings.getBOOL("FSDisableBeaconAfterTeleport"))
        {
            LLTracker::stopTracking(reinterpret_cast<void*>(static_cast<intptr_t>(true)));
            LLWorldMap::getInstance()->cancelTracking();
        }

        gAgent.standUp();

        if (act.send_use_circuit_code && act.send_complete_agent_movement)
        {
            sendDestinationHandshake(act.target_host, act.enable_circuit);
        }

        if (target_regionp)
        {
            if (!LLGridManager::getInstance()->isInSecondLife())
            {
                target_regionp->setCapabilitiesReceivedCallback([](const LLUUID&, LLViewerRegion* reg)
                {
                    LLAppViewer::instance()->updateNameLookupUrl(reg);
                });
            }
            if (act.apply_seed_capability)
            {
                target_regionp->setSeedCapability(act.seed_capability);
            }
        }

        gAgent.setFlying(act.set_flying);
        gAgent.stopTyping();

        refreshUiSnapshot(cfg);
        syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
    }

    void Controller::handleAgentMovementComplete(LLMessageSystem* msg)
    {
        if (!msg)
        {
            return;
        }

        LLUUID agent_id;
        msg->getUUIDFast(_PREHASH_AgentData, _PREHASH_AgentID, agent_id);
        LLUUID session_id;
        msg->getUUIDFast(_PREHASH_AgentData, _PREHASH_SessionID, session_id);

        LLVector3 agent_pos;
        msg->getVector3Fast(_PREHASH_Data, _PREHASH_Position, agent_pos);
        LLVector3 look_at;
        msg->getVector3Fast(_PREHASH_Data, _PREHASH_LookAt, look_at);
        U64 region_handle = 0;
        msg->getU64Fast(_PREHASH_Data, _PREHASH_RegionHandle, region_handle);

        std::string version_channel;
        msg->getString("SimData", "ChannelVersion", version_channel);

        LLViewerRegion* current_regionp = gAgent.getRegion();
        LLViewerRegion* target_regionp  = LLWorld::getInstance()->getRegionFromHandle(region_handle);

        LLVector3 shift_vector = LLVector3::zero;
        if (current_regionp && target_regionp)
        {
            shift_vector = target_regionp->getPosRegionFromGlobal(current_regionp->getOriginGlobal());
        }

        const LLHost sender = msg->getSender();
        const bool sender_circuit_ok = !sender.isOk()
            || (gMessageSystem != nullptr && gMessageSystem->mCircuitInfo.isCircuitAlive(sender));
        const std::optional<LLVector3d> landing_global = target_regionp
            ? std::optional<LLVector3d>(target_regionp->getPosGlobalFromRegion(agent_pos))
            : std::nullopt;

        const Config cfg = buildConfig();
        const MovementActions act = mCore.onAgentMovementComplete(
            MovementCompleteEvent{
                .agent_id_matches     = (agent_id == gAgent.getID()),
                .session_id_matches   = (session_id == gAgent.getSessionID()),
                .is_initial_login     = (LLStartUp::getStartupState() < STATE_STARTED),
                .current_region       = makeRegionIdentity(current_regionp),
                .target_region        = makeRegionIdentity(target_regionp),
                .agent_pos_local      = toVec3f(agent_pos),
                .sim_look_at          = toVec3f(look_at),
                .origin_delta         = Vec3d{ shift_vector.mV[VX], shift_vector.mV[VY], shift_vector.mV[VZ] },
                .landing_pos_global   = landing_global.has_value()
                    ? std::optional<Vec3d>(toVec3d(*landing_global))
                    : std::nullopt,
                .sender_host          = sender.isOk()
                    ? HostEndpoint{
                        .ip   = sender.getAddress(),
                        .port = static_cast<std::uint16_t>(sender.getPort())
                    }
                    : HostEndpoint{},
                .sender_circuit_alive = sender_circuit_ok
            },
            LLTimer::getTotalSeconds(),
            cfg);

        switch (act.kind)
        {
            case MovementActions::Kind::IgnoreInvalidIdentity:
                LL_WARNS("Teleport", "Messaging") << "Rejected invalid or mismatched AgentMovementComplete packet" << LL_ENDL;
                return;

            case MovementActions::Kind::DisconnectInvalidTarget:
                LL_WARNS("Teleport", "Messaging") << "Agent sent to invalid region handle " << region_handle << "; disconnecting" << LL_ENDL;
                if (act.terminal.has_value())
                {
                    applyTerminalActions(*act.terminal);
                }
                else
                {
                    LLAppViewer::instance()->forceDisconnect(LLTrans::getString(act.disconnect_reason_key));
                }
                return;

            case MovementActions::Kind::DisconnectNoCurrentRegion:
                LL_WARNS("Teleport", "Messaging") << "AgentMovementComplete with null current agent region; disconnecting" << LL_ENDL;
                if (act.terminal.has_value())
                {
                    applyTerminalActions(*act.terminal);
                }
                else
                {
                    LLAppViewer::instance()->forceDisconnect(LLTrans::getString(act.disconnect_reason_key));
                }
                return;

            case MovementActions::Kind::CommitTeleportArrival:
            case MovementActions::Kind::CommitLoginOrCrossing:
                break;
        }

        // Identity and region pointers are validated: safe to set frame shift and startup flags.
        gShiftFrame              = true;
        gAgentMovementCompleted  = true;

        if (act.committed_region_change_sec > 0.0)
        {
            gAgent.commitTeleportRegionChangeTime(act.committed_region_change_sec);
        }

        gAgent.setRegion(target_regionp);
        gObjectList.shiftObjects(shift_vector);
        gPipeline.onWorldViewCut(act.view_cut);

#ifdef OPENSIM
        if (shift_vector.length() > 2048.f * 256.f)
        {
            target_regionp->reInitPartitions();
            gAgent.setRegion(target_regionp);
            for (LLViewerRegion* reg : LLWorld::getInstance()->getRegionList())
            {
                if (reg != target_regionp)
                {
                    gObjectList.killObjects(reg);
                }
            }
        }
#endif

        gAssetStorage->setUpstream(msg->getSender());
        gCacheName->setUpstream(msg->getSender());
        gViewerThrottle.sendToSim();
        if (gViewerWindow)
        {
            gViewerWindow->sendShapeToSim();
        }

        if (act.is_teleport_arrival)
        {
            if (!gSavedPerAccountSettings.getBOOL("FSRenderFriendsOnlyPersistsTP"))
            {
                gSavedPerAccountSettings.setBOOL("FSRenderFriendsOnly", false);
            }
            if (gSavedSettings.getBOOL("MuteSounds") && gSavedSettings.getBOOL("FSAutoUnmuteSounds"))
            {
                gSavedSettings.setBOOL("MuteSounds", false);
            }
            if (gSavedSettings.getBOOL("MuteAmbient") && gSavedSettings.getBOOL("FSAutoUnmuteAmbient"))
            {
                gSavedSettings.setBOOL("MuteAmbient", false);
            }

            if (act.keep_camera_look_at)
            {
                look_at = LLViewerCamera::getInstance()->getAtAxis();
            }

            gAgentCamera.setFocusOnAvatar(true, false);
            gAgentCamera.slamLookAt(look_at);
            if (act.reset_camera_behind_avatar)
            {
                gAgentCamera.resetView(true, true);
            }
            gAgentCamera.updateCamera();

            gAgent.sendAgentSetAppearance();

            if (isAgentAvatarValid())
            {
                if (gSavedSettings.getBOOL("FSShowBackSLURL"))
                {
                    LLSLURL slurl;
                    gAgent.getTeleportSourceSLURL(slurl);
                    LLSD substitution = LLSD().with("[T_SLURL]", slurl.getSLURLString());
                    std::string completed_from = LLAgent::sTeleportProgressMessages["completed_from"];
                    LLStringUtil::format(completed_from, substitution);

                    LLSD args;
                    args["MESSAGE"] = completed_from;
                    LLNotificationsUtil::add("ChatSystemMessageTip", args);
                }
                gAgentAvatarp->setPositionAgent(agent_pos);
                gAgentAvatarp->clearChat();
                gAgentAvatarp->slamPosition();
            }

            // Emit arrival spiral at the actual destination coordinates (fixes old bug that
            // spawned TeleportEnd at the departure region inside process_teleport_finish!).
            spawnTeleportSpiralEffect(gAgent.getPositionGlobal());

            if (act.reset_texture_stats)
            {
                gTextureList.mForceResetTextureStats = true;
            }
            if (act.arm_kill_object_delay)
            {
                gPostTeleportFinishKillObjectDelayTimer.reset();
            }
            gTeleportArrivalTimer.reset();
        }
        else if (LLStartUp::getStartupState() < STATE_STARTED)
        {
            LLVector3 look_at_point = agent_pos + look_at.rotVec(gAgent.getQuat());
            static const LLVector3 up_direction(0.0f, 0.0f, 1.0f);
            LLViewerCamera::getInstance()->lookAt(agent_pos, look_at_point, up_direction);
        }

#ifdef LL_DISCORD
        if (gSavedSettings.getBOOL("EnableDiscord"))
        {
            LLAppViewer::updateDiscordActivity();
        }
#endif

        F32 region_x = 0.0f;
        F32 region_y = 0.0f;
        from_region_handle(region_handle, &region_x, &region_y);
        if (LLTracker::isTracking(nullptr))
        {
            const LLVector3d beacon_pos = LLTracker::getTrackedPositionGlobal();
            const LLVector3 beacon_dir(
                agent_pos.mV[VX] - static_cast<F32>(std::fmod(beacon_pos.mdV[VX], 256.0)),
                agent_pos.mV[VY] - static_cast<F32>(std::fmod(beacon_pos.mdV[VY], 256.0)),
                0.0f);
            if (beacon_dir.magVecSquared() < 25.0f)
            {
                LLTracker::stopTracking(false);
            }
            else if (act.is_teleport_arrival && !act.keep_camera_look_at && look_at.isExactlyZero())
            {
                LLVector3 global_agent_pos = agent_pos;
                global_agent_pos[0] += region_x;
                global_agent_pos[1] += region_y;
                look_at = static_cast<LLVector3>(beacon_pos) - global_agent_pos;
                look_at.normVec();
                gAgentCamera.slamLookAt(look_at);
            }
        }

        // StateMachine is now in Arriving (or Idle for login/crossing), so allowsAgentUpdate() == true!
        if (act.send_reliable_agent_update)
        {
            send_agent_update(true, true);
        }

        if (gAgent.getRegion() && gAgent.getRegion()->getBlockFly())
        {
            gAgent.setFlying(gAgent.canFly());
        }

        gAgent.setDoNotDisturb(gAgent.isDoNotDisturb());
        if (isAgentAvatarValid())
        {
            gAgentAvatarp->mFootPlane.clearVec();
        }
        gAgent.sendWalkRun();

        if (gLastVersionChannel != version_channel)
        {
            if (!gLastVersionChannel.empty() && gSavedSettings.getBOOL("FSShowServerVersionChangeNotice"))
            {
                LLSD args;
                args["OLDVERSION"] = gLastVersionChannel;
                args["NEWVERSION"] = version_channel;
                LLNotificationsUtil::add("ServerVersionChanged", args);
            }
            gLastVersionChannel = version_channel;
        }

        if (act.fire_parcel_arrival_now)
        {
            applyParcelArrival(/*notify_outfit_finished=*/true,
                               act.is_teleport_arrival,
                               act.parcel_arrival_region_changed,
                               /*same_parcel_local=*/false,
                               /*within_region_local=*/false,
                               landing_global.value_or(gAgent.getPositionGlobal()));
        }

        if (act.terminal.has_value())
        {
            applyTerminalActions(*act.terminal);
        }

        refreshUiSnapshot(cfg);
        syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());
    }

    void Controller::handleTeleportLocal(LLMessageSystem* msg)
    {
        if (!msg)
        {
            return;
        }

        LLUUID agent_id;
        msg->getUUIDFast(_PREHASH_Info, _PREHASH_AgentID, agent_id);
        if (agent_id != gAgent.getID())
        {
            LL_WARNS("Teleport", "Messaging") << "Got TeleportLocal for wrong agent " << agent_id << ", ignoring!" << LL_ENDL;
            return;
        }

        U32 location_id    = 0;
        U32 teleport_flags = 0;
        LLVector3 pos;
        LLVector3 look_at;
        msg->getU32Fast(_PREHASH_Info, _PREHASH_LocationID, location_id);
        msg->getVector3Fast(_PREHASH_Info, _PREHASH_Position, pos);
        msg->getVector3Fast(_PREHASH_Info, _PREHASH_LookAt, look_at);
        msg->getU32Fast(_PREHASH_Info, _PREHASH_TeleportFlags, teleport_flags);

        const LLVector3d new_pos_global = gAgent.getPosGlobalFromAgent(pos);
        const bool same_parcel          = LLViewerParcelMgr::getInstance()->inAgentParcel(new_pos_global);
        const LLViewerRegion* regionp   = gAgent.getRegion();
        const LLHost sender             = msg->getSender();
        const bool region_live          = (regionp != nullptr && !regionp->isDead());
        const bool sender_matches       = (regionp != nullptr && (!sender.isOk() || sender == regionp->getHost()));

        const Config cfg = buildConfig();
        const LocalTeleportActions act = mCore.onTeleportLocal(
            LocalTeleportEvent{
                .agent_id_matches              = true,
                .location_id                   = location_id,
                .agent_pos_local               = toVec3f(pos),
                .sim_look_at                   = toVec3f(look_at),
                .landing_pos_global            = toVec3d(new_pos_global),
                .teleport_flags                = teleport_flags,
                .same_parcel                   = same_parcel,
                .current_region_instance       = regionp ? regionp->getRegionInstanceId() : 0,
                .current_region_live           = region_live,
                .sender_matches_current_region = sender_matches
            },
            LLTimer::getTotalSeconds(),
            cfg);

        if (!act.accepted)
        {
            return;
        }

        gAgent.setFlying(act.set_flying);
        gAgent.stopTyping();
        gAgent.setPositionAgent(pos);
        gPipeline.onWorldViewCut(act.view_cut);

        if (act.keep_camera_look_at)
        {
            look_at = LLViewerCamera::getInstance()->getAtAxis();
        }
        gAgentCamera.slamLookAt(look_at);
        if (act.reset_camera_behind_avatar && !LLViewerJoystick::getInstance()->getOverrideCamera())
        {
            gAgentCamera.resetView(true, true);
        }
        gAgentCamera.updateCamera();

        if (act.terminal.has_value())
        {
            applyTerminalActions(*act.terminal);
        }

        if (act.send_reliable_agent_update)
        {
            send_agent_update(true, true);
        }

        if (act.fire_parcel_arrival_now)
        {
            applyParcelArrival(/*notify_outfit_finished=*/true,
                               /*emit_chat_separator=*/false,
                               /*region_changed=*/false,
                               /*same_parcel_local=*/true,
                               /*within_region_local=*/true,
                               new_pos_global);
        }
    }

    void Controller::handleTeleportFailed(LLMessageSystem* msg)
    {
        if (!msg)
        {
            return;
        }

        LLUUID agent_id;
        msg->getUUIDFast(_PREHASH_Info, _PREHASH_AgentID, agent_id);
        if (agent_id.notNull() && agent_id != gAgent.getID())
        {
            LL_WARNS("Teleport", "Messaging") << "Ignoring TeleportFailed for wrong agent " << agent_id << LL_ENDL;
            return;
        }

        std::string alert_msg_id;
        std::string info_reason;
        std::string region_name;
        LLSD llsd_block;
        bool has_llsd_block = false;

        msg->getStringFast(_PREHASH_Info, _PREHASH_Reason, info_reason);
        if (msg->has(_PREHASH_AlertInfo) && msg->getSizeFast(_PREHASH_AlertInfo, _PREHASH_Message) > 0)
        {
            msg->getStringFast(_PREHASH_AlertInfo, _PREHASH_Message, alert_msg_id);
            std::string llsd_raw;
            msg->getStringFast(_PREHASH_AlertInfo, _PREHASH_ExtraParams, llsd_raw);
            if (!llsd_raw.empty())
            {
                std::istringstream llsd_data(llsd_raw);
                if (LLSDSerialize::deserialize(llsd_block, llsd_data, llsd_raw.length()))
                {
                    has_llsd_block = true;
                    if (llsd_block.has("REGION_NAME"))
                    {
                        region_name = llsd_block["REGION_NAME"].asString();
                    }
                }
            }
        }

        const std::string raw_id = !alert_msg_id.empty() ? alert_msg_id : info_reason;
        const std::string resolved_reason = resolveFailureReason(
            alert_msg_id,
            info_reason,
            region_name,
            LLAgent::sTeleportErrorMessages);

        const LLViewerRegion* current_reg = gAgent.getRegion();
        const bool current_live = (current_reg != nullptr && !current_reg->isDead());

        // First transition StateMachine cleanly to Idle (populating mRestartableFailed and unwinding
        // active session effects) BEFORE handle_teleport_access_blocked checks hasRestartableFailedRequest().
        const FailedActions act = mCore.onTeleportFailed(
            FailedEvent{
                .agent_id_matches       = true,
                .handled_access_blocked = false,
                .raw_message_id         = raw_id,
                .resolved_reason        = resolved_reason,
                .current_region_live    = current_live
            },
            LLTimer::getTotalSeconds());

        if (!act.accepted)
        {
            return;
        }

        if (act.terminal.has_value())
        {
            const bool disconnected = act.terminal->force_disconnect;
            applyTerminalActions(*act.terminal);
            if (disconnected)
            {
                return;
            }
        }

        gAgent.stopTyping();

        bool handled_access_blocked = false;
        if (has_llsd_block && !alert_msg_id.empty())
        {
            handled_access_blocked = handle_teleport_access_blocked(llsd_block, alert_msg_id, resolved_reason);
        }

        if (!handled_access_blocked && act.show_error_modal)
        {
            LLSD args;
            args["REASON"] = act.modal_reason;
            LLNotificationsUtil::add("CouldNotTeleportReason", args);
        }

        if (!LLGridManager::getInstance()->isInSecondLife())
        {
            if (LLViewerRegion* region = gAgent.getRegion())
            {
                LLAppViewer::instance()->updateNameLookupUrl(region);
            }
        }
    }

    void Controller::onInitialLoginRegionAssigned(const LLViewerRegion* regionp) noexcept
    {
        if (regionp)
        {
            mCore.armInitialLoginParcel(regionp->getRegionInstanceId(), LLTimer::getTotalSeconds());
        }
    }

    void Controller::onAgentParcelPropertiesReceived(const LLHost& sender_host, const LLVector3d& arrival_pos)
    {
        const LLViewerRegion* sender_region = nullptr;
        if (sender_host.isOk() && LLWorld::instanceExists())
        {
            sender_region = LLWorld::getInstance()->getRegion(sender_host);
        }
        if (!sender_region)
        {
            sender_region = gAgent.getRegion();
        }

        const RegionInstanceId inst_id = sender_region ? sender_region->getRegionInstanceId() : 0;
        const ParcelArrivalActions act = mCore.onParcelProperties(inst_id, LLTimer::getTotalSeconds());
        if (act.fire_parcel_consumers)
        {
            const LLVector3d effective_pos = act.landing_pos_global.has_value()
                ? toLLVector3d(*act.landing_pos_global)
                : arrival_pos;
            // Deferred ParcelProperties covers either cross-region arrival or cross-parcel local TP (EXT-3139):
            // mTeleportFinishedSignal receives local=false, while postTeleportFinished receives act.is_local.
            applyParcelArrival(act.notify_outfit_finished,
                               act.emit_chat_separator,
                               act.region_changed,
                               /*same_parcel_local=*/false,
                               /*within_region_local=*/act.is_local,
                               effective_pos);
        }
    }

    bool Controller::isActiveTargetRegion(const LLViewerRegion* regionp) const noexcept
    {
        return regionp != nullptr
            && mCore.targetRegionInstance() != 0
            && regionp->getRegionInstanceId() == mCore.targetRegionInstance();
    }

    bool Controller::revalidateTargetRegion(const LLViewerRegion* replacement) noexcept
    {
        if (!replacement || replacement->isDead())
        {
            return false;
        }
        return mCore.revalidateTargetRegion(makeRegionIdentity(replacement));
    }

    DisableRegionActions::Kind Controller::onRegionDisabled(const LLViewerRegion* regionp)
    {
        if (!regionp)
        {
            return DisableRegionActions::Kind::RetireRegion;
        }
        const LLViewerRegion* current = gAgent.getRegion();
        const DisableRegionActions act = mCore.onRegionDisabled(
            regionp->getRegionInstanceId(),
            current ? current->getRegionInstanceId() : 0,
            LLTimer::getTotalSeconds());

        if (act.terminal.has_value())
        {
            applyTerminalActions(*act.terminal);
        }
        return act.kind;
    }

    void Controller::tickMainLoop()
    {
        if (mCore.isIdle())
        {
            if (mCore.hasPendingParcel())
            {
                const double now = LLTimer::getTotalSeconds();
                if (mCore.tickIdlePendingParcel(now))
                {
                    LL_INFOS("Outfit", "Teleport") << "Parcel arrival grace window elapsed; arming outfit check for region change" << LL_ENDL;
                    LLAttachmentsMgr::instance().onTeleportFinished(true);
                }
            }
            if (mWasShowingProgress)
            {
                const bool minimized = gViewerWindow
                    && gViewerWindow->getWindow()
                    && gViewerWindow->getWindow()->getMinimized();
                mUiSnapshot      = UiSnapshot{};
                gTeleportDisplay = false;
                syncProgressUi(minimized);
            }
            if (mQueuedClientRequest.has_value())
            {
                drainQueuedClientRequest();
            }
            return;
        }

        const double now = LLTimer::getTotalSeconds();
        const Config cfg = buildConfig();
        const bool minimized = gViewerWindow
            && gViewerWindow->getWindow()
            && gViewerWindow->getWindow()->getMinimized();

        if (mCore.isHeldPreSend())
        {
            const HoldGate gates = evaluateActiveHoldGates(mCore.isHeldLocalTarget(), /*arm_outfit_hold=*/false);
            const auto gu = mCore.updateHoldGates(gates, /*gate_failed=*/false, now, cfg);
            if (gu.dispatched)
            {
                applyStartResult(gu.dispatch);
                return;
            }
        }

        const TickActions tick = mCore.tick(now, currentAttachmentCount(), minimized, cfg);
        if (tick.retry_destination_handshake)
        {
            LL_INFOS("Teleport", "Messaging") << "Re-sending destination circuit handshake (retry #"
                                              << tick.retry_number << ") to "
                                              << LLHost(tick.retry_host.ip, tick.retry_host.port) << LL_ENDL;
            sendDestinationHandshake(tick.retry_host, /*enable_circuit=*/true);
        }
        if (tick.arm_skipped_outfit_check)
        {
            LL_INFOS("Outfit", "Teleport") << "Parcel arrival grace window elapsed; arming outfit check for region change" << LL_ENDL;
            LLAttachmentsMgr::instance().onTeleportFinished(true);
        }
        if (tick.terminal.has_value())
        {
            applyTerminalActions(*tick.terminal);
            return;
        }

        refreshUiSnapshot(cfg);
        syncProgressUi(minimized);
    }

    void Controller::noteDestinationFrameRendered() noexcept
    {
        mCore.noteDestinationFrameRendered();
    }

    void Controller::refreshUiSnapshot(const Config& cfg)
    {
        mUiSnapshot = mCore.uiSnapshot(
            LLTimer::getTotalSeconds(),
            currentAttachmentCount(),
            rlvAllowsCancel(),
            cfg);
        gTeleportDisplay = mUiSnapshot.show_fullscreen || mUiSnapshot.show_mini;
    }

    void Controller::syncProgressUi(bool window_minimized)
    {
        if (!gViewerWindow)
        {
            return;
        }

        const bool want_progress = !window_minimized && (mUiSnapshot.show_fullscreen || mUiSnapshot.show_mini);
        if (!want_progress)
        {
            if (mWasShowingProgress)
            {
                gViewerWindow->setShowProgress(false, false);
                mWasShowingProgress   = false;
                mWasShowingFullscreen = false;
            }
            return;
        }

        if (!mWasShowingProgress || mWasShowingFullscreen != mUiSnapshot.show_fullscreen)
        {
            if (mUiSnapshot.show_fullscreen && gViewerWindow->getProgressView())
            {
                gViewerWindow->getProgressView()->releaseTextures();
            }
            if (mWasShowingProgress)
            {
                gViewerWindow->setShowProgress(false, false);
            }
            gViewerWindow->setShowProgress(true, mUiSnapshot.show_fullscreen);
            mWasShowingProgress   = true;
            mWasShowingFullscreen = mUiSnapshot.show_fullscreen;
        }

        gViewerWindow->setProgressCancelButtonVisible(mUiSnapshot.cancel_visible, LLTrans::getString("Cancel"));
        gViewerWindow->setProgressPercent(mUiSnapshot.percent);
        gViewerWindow->setProgressString(mUiSnapshot.status_text);
    }

    void Controller::applyTerminalActions(const TerminalActions& term, bool allow_queue_drain)
    {
        LL_INFOS("Teleport") << "Session " << term.session_id
                             << " finished with outcome " << outcomeName(term.outcome) << LL_ENDL;

        if (term.send_teleport_cancel && gAgent.getRegion() && gMessageSystem)
        {
            LL_INFOS("Teleport") << "Sending reliable TeleportCancel to current simulator" << LL_ENDL;
            gMessageSystem->newMessage("TeleportCancel");
            gMessageSystem->nextBlockFast(_PREHASH_Info);
            gMessageSystem->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
            gMessageSystem->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
            gAgent.sendReliableMessage();
        }

        if (term.unhide_voice && LLVoiceClient::instanceExists())
        {
            LLVoiceClient::getInstance()->setHidden(false);
        }

        const bool queued_keeps_rlv_lock =
            allow_queue_drain
            && !term.force_disconnect
            && mQueuedClientRequest.has_value()
            && mQueuedClientRequest->rlv_locks_cancel;
        if (term.unlock_rlv_cancel && !queued_keeps_rlv_lock && rlv_handler_t::isEnabled())
        {
            gRlvHandler.setCanCancelTp(true);
        }

        if (term.restore_far_clip_now)
        {
            LLPresetsManager::instance().setIsDrawDistanceSteppingActive(false);
            if (term.restored_far_clip_m > 0.0f)
            {
                gSavedSettings.setF32("RenderFarClip", term.restored_far_clip_m);
            }
            gSavedDrawDistance    = 0.0f;
            gLastDrawDistanceStep = 0.0f;
            gSavedSettings.setF32("FSSavedRenderFarClip", 0.0f);
        }
        else if (term.begin_far_clip_step_up)
        {
            gTeleportArrivalTimer.reset();
        }

        if (term.reset_crossing_flag && isAgentAvatarValid())
        {
            gAgentAvatarp->setIsCrossingRegion(false);
        }

        if (term.notify_outfit_finished)
        {
            LLAttachmentsMgr::instance().onTeleportFinished(term.outfit_region_changed);
        }
        else if (term.notify_outfit_failed)
        {
            LLAttachmentsMgr::instance().onTeleportFailed();
        }

        const Config cfg = buildConfig();
        refreshUiSnapshot(cfg);
        syncProgressUi(gViewerWindow && gViewerWindow->getWindow() && gViewerWindow->getWindow()->getMinimized());

        if (term.emit_teleport_failed_signal)
        {
            LLViewerParcelMgr::getInstance()->onTeleportFailed();
            gAgent.notifyMaturityRatingChangedIfNeeded();
        }
        else if (term.restore_audio_on_abort && LLViewerAudio::instanceExists())
        {
            LLViewerAudio::getInstance()->onTeleportCancelled();
        }

        LLPerfStats::tunables.autoTuneTimeout = true;

        if (term.force_disconnect && !term.disconnect_reason_key.empty())
        {
            clearQueuedClientRequest(/*unlock_rlv_if_needed=*/true);
            LLAppViewer::instance()->forceDisconnect(LLTrans::getString(term.disconnect_reason_key));
            return;
        }

        if (allow_queue_drain && mQueuedClientRequest.has_value())
        {
            drainQueuedClientRequest();
        }
    }

    void Controller::applyParcelArrival(
        bool notify_outfit_finished,
        bool emit_chat_separator,
        bool region_changed,
        bool same_parcel_local,
        bool within_region_local,
        const LLVector3d& arrival_pos)
    {
        if (notify_outfit_finished)
        {
            LLAttachmentsMgr::instance().onTeleportFinished(region_changed);
        }

        if (emit_chat_separator)
        {
            LLAgent::addTPNearbyChatSeparator();
        }

        gAgent.notifyMaturityRatingChangedIfNeeded();

        if (LLViewerRegion* regionp = gAgent.getRegion())
        {
            if (regionp->capabilitiesReceived())
            {
                LLAgent::onCapabilitiesReceivedAfterTeleport();
            }
            else
            {
                regionp->setCapabilitiesReceivedCallback([](const LLUUID&, LLViewerRegion*)
                {
                    LLAgent::onCapabilitiesReceivedAfterTeleport();
                });
            }
        }

        LLPerfStats::tunables.autoTuneTimeout = true;
        LLViewerParcelMgr::getInstance()->emitTeleportFinished(arrival_pos, same_parcel_local, within_region_local);
    }
} // namespace vkstorm::teleport
