/**
 * @file llattachmentsmgr.h
 * @brief Batches up attachment requests and sends them all
 * in one message.
 *
 * $LicenseInfo:firstyear=2004&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#ifndef LL_LLATTACHMENTSMGR_H
#define LL_LLATTACHMENTSMGR_H

#include "llsingleton.h"
#include "llnotificationptr.h"
#include "lloutfitcheck.h"
#include "llsd.h"
#include "lluuid.h"

#include <map>
#include <set>
#include <vector>

class LLInventoryItem;
class LLViewerObject;

//--------------------------------------------------------------------------------
// LLAttachmentsMgr
//
// This class manages batching up of requests at two stages of
// attachment rezzing.
//
// First, attachments requested to rez get saved in
// mPendingAttachments and sent as a single
// RezMultipleAttachmentsFromInv request. This batching is needed
// mainly because of weaknessing the UI element->inventory item
// handling, such that we don't always know when we are requesting
// multiple items. Now they just pile up and get swept into a single
// request during the idle loop.
//
// Second, after attachments arrive, we need to generate COF links for
// them. There are both efficiency and UI correctness reasons why it
// is better to request all the COF links at once and run a single
// callback after they all complete. Given the vagaries of the
// attachment system, there is no guarantee that we will get all the
// attachments we ask for, but we frequently do. So in the common case
// that all the desired attachments arrive fairly quickly, we generate
// a single batched request for COF links. If attachments arrive late
// or not at all, we will still issue COF link requests once a timeout
// value has been exceeded.
//
// To handle attachments that never arrive, we forget about requests
// that exceed a timeout value.
//
// Own attachments must get rezzed with the own avatar and not get lost along
// the way (a teleport soon after login or during an outfit change used to leave
// "phantom" attachments: objects held locally that the region does not have).
// Hotfix 2026-11-28, all on the main thread:
//  - no attachment request goes out while a teleport is under way, and a
//    request is aged from when it is sent (so it reaches the destination);
//  - after every arrival checkOutfit() compares the COF with the attachments
//    the region really announced (see lloutfitcheck.h) and asks again in
//    rounds, then refuses the item with one notice;
//  - a teleport the viewer starts is held (gate) until the outfit is attached.
//--------------------------------------------------------------------------------
class LLAttachmentsMgr: public LLSingleton<LLAttachmentsMgr>
{
    LLSINGLETON(LLAttachmentsMgr);
    virtual ~LLAttachmentsMgr();

public:
    // Stores info for attachments that will be requested during idle.
    struct AttachmentsInfo
    {
        LLUUID mItemID;
        U8 mAttachmentPt;
        bool mAdd;
    };
    typedef std::deque<AttachmentsInfo> attachments_vec_t;

// [RLVa:KB] - Checked: 2010-09-13 (RLVa-1.2.1)
    // Returns false when no request was made (null item, or blocked by RLV restrictions)
    bool addAttachmentRequest(const LLUUID& item_id,
                              const U8 attachment_pt,
                              const bool add, const bool fRlvForce = false);
// [/RLVa:KB]
//  void addAttachmentRequest(const LLUUID& item_id,
//                              const U8 attachment_pt,
//                              const bool add);
    void onAttachmentRequested(const LLUUID& item_id);
    void requestAttachments(attachments_vec_t& attachment_requests);
    static void onIdle(void *);

    void onAttachmentArrived(const LLUUID& inv_item_id);

    void onDetachRequested(const LLUUID& inv_item_id);
    void onDetachCompleted(const LLUUID& inv_item_id);

    void clearPendingAttachmentLink(const LLUUID& idItem);
    bool getPendingAttachments(std::set<LLUUID>& ids) const;
    bool isAttachmentStateComplete() const;

    // [SL:KB] - Patch: Appearance-PhantomAttach | Checked: Catznip-5.0
    void refreshAttachments();

    //----------------------------------------------------------------
    // Outfit check (parts A, C and D of the hotfix)
    //----------------------------------------------------------------
    // The item is worn and the current region announced the object after the last region change began
    bool isReallyWorn(const LLUUID& inv_item_id) const;
    // Same test for one object (used when a second object of one item arrives)
    static bool isAnnouncedByCurrentRegion(const LLViewerObject* objectp);
    // The outfit check takes this item off to wear it again: keep its COF link
    bool isOutfitRewear(const LLUUID& inv_item_id) const;

    // Called by LLAgent when a teleport (or the login) finished.  region_changed: the agent really moved
    // into another region, which arms the outfit check; a local teleport leaves everything as it is.
    void onTeleportFinished(bool region_changed);
    // Called by LLAgent when a teleport failed or was cancelled
    void onTeleportFailed();
    // Called by LLAgent when the agent crosses into a neighbour region (not a teleport)
    void onRegionCrossed();
    // Take the item's object off by item (DetachAttachmentIntoInv), never touching the COF.  Only for an item
    // that has a local object; false when nothing was sent (item unknown, no object on the avatar, or blocked).
    static bool detachAttachmentByItem(const LLUUID& item_id);
    // Does an RLVa lock or the bridge forbid taking this item off?
    static bool isDetachBlocked(const LLInventoryItem* item);
    // The user takes off an own attachment object the current region did not announce (a phantom): by item to
    // the sim, and the local object is dropped, so the item and its COF link go even if the sim has nothing to
    // kill.  The local object is dropped only if the detach was sent, or the item is gone from the inventory; an
    // item that is known but could not be sent (its object is not on the avatar yet) stays, with its state
    // untouched.  Does nothing for an object the region announced meanwhile (the sim kills it), or when a lock
    // forbids the detach.  Takes the object ID, not a pointer: the caller's selection may change.
    static void detachPhantomByUser(const LLUUID& object_id, const LLUUID& item_id);
    // Called by LLAgent when the server starts a teleport the viewer did not ask for
    void onServerTeleportStart();
    // Teleport gate, called by LLAgent::startTeleportRequest.  True: hold the teleport (the state is set to
    // TELEPORT_PENDING by the caller and the request is re-issued from onIdle when the outfit is ready,
    // after 10 s the user is asked)
    bool holdTeleport();
    bool isGateHolding() const { return mGateHolding; }

protected:
    void onRegisterAttachmentComplete(const LLUUID& id_item_link);
    friend class LLRegisterAttachmentCallback;

private:

    class LLItemRequestTimes: public std::map<LLUUID,LLTimer>
    {
    public:
        LLItemRequestTimes(const std::string& op_name, F32 timeout);
        void addTime(const LLUUID& inv_item_id);
        void removeTime(const LLUUID& inv_item_id);
        bool wasRequestedRecently(const LLUUID& item_id) const;
        bool getTime(const LLUUID& inv_item_id, LLTimer& timer) const;

    private:
        F32 mTimeout;
        std::string mOpName;
    };

    void onIdle();
    void requestPendingAttachments();
    void linkRecentlyArrivedAttachments();
    void expireOldAttachmentRequests();
    void expireOldDetachRequests();
    void spamStatusInfo();

    // Attachments that we are planning to rez but haven't requested from the server yet.
    attachments_vec_t mPendingAttachments;

    // Attachments that have been requested from server but have not arrived yet.
    LLItemRequestTimes mAttachmentRequests;

    // Attachments that have been requested to detach but have not gone away yet.
    LLItemRequestTimes mDetachRequests;

    // Attachments that have arrived but have not been linked in the COF yet.
    std::set<LLUUID> mRecentlyArrivedAttachments;
    LLTimer mCOFLinkBatchTimer;
    // Attachments that have pending COF link creation
    std::set<LLUUID> mPendingAttachLinks;
    std::map<LLUUID, F64> mPendingLinkTimes;        // item -> when its COF link was requested

    // ---- Outfit check ----
    struct OutfitScan
    {
        std::vector<LLUUID> mMissing;   // COF object items that are not really worn
        S32 mCofCount = 0;
        S32 mWorn = 0;                  // really worn
        S32 mPhantom = 0;               // held locally, not announced by the current region
    };
    struct OutfitRefusal
    {
        LLUUID mItemID;
        bool mRlv = false;
    };

    static bool isTeleportUnderWay();
    bool isRequestPendingToSend(const LLUUID& inv_item_id) const;
    bool scanOutfit(OutfitScan& scan) const;        // false: cannot judge now (no avatar, COF not loaded)
    bool canJudgeOutfit() const;
    void armOutfitCheck(bool new_arrival, bool settled);
    void checkOutfit();
    void refuseOutfitItem(const LLUUID& item_id, bool rlv);
    void showRefusedNotice();
    bool isOutfitTrafficBusy() const;
    S32 countOutfitNotReady(bool& cannot_judge);
    bool isOutfitReadyForTeleport();
    void gateIdle();
    void endGate();
    void onGateNotice(const LLSD& notification, const LLSD& response);

    bool mOutfitArmed = false;
    F64 mOutfitArmTime = 0.0;
    F64 mLastArrivalTime = 0.0;
    F64 mNextOutfitScan = 0.0;
    F64 mRegionCrossTime = -1000.0;                 // when the agent last crossed into a neighbour region
    S32 mLoggedCof = -1, mLoggedWorn = -1, mLoggedPhantom = -1, mLoggedMissing = -1;
    std::map<LLUUID, LLOutfitCheck::RetryState> mOutfitStates;
    std::map<LLUUID, F64> mOutfitRewear;            // item -> when it was taken off for the re-wear
    std::vector<OutfitRefusal> mOutfitRefused;      // refused in this arrival
    bool mTeleportedWhileLoading = false;           // the server teleported us while the outfit was loading

    // ---- Teleport gate ----
    bool mGateHolding = false;
    bool mGateForced = false;                       // RLVa forced teleport: goes after the limit
    bool mGateOverride = false;                     // the user chose "Teleport anyway"
    bool mGateNoticeShown = false;
    bool mGateWarned = false;                       // the forced-teleport warning was given
    F64 mGateStart = 0.0;
    LLNotificationPtr mGateNotice;
};

#endif
