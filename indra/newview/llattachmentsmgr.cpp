/**
 * @file llattachmentsmgr.cpp
 * @brief Manager for initiating attachments changes on the viewer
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

#include "llviewerprecompiledheaders.h"
#include "llattachmentsmgr.h"
#include "llselfattachmenttrace.h"
#include <sstream>

#include "llvoavatarself.h"
#include "llagent.h"
#include "llappearancemgr.h"
#include "llinventorymodel.h"
#include "llstartup.h"
#include "lltooldraganddrop.h" // pack_permissions_slam
#include "llviewerinventory.h"
#include "llviewerobject.h"
#include "llviewerobjectlist.h"
#include "llselectmgr.h"
#include "llviewerregion.h"
#include "message.h"
#include "fscommon.h"
#include "fslslbridge.h"
#include "llinventoryfunctions.h"
#include "llnotificationsutil.h"
#include "llnotifications.h"
#include "lltimer.h"
#include "llviewercontrol.h"
#include "llviewerwindow.h"
#include "lltrans.h"
// [RLVa:KB] - Checked: 2011-05-22 (RLVa-1.3.1a)
#include "rlvactions.h"
#include "rlvlocks.h"
#include "rlvhandler.h"
#include "rlvcommon.h"
// [/RLVa:KB]

const F32 COF_LINK_BATCH_TIME = 5.0F;
const F32 MAX_ATTACHMENT_REQUEST_LIFETIME = 30.0F;
const F32 MIN_RETRY_REQUEST_TIME = 5.0F;

namespace LLSelfAttachmentTrace
{
static Session& session()
{
    static Session trace;
    return trace;
}

static void flush()
{
    auto& trace = session();
    if (trace.pending() && trace.due(LLTimer::getTotalSeconds()))
    {
        std::ostringstream line;
        trace.write(line);
        LL_INFOS("SelfAttachment") << line.str() << LL_ENDL;
    }
}

void record(Event kind, const LLUUID& item, const LLUUID& root, unsigned value, const LLUUID& metadata)
{
    auto& trace = session();
    if (trace.stopped()) return;
    const double now = LLTimer::getTotalSeconds();
    trace.add(now, kind, item, root, value, metadata);
    if (trace.due(now)) flush();
}
}

// One disposition per actual create, one appearance update per batch.
// Inventory may release a callback without firing it (e.g. already linked).
class LLRegisterAttachmentCallback : public LLInventoryCallback
{
public:
    LLRegisterAttachmentCallback(const LLUUID& id, U32 serial, const LLPointer<LLInventoryCallback>& batch)
        : mItemID(id), mSerial(serial), mBatch(batch) {}

    ~LLRegisterAttachmentCallback() override
    {
        if (!mDone && !LLApp::isExiting() && LLAttachmentsMgr::instanceExists())
        {
            LLAttachmentsMgr::instance().onRegisterAttachmentComplete(mItemID, mSerial, LLUUID::null);
        }
    }

    void fire(const LLUUID& link_id) override
    {
        if (!mDone && !LLApp::isExiting() && LLAttachmentsMgr::instanceExists())
        {
            mDone = true;
            LLAttachmentsMgr::instance().onRegisterAttachmentComplete(mItemID, mSerial, link_id);
            mBatch->fire(link_id);
        }
    }
private:
    LLUUID mItemID;
    U32 mSerial;
    LLPointer<LLInventoryCallback> mBatch;
    bool mDone = false;
};

LLAttachmentsMgr::LLAttachmentsMgr():
    mAttachmentRequests("attach",MIN_RETRY_REQUEST_TIME),
    mDetachRequests("detach",MIN_RETRY_REQUEST_TIME)
{
}

LLAttachmentsMgr::~LLAttachmentsMgr()
{
}

LLAttachmentsMgr::Replacement::Replacement(const LLUUID& item_id)
    : mActive(item_id.notNull())
{
    if (mActive)
    {
        auto& current = LLAttachmentsMgr::instance().mReplacing;
        mPrevious = current;
        current = item_id;
    }
}

LLAttachmentsMgr::Replacement::~Replacement()
{
    if (mActive) LLAttachmentsMgr::instance().mReplacing = mPrevious;
}

//void LLAttachmentsMgr::addAttachmentRequest(const LLUUID& item_id,
//                                            const U8 attachment_pt,
//                                            const bool add)
// [RLVa:KB] - Checked: 2010-09-13 (RLVa-1.2.1)
bool LLAttachmentsMgr::addAttachmentRequest(const LLUUID& item_id,
                                            const U8 attachment_pt,
                                            const bool add, const bool fRlvForce /*=false*/)
// [/RLVa:KB]
{
    return queueAttachment(item_id, attachment_pt, add, fRlvForce, Source::REQUEST);
}

bool LLAttachmentsMgr::addAttachmentRestore(const LLUUID& item_id)
{
    return !isWithdrawn(item_id) && queueAttachment(item_id, 0, true, false, Source::RESTORE);
}

bool LLAttachmentsMgr::queueAttachment(const LLUUID& item_id, U8 attachment_pt, bool add,
                                      bool fRlvForce, Source source)
{
// [SL:KB] - Appearance-Fixes
    if (item_id.isNull())
        return false;
// [/SL:KB]

    LLViewerInventoryItem *item = gInventory.getItem(item_id);

    // A held request has not gone on the wire. Let a changed explicit
    // selection replace it even inside the duplicate suppression window.
    if (mAttachmentRequests.wasRequestedRecently(item_id))
    {
        const auto pending = std::find_if(mPendingAttachments.begin(), mPendingAttachments.end(),
            [&](const AttachmentsInfo& q) { return q.mItemID == item_id; });
        if (source == Source::RESTORE || pending == mPendingAttachments.end() ||
            (pending->mSource == source && pending->mAdd == add && pending->mAttachmentPt == attachment_pt))
        {
            LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Recent, item_id);
            return true;
        }
    }

    LL_DEBUGS("Avatar") << "ATT adding attachment to mPendingAttachments "
                        << (item ? item->getName() : "UNKNOWN") << " id " << item_id << LL_ENDL;

    AttachmentsInfo attachment;
    attachment.mItemID = item_id;
    attachment.mAttachmentPt = attachment_pt;
    attachment.mAdd = add;
    attachment.mSource = source;

// [RLVa:KB] - Checked: 2010-09-23 (RLVa-1.2.1)
    if ( (RlvActions::isRlvEnabled()) && (!fRlvForce) && (gRlvAttachmentLocks.hasLockedAttachmentPoint(RLV_LOCK_ANY)) && (gAgentWearables.areInitialAttachmentsRequested()) )
    {
        const LLInventoryItem* pItem = gInventory.getItem(item_id);
        if (!pItem)
            return false;

        LLViewerJointAttachment* pAttachPt = NULL;
        ERlvWearMask eWearMask = gRlvAttachmentLocks.canAttach(pItem, &pAttachPt);
        if ( ((add) && ((RLV_WEAR_ADD & eWearMask) == 0)) || ((!add) && ((RLV_WEAR_REPLACE & eWearMask) == 0)) )
            return false;

        if ( (0 == attachment_pt) && (NULL != pAttachPt) )
            attachment.mAttachmentPt = RlvAttachPtLookup::getAttachPointIndex(pAttachPt);
        // A fulfilled restore never goes to the simulator. Do not leave a
        // watchdog entry that could mask a subsequent explicit replacement.
        if (source == Source::RESTORE) attachment.mWatchRestore = true;
        else RlvAttachmentLockWatchdog::instance().onWearAttachment(pItem, add ? RLV_WEAR_ADD : RLV_WEAR_REPLACE);
        attachment.mAdd = true;
    }
// [/RLVa:KB]

    // Queued and held (a teleport is under way): a second entry would send it twice.  The newer request
    // replaces it when the attachment point or the mode differs.
    if (source == Source::REQUEST)
    {
        selectAttachment(item_id);
    }
    // Reacquire after the restriction callbacks above.
    for (AttachmentsInfo& queued : mPendingAttachments)
    {
        if (queued.mItemID == item_id)
        {
            if (source == Source::RESTORE) return true;
            queued = attachment;
            mAttachmentRequests.addTime(item_id);
            LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Coalesce, item_id);
            return true;
        }
    }

    mPendingAttachments.push_back(attachment);
    LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Queue, item_id, {},
                                  attachment.mAttachmentPt | (attachment.mAdd ? ATTACHMENT_ADD : 0));

    mAttachmentRequests.addTime(item_id);
    return true;
}

void LLAttachmentsMgr::onAttachmentRequested(const LLUUID& item_id)
{
    if (item_id.isNull())
        return;

    LLViewerInventoryItem *item = gInventory.getItem(item_id);
    LL_DEBUGS("Avatar") << "ATT attachment was requested "
                        << (item ? item->getName() : "UNKNOWN") << " id " << item_id << LL_ENDL;
    selectAttachment(item_id);
    mAwaitingArrival[item_id] = ArrivalIntent::ADD;
    mAttachmentRequests.addTime(item_id);
}

void LLAttachmentsMgr::selectAttachment(const LLUUID& item_id)
{
    if (mAwaitingArrival.count(item_id))
    {
        mAwaitingArrival[item_id] = ArrivalIntent::ADD;
    }
    if (auto link = mLinkCallbacks.find(item_id); link != mLinkCallbacks.end())
    {
        link->second.intent = LinkIntent::KEEP;
    }
}

void LLAttachmentsMgr::reselectOutfitItem(const LLUUID& item_id)
{
    if (auto it = mAwaitingArrival.find(item_id); it != mAwaitingArrival.end())
    {
        if (it->second == ArrivalIntent::UNLINKING)
            it->second = ArrivalIntent::RESELECTED;
        else if (it->second != ArrivalIntent::RESELECTED && it->second != ArrivalIntent::SATISFIED)
            it->second = ArrivalIntent::RESTORE;
    }
    if (auto it = mLinkCallbacks.find(item_id); it != mLinkCallbacks.end())
    {
        it->second.intent = LinkIntent::KEEP;
    }
}

// static
void LLAttachmentsMgr::onIdle(void *)
{
    LLAttachmentsMgr::instance().onIdle();
}

void LLAttachmentsMgr::onIdle()
{
    LLSelfAttachmentTrace::flush();
    // Make sure we got a region before trying anything else
    if( !gAgent.getRegion() )
    {
        return;
    }

    if (LLApp::isExiting())
    {
        return;
    }

    // A request sent while a teleport is under way goes to the region being left and is lost: hold the
    // requests until the destination is the current region
    if (!isTeleportUnderWay())
    {
        requestPendingAttachments();
    }

    linkRecentlyArrivedAttachments();

    expireOldAttachmentRequests();

    expireOldDetachRequests();

    if (mArrivalNoticePending)
    {
        notifyOnArrival();
    }

    gateIdle();

    spamStatusInfo();
}

// static
bool LLAttachmentsMgr::isTeleportUnderWay()
{
    // TELEPORT_PENDING is a held teleport (maturity or outfit gate): the region is still the current one, and
    // the gate waits for exactly these requests.  TELEPORT_LOCAL stays in the region.
    switch (gAgent.getTeleportState())
    {
        case LLAgent::TELEPORT_START:
        case LLAgent::TELEPORT_REQUESTED:
        case LLAgent::TELEPORT_MOVING:
        case LLAgent::TELEPORT_START_ARRIVAL:
        case LLAgent::TELEPORT_ARRIVING:
            return true;
        default:
            return false;
    }
}

void LLAttachmentsMgr::requestPendingAttachments()
{
    if (mPendingAttachments.size())
    {
        requestAttachments(mPendingAttachments);
    }
}

static bool complete_attachment_cof()
{
    auto& appearance = LLAppearanceMgr::instance();
    return appearance.getCOFVersion() != LLViewerInventoryCategory::VERSION_UNKNOWN &&
           gInventory.isCategoryComplete(appearance.getCOF());
}

// Firestorm FIRE-6070: at most one valid inventory request per idle tick.
// Discard satisfied automatic restores before constructing any message.
void LLAttachmentsMgr::requestAttachments(attachments_vec_t& attachment_requests)
{
    if (!gAgent.getRegion()) return;

    while (!attachment_requests.empty())
    {
        AttachmentsInfo& attachment = attachment_requests.front();
        const LLUUID id = attachment.mItemID;
        const bool restore = attachment.mSource == Source::RESTORE;
        LLViewerInventoryItem* item = gInventory.getItem(id);
        const bool satisfied = restore && (item || !mAttachmentRequests.count(id)) &&
                               !mDetachRequests.count(id) && isReallyWorn(id);
        const bool wait_cof = restore && item && !satisfied && !complete_attachment_cof();
        const bool missing_link = restore && item && !satisfied &&
            ((wait_cof && attachment.mMissingSince >= 0.) || !LLAppearanceMgr::instance().isLinkedInCOF(id));
        if (id.isNull() || isWithdrawn(id) || satisfied || (missing_link && !wait_cof))
        {
            if (satisfied && !isWithdrawn(id)) mAwaitingArrival[id] = ArrivalIntent::SATISFIED;
            mAttachmentRequests.erase(id);
            attachment_requests.pop_front();
            continue;
        }

        if (!item || missing_link)
        {
            // A link and its target can become available in either order.
            // Rotate just this entry until inventory catches up.
            const F64 now = LLTimer::getTotalSeconds();
            if (attachment.mMissingSince < 0.)
            {
                attachment.mMissingSince = now;
                if (!item) LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::NoItem, id);
            }
            if (now - attachment.mMissingSince <= MAX_ATTACHMENT_REQUEST_LIFETIME)
            {
                if (attachment_requests.size() > 1)
                {
                    attachment_requests.push_back(attachment);
                    attachment_requests.pop_front();
                }
            }
            else
            {
                LL_WARNS("Avatar") << "ATT inventory item unavailable at dispatch " << id << LL_ENDL;
                mAttachmentRequests.erase(id);
                attachment_requests.pop_front();
            }
            return;
        }

        const U8 point = static_cast<U8>(attachment.mAttachmentPt | (attachment.mAdd ? ATTACHMENT_ADD : 0));
        const bool refresh = attachment.mSource == Source::REFRESH;
        if (attachment.mWatchRestore && RlvActions::isRlvEnabled())
        {
            RlvAttachmentLockWatchdog::instance().onWearAttachment(item, RLV_WEAR_ADD);
        }
        attachment_requests.pop_front();

        LLUUID compound_msg_id;
        compound_msg_id.generate();
        LLMessageSystem* msg = gMessageSystem;
        msg->newMessageFast(_PREHASH_RezMultipleAttachmentsFromInv);
        msg->nextBlockFast(_PREHASH_AgentData);
        msg->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
        msg->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
        msg->nextBlockFast(_PREHASH_HeaderData);
        msg->addUUIDFast(_PREHASH_CompoundMsgID, compound_msg_id);
        msg->addU8Fast(_PREHASH_TotalObjects, 1);
        msg->addBOOLFast(_PREHASH_FirstDetachAll, false);
        msg->nextBlockFast(_PREHASH_ObjectData);
        msg->addUUIDFast(_PREHASH_ItemID, item->getLinkedUUID());
        msg->addUUIDFast(_PREHASH_OwnerID, item->getPermissions().getOwner());
        msg->addU8Fast(_PREHASH_AttachmentPt, point);
        pack_permissions_slam(msg, item->getFlags(), item->getPermissions());
        msg->addStringFast(_PREHASH_Name, item->getName());
        msg->addStringFast(_PREHASH_Description, item->getDescription());

        mAttachmentRequests.addTime(id);
        // Refresh can repeat an identified root before its COF link arrives.
        // Preserve the restore's authority across that second registration.
        auto& intent = mAwaitingArrival[id];
        const bool repeat = refresh && (intent == ArrivalIntent::SATISFIED || intent == ArrivalIntent::RESTORE ||
                                        intent == ArrivalIntent::RESELECTED ||
                                        LLAppearanceMgr::instance().isLinkedInCOF(id));
        intent = restore || repeat ? ArrivalIntent::RESTORE : ArrivalIntent::ADD;
        msg->sendReliable(gAgent.getRegion()->getHost());
        LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Send, id, {}, point);
        return;
    }
}

void LLAttachmentsMgr::linkRecentlyArrivedAttachments()
{
    // Keep an absent target cancellable here. The generic deferred inventory
    // observer cannot know whether an attachment has since been taken off.
    for (auto it = mUnresolvedLinkTargets.begin(); it != mUnresolvedLinkTargets.end(); )
    {
        const LLUUID id = *it;
        const auto request = mLinkCallbacks.find(id);
        const bool present = gInventory.getItem(id) != nullptr;
        if (!present && request != mLinkCallbacks.end() &&
            LLTimer::getTotalSeconds() - request->second.sent <= MAX_ATTACHMENT_REQUEST_LIFETIME)
        {
            ++it;
            continue;
        }
        it = mUnresolvedLinkTargets.erase(it);
        mPendingAttachLinks.erase(id);
        mLinkCallbacks.erase(id);
        if (present && !isWithdrawn(id))
        {
            mRecentlyArrivedAttachments.insert(id);
        }
    }

    if (mRecentlyArrivedAttachments.size())
    {
        if (!LLAppearanceMgr::instance().getAttachmentInvLinkEnable())
        {
            return;
        }

        // One or more attachments have arrived but have not yet been
        // processed for COF links
        if (mAttachmentRequests.empty())
        {
            // Not waiting for any more.
            LL_DEBUGS("Avatar") << "ATT all pending attachments have arrived after "
                                << mCOFLinkBatchTimer.getElapsedTimeF32() << " seconds" << LL_ENDL;
        }
        else if (mCOFLinkBatchTimer.getElapsedTimeF32() > COF_LINK_BATCH_TIME)
        {
            LL_DEBUGS("Avatar") << "ATT " << mAttachmentRequests.size()
                                << " pending attachments have not arrived, but wait time exceeded" << LL_ENDL;
        }
        else
        {
            return;
        }

        if (LLAppearanceMgr::instance().getCOFVersion() == LLViewerInventoryCategory::VERSION_UNKNOWN)
        {
            // Wait for cof to load
            LL_DEBUGS_ONCE("Avatar") << "Received atachments, but cof isn't loaded yet, postponing processing" << LL_ENDL;
            return;
        }

        LL_DEBUGS("Avatar") << "ATT checking COF linkability for " << mRecentlyArrivedAttachments.size()
                            << " recently arrived items" << LL_ENDL;

        uuid_vec_t ids_to_link;
        for (std::set<LLUUID>::iterator it = mRecentlyArrivedAttachments.begin();
             it != mRecentlyArrivedAttachments.end(); ++it)
        {
            if (it->notNull() && !isWithdrawn(*it) && isAgentAvatarValid() &&
                gAgentAvatarp->isWearingAttachment(*it) &&
                !gAgentAvatarp->getWornAttachment(*it)->isTempAttachment() && // Don't link temp attachments in COF!
                !LLAppearanceMgr::instance().isLinkedInCOF(*it))
            {
                LLUUID item_id = *it;
                LLViewerInventoryItem *item = gInventory.getItem(item_id);
                LL_DEBUGS("Avatar") << "ATT adding COF link for attachment "
                                    << (item ? item->getName() : "UNKNOWN") << " " << item_id << LL_ENDL;
                if (!item)
                {
                    if (mPendingAttachLinks.insert(item_id).second)
                    {
                        mLinkCallbacks[item_id] = {LLTimer::getTotalSeconds(), LinkIntent::CHECK_WORN, 0};
                        mUnresolvedLinkTargets.insert(item_id);
                    }
                    continue;
                }
                ids_to_link.push_back(item_id);
            }
        }
        mRecentlyArrivedAttachments.clear();
        if (ids_to_link.size())
        {
            LLPointer<LLInventoryCallback> batch = new LLRequestServerAppearanceUpdateOnDestroy();
            for (const LLUUID& id_item: ids_to_link)
            {
                if (!isWithdrawn(id_item) && mPendingAttachLinks.insert(id_item).second)
                {
                    const U32 serial = ++mLinkSerial;
                    mLinkCallbacks[id_item] = {LLTimer::getTotalSeconds(), LinkIntent::CHECK_WORN, serial};
                    LLPointer<LLInventoryCallback> cb = new LLRegisterAttachmentCallback(id_item, serial, batch);
                    LLAppearanceMgr::instance().addCOFItemLink(id_item, cb);
                }
            }
        }
    }
}

bool LLAttachmentsMgr::getPendingAttachments(std::set<LLUUID>& ids) const
{
    ids.clear();

    // Returns the combined set of attachments that are pending link creation and those that currently have an ongoing link creation process.
    set_union(mRecentlyArrivedAttachments.begin(), mRecentlyArrivedAttachments.end(), mPendingAttachLinks.begin(), mPendingAttachLinks.end(), std::inserter(ids, ids.begin()));

    return !ids.empty();
}

void LLAttachmentsMgr::clearPendingAttachmentLink(const LLUUID& idItem)
{
    mPendingAttachLinks.erase(idItem);
    if (mUnresolvedLinkTargets.erase(idItem)) mLinkCallbacks.erase(idItem);
}

void LLAttachmentsMgr::onRegisterAttachmentComplete(const LLUUID& item_id, U32 serial, const LLUUID& link_id)
{
    // An older create cannot complete a newer request for the same item.
    LinkIntent intent = LinkIntent::CHECK_WORN;
    const auto request = mLinkCallbacks.find(item_id);
    if (request != mLinkCallbacks.end())
    {
        intent = request->second.intent;
        if (request->second.serial == serial)
        {
            mPendingAttachLinks.erase(item_id);
            mLinkCallbacks.erase(request);
        }
    }
    // Only the link this callback actually created may be retired. A fresh
    // selection may have put another link for the same base item in the COF.
    if (link_id.notNull() && link_id != item_id && isAgentAvatarValid() &&
        (intent == LinkIntent::REMOVE ||
         (intent == LinkIntent::CHECK_WORN && !keepAttachmentLink(item_id))) &&
        gInventory.getLinkedItemID(link_id) == item_id &&
        gInventory.isObjectDescendentOf(link_id, LLAppearanceMgr::instance().getCOF()) &&
        !isDetachBlocked(gInventory.getItem(item_id)))
    {
        remove_inventory_item(link_id, nullptr);
    }
}

LLAttachmentsMgr::LLItemRequestTimes::LLItemRequestTimes(const std::string& op_name, F32 timeout):
    mTimeout(timeout),
    mOpName(op_name)
{
}

void LLAttachmentsMgr::LLItemRequestTimes::addTime(const LLUUID& inv_item_id)
{
    LLInventoryItem *item = gInventory.getItem(inv_item_id);
    LL_DEBUGS("Avatar") << "ATT " << mOpName << " adding request time " << (item ? item->getName() : "UNKNOWN") << " " << inv_item_id << LL_ENDL;
    LLTimer current_time;
    (*this)[inv_item_id] = current_time;
}

void LLAttachmentsMgr::LLItemRequestTimes::removeTime(const LLUUID& inv_item_id)
{
    LLInventoryItem *item = gInventory.getItem(inv_item_id);
    auto remove_count = (*this).erase(inv_item_id);
    if (remove_count)
    {
        LL_DEBUGS("Avatar") << "ATT " << mOpName << " removing request time "
                            << (item ? item->getName() : "UNKNOWN") << " " << inv_item_id << LL_ENDL;
    }
}

bool LLAttachmentsMgr::LLItemRequestTimes::getTime(const LLUUID& inv_item_id, LLTimer& timer) const
{
    std::map<LLUUID,LLTimer>::const_iterator it = (*this).find(inv_item_id);
    if (it != (*this).end())
    {
        timer = it->second;
        return true;
    }
    return false;
}

bool LLAttachmentsMgr::LLItemRequestTimes::wasRequestedRecently(const LLUUID& inv_item_id) const
{
    LLTimer request_time;
    if (getTime(inv_item_id, request_time))
    {
        F32 request_time_elapsed = request_time.getElapsedTimeF32();
        return request_time_elapsed < mTimeout;
    }
    else
    {
        return false;
    }
}

// If we've been waiting for an attachment a long time, we want to
// forget the request, because if the request is invalid (say the
// object does not exist), the existence of a request that never goes
// away will gum up the COF batch logic, causing it to always wait for
// the timeout. Expiring a request means if the item does show up
// late, the COF link request may not get properly batched up, but
// behavior will be no worse than before we had the batching mechanism
// in place; the COF link will still be created, but extra
// requestServerAppearanceUpdate() calls may occur.
void LLAttachmentsMgr::expireOldAttachmentRequests()
{
    for (std::map<LLUUID,LLTimer>::iterator it = mAttachmentRequests.begin();
         it != mAttachmentRequests.end(); )
    {
        std::map<LLUUID,LLTimer>::iterator curr_it = it;
        ++it;
        if (curr_it->second.getElapsedTimeF32() > MAX_ATTACHMENT_REQUEST_LIFETIME)
        {
            if (isRequestPendingToSend(curr_it->first))
            {
                // Held (a teleport is under way): not sent yet, so it has not been waiting
                continue;
            }
            LLInventoryItem *item = gInventory.getItem(curr_it->first);
            LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Expire, curr_it->first, {},
                                          isReallyWorn(curr_it->first));
            LL_WARNS("Avatar") << "ATT expiring request for attachment "
                                << (item ? item->getName() : "UNKNOWN") << " item_id " << curr_it->first
                                << " after " << MAX_ATTACHMENT_REQUEST_LIFETIME << " seconds" << LL_ENDL;
            mAttachmentRequests.erase(curr_it);
        }
    }
}

bool LLAttachmentsMgr::isRequestPendingToSend(const LLUUID& inv_item_id) const
{
    for (const AttachmentsInfo& info : mPendingAttachments)
    {
        if (info.mItemID == inv_item_id)
        {
            return true;
        }
    }
    return false;
}

void LLAttachmentsMgr::expireOldDetachRequests()
{
    for (std::map<LLUUID,LLTimer>::iterator it = mDetachRequests.begin();
         it != mDetachRequests.end(); )
    {
        std::map<LLUUID,LLTimer>::iterator curr_it = it;
        ++it;
        if (curr_it->second.getElapsedTimeF32() > MAX_ATTACHMENT_REQUEST_LIFETIME)
        {
            LLInventoryItem *item = gInventory.getItem(curr_it->first);
            LL_WARNS("Avatar") << "ATT expiring request for detach "
                                << (item ? item->getName() : "UNKNOWN") << " item_id " << curr_it->first
                                << " after " << MAX_ATTACHMENT_REQUEST_LIFETIME << " seconds" << LL_ENDL;
            mDetachRequests.erase(curr_it);
        }
    }
}

bool LLAttachmentsMgr::hasExplicitRequest(const LLUUID& item_id) const
{
    const auto sent = mAwaitingArrival.find(item_id);
    if (sent != mAwaitingArrival.end() && sent->second == ArrivalIntent::ADD) return true;
    return std::any_of(mPendingAttachments.begin(), mPendingAttachments.end(),
        [&](const AttachmentsInfo& q) { return q.mItemID == item_id && q.mSource != Source::RESTORE; });
}

bool LLAttachmentsMgr::acceptsLateAttachment(const LLUUID& item_id) const
{
    if (item_id.isNull() || isWithdrawn(item_id)) return false;
    if (hasExplicitRequest(item_id)) return true;
    if (auto it = mAwaitingArrival.find(item_id); it != mAwaitingArrival.end() &&
        it->second == ArrivalIntent::RESELECTED) return true;
    if (mDetachRequests.count(item_id)) return false;
    return !complete_attachment_cof() || LLAppearanceMgr::instance().isLinkedInCOF(item_id);
}

void LLAttachmentsMgr::onAttachmentArrived(const LLUUID& inv_item_id, bool late)
{
    if (inv_item_id.isNull()) return;
    // A delayed identity can settle an existing restore, including one
    // before COF loading. It cannot itself authorize a new inventory link.
    const bool identify_only = late && !hasExplicitRequest(inv_item_id);
    LLTimer timer;
    bool expected = mAttachmentRequests.getTime(inv_item_id, timer);
    LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Arrive, inv_item_id, {}, expected);
    if (!expected && LLStartUp::getStartupState() > STATE_WEARABLES_WAIT)
    {
        LLInventoryItem *item = gInventory.getItem(inv_item_id);
        LL_WARNS() << "ATT Attachment was unexpected or arrived after " << MAX_ATTACHMENT_REQUEST_LIFETIME << " seconds: "
                   << (item ? item->getName() : "UNKNOWN") << " id " << inv_item_id << LL_ENDL;
    }
    mAttachmentRequests.removeTime(inv_item_id);
    mLastArrivalTime = LLTimer::getTotalSeconds();
    if (auto it = mAwaitingArrival.find(inv_item_id); it != mAwaitingArrival.end())
    {
        // A duplicate registration or refresh of the late object must not
        // put it back either. Forget it when it leaves or is selected again.
        if (isWithdrawn(inv_item_id))
        {
            it->second = ArrivalIntent::OBSOLETE;
            return;
        }
        if (it->second == ArrivalIntent::RESELECTED)
        {
            it->second = ArrivalIntent::SATISFIED;
            return;
        }
        if (it->second == ArrivalIntent::RESTORE || it->second == ArrivalIntent::SATISFIED)
        {
            if (!complete_attachment_cof() || LLAppearanceMgr::instance().isLinkedInCOF(inv_item_id))
            {
                it->second = ArrivalIntent::SATISFIED;
            }
            else
            {
                it->second = ArrivalIntent::OBSOLETE;
            }
            return;
        }
        mAwaitingArrival.erase(it);
    }
    if (identify_only || (expected && std::any_of(mPendingAttachments.begin(), mPendingAttachments.end(),
        [&](const AttachmentsInfo& q) { return q.mItemID == inv_item_id && q.mSource == Source::RESTORE; })))
    {
        mAwaitingArrival[inv_item_id] = ArrivalIntent::SATISFIED;
        return;
    }
    if (expected && mAttachmentRequests.empty())
    {
        // mAttachmentRequests just emptied out
        LL_DEBUGS("Avatar") << "ATT all active attachment requests have completed" << LL_ENDL;
    }
    if (mRecentlyArrivedAttachments.empty())
    {
        // Start the timer for sending off a COF link batch.
        mCOFLinkBatchTimer.reset();
    }
    mRecentlyArrivedAttachments.insert(inv_item_id);
}

void LLAttachmentsMgr::removeFromOutfit(const LLUUID& item_id)
{
    if (item_id.isNull()) return;
    // A later explicit Add needs its own fresh evidence, even if the old
    // root has not yet left the scene.
    for (auto& entry : mHeldIdentities)
        if (entry.second.item == item_id) entry.second.visit = -1.;
    LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Withdraw, item_id);
    // An unsent request can be cancelled outright. Sent objects and sent link
    // creations complete independently and may arrive in either order.
    std::erase_if(mPendingAttachments,
        [&](const AttachmentsInfo& info) { return info.mItemID == item_id; });
    mAttachmentRequests.erase(item_id);
    const bool arrived = mRecentlyArrivedAttachments.erase(item_id) != 0;
    if (auto it = mAwaitingArrival.find(item_id); it != mAwaitingArrival.end())
    {
        if (it->second == ArrivalIntent::RESELECTED)
        {
            it->second = ArrivalIntent::UNLINKING;
        }
        else if (it->second == ArrivalIntent::SATISFIED)
        {
            it->second = ArrivalIntent::OBSOLETE;
        }
        else if (it->second != ArrivalIntent::OBSOLETE && it->second != ArrivalIntent::UNLINKING)
        {
            it->second = ArrivalIntent::CANCELLED;
        }
    }
    else if (arrived || (isAgentAvatarValid() && gAgentAvatarp->isWearingAttachment(item_id)))
    {
        mAwaitingArrival.emplace(item_id, ArrivalIntent::OBSOLETE);
    }
    else if (LLAppearanceMgr::instance().isLinkedInCOF(item_id))
    {
        // A self root can be bound before its inventory identity arrives.
        // The old link is still visible until the inventory service replies.
        mAwaitingArrival.emplace(item_id, ArrivalIntent::UNLINKING);
    }
    if (auto link = mLinkCallbacks.find(item_id); link != mLinkCallbacks.end())
    {
        link->second.intent = LinkIntent::REMOVE;
        clearPendingAttachmentLink(item_id);
    }
}

void LLAttachmentsMgr::clearUnlinkedWithdrawals()
{
    // Only called while applying a complete COF. Check raw links because the
    // planner's AT_OBJECT list omits a link whose base is still loading.
    std::erase_if(mAwaitingArrival, [](const auto& entry)
    {
        if (entry.second != ArrivalIntent::UNLINKING && entry.second != ArrivalIntent::RESELECTED)
            return false;
        const bool linked = LLAppearanceMgr::instance().isLinkedInCOF(entry.first);
        return entry.second == ArrivalIntent::UNLINKING ? !linked : linked;
    });
}

void LLAttachmentsMgr::replaceOutfit(const std::set<LLUUID>& wanted)
{
    // Snapshot before cancelling. An item can be waiting at more than one stage.
    std::set<LLUUID> pending;
    getPendingAttachments(pending);
    // A settled item can still have an older COF link until the asynchronous
    // replacement finishes. A late name/value must not adopt that selection.
    LLInventoryModel::cat_array_t cats;
    LLInventoryModel::item_array_t previous;
    LLIsType is_object(LLAssetType::AT_OBJECT);
    gInventory.collectDescendentsIf(LLAppearanceMgr::instance().getCOF(), cats, previous,
                                    LLInventoryModel::EXCLUDE_TRASH, is_object);
    for (const auto& link : previous)
    {
        if (link) pending.insert(link->getLinkedUUID());
    }
    for (const auto& request : mPendingAttachments)
    {
        pending.insert(request.mItemID);
    }
    for (auto& [id, link] : mLinkCallbacks)
    {
        if (wanted.count(id))
        {
            link.intent = LinkIntent::KEEP;
        }
        else if (link.intent != LinkIntent::REMOVE)
        {
            pending.insert(id);
        }
    }
    for (auto& [id, intent] : mAwaitingArrival)
    {
        if (wanted.count(id))
        {
            reselectOutfitItem(id);
        }
        else if (intent != ArrivalIntent::CANCELLED && intent != ArrivalIntent::OBSOLETE &&
                 intent != ArrivalIntent::UNLINKING)
        {
            pending.insert(id);
        }
    }
    for (const LLUUID& id : pending)
    {
        if (!wanted.count(id))
        {
            removeFromOutfit(id);
        }
    }
}

bool LLAttachmentsMgr::isWithdrawn(const LLUUID& item_id) const
{
    const auto it = mAwaitingArrival.find(item_id);
    return it != mAwaitingArrival.end()
        && (it->second == ArrivalIntent::CANCELLED || it->second == ArrivalIntent::OBSOLETE ||
            it->second == ArrivalIntent::UNLINKING);
}

bool LLAttachmentsMgr::keepAttachmentLink(const LLUUID& item_id) const
{
    return item_id.notNull() && !isWithdrawn(item_id) &&
        (mReplacing == item_id || mAttachmentRequests.count(item_id) || isRequestPendingToSend(item_id)
        || (isAgentAvatarValid() && gAgentAvatarp->isWearingAttachment(item_id)));
}

void LLAttachmentsMgr::onDetachRequested(const LLUUID& inv_item_id)
{
    if (inv_item_id.isNull()) return;
    // The user (or an outfit change) takes the item off: its COF link goes with it
    removeFromOutfit(inv_item_id);
    mDetachRequests.addTime(inv_item_id);
}

void LLAttachmentsMgr::holdBoundIdentity(const LLViewerObject& object, const LLUUID& item_id)
{
    mHeldIdentities.insert_or_assign(object.getID(), BoundIdentity{
        item_id, object.getAttachmentMetadataPacket(), gAgent.getRegionChangeStartTime()});
}

void LLAttachmentsMgr::endBoundIdentity(LLViewerObject& object)
{
    auto held = mHeldIdentities.extract(object.getID());
    if (held.empty() || object.getAttachmentItemID().notNull()) return;
    // A new parent update can carry fresh names before removing the old
    // parent. Discard only the field that belonged to the old binding.
    const auto& claim = held.mapped();
    if (object.getAttachmentMetadataPacket() == claim.packet &&
        object.getAttachmentItemIDFromNV() == claim.item)
        object.removeNVPair("AttachItemID");
}

void LLAttachmentsMgr::reconsiderBoundIdentity(const LLUUID& item_id)
{
    if (mHeldIdentities.empty() || mReplacing == item_id || LLApp::isExiting() ||
        !isAgentAvatarValid() || !acceptsLateAttachment(item_id)) return;

    LLViewerObject* candidate = nullptr;
    for (const auto& [root, claim] : mHeldIdentities)
    {
        if (claim.item != item_id || claim.visit != gAgent.getRegionChangeStartTime()) continue;
        auto* object = gObjectList.findObject(root);
        if (!object || object->isDead() || object->getParent() != gAgentAvatarp.get() ||
            object->getAttachmentItemID().notNull() || !isAnnouncedByCurrentRegion(object) ||
            object->getAttachmentMetadataPacket() != claim.packet ||
            object->getAttachmentItemIDFromNV() != item_id) continue;
        if (candidate) return; // ambiguous, wait for fresh evidence
        candidate = object;
    }
    // The usual resolver rechecks the joint, wearer and any other owner.
    if (candidate) gAgentAvatarp->resolveAttachmentIdentity(candidate);
}

void LLAttachmentsMgr::onDetachCompleted(const LLUUID& inv_item_id)
{
    if (inv_item_id.isNull()) return;
    reconsiderBoundIdentity(inv_item_id);
    if (auto it = mAwaitingArrival.find(inv_item_id);
        it != mAwaitingArrival.end() && mReplacing != inv_item_id &&
        (it->second == ArrivalIntent::OBSOLETE || it->second == ArrivalIntent::SATISFIED) &&
        isAgentAvatarValid() && !gAgentAvatarp->isWearingAttachment(inv_item_id))
    {
        mAwaitingArrival.erase(it);
    }
    if (mReplacing != inv_item_id && (!isAgentAvatarValid() || !gAgentAvatarp->isWearingAttachment(inv_item_id)))
        clearPendingAttachmentLink(inv_item_id);

    LLTimer timer;
    LLInventoryItem *item = gInventory.getItem(inv_item_id);
    if (mDetachRequests.getTime(inv_item_id, timer))
    {
        LL_DEBUGS("Avatar") << "ATT detach completed after " << timer.getElapsedTimeF32()
                            << " seconds for " << (item ? item->getName() : "UNKNOWN") << " " << inv_item_id << LL_ENDL;
        mDetachRequests.removeTime(inv_item_id);
        if (mDetachRequests.empty())
        {
            LL_DEBUGS("Avatar") << "ATT all detach requests have completed" << LL_ENDL;
        }
    }
    else if (!LLApp::isExiting())
    {
        LL_WARNS() << "ATT unexpected detach for "
                   << (item ? item->getName() : "UNKNOWN") << " id " << inv_item_id << LL_ENDL;
    }
    else
    {
        LL_DEBUGS("Avatar") << "ATT detach on shutdown for " << (item ? item->getName() : "UNKNOWN") << " " << inv_item_id << LL_ENDL;
    }
}

bool LLAttachmentsMgr::isAttachmentStateComplete() const
{
    return  mPendingAttachments.empty()
        && mAttachmentRequests.empty()
        && mDetachRequests.empty()
        && mRecentlyArrivedAttachments.empty()
        && mPendingAttachLinks.empty();
 }

void LLAttachmentsMgr::spamStatusInfo()
{
#if 0
    static LLTimer spam_timer;
    const F32 spam_frequency = 100.0F;

    if (spam_timer.getElapsedTimeF32() > spam_frequency)
    {
        spam_timer.reset();

        LLInventoryModel::cat_array_t cat_array;
        LLInventoryModel::item_array_t item_array;
        gInventory.collectDescendents(LLAppearanceMgr::instance().getCOF(),
                                      cat_array,item_array,LLInventoryModel::EXCLUDE_TRASH);
        for (S32 i=0; i<item_array.size(); i++)
        {
            const LLViewerInventoryItem* inv_item = item_array.at(i).get();
            if (inv_item->getType() == LLAssetType::AT_OBJECT)
            {
                LL_DEBUGS("Avatar") << "item_id: " << inv_item->getUUID()
                                    << " linked_item_id: " << inv_item->getLinkedUUID()
                                    << " name: " << inv_item->getName()
                                    << " parent: " << inv_item->getParentUUID()
                                    << LL_ENDL;
            }
        }
    }
#endif
}

// [SL:KB] - Patch: Appearance-PhantomAttach | Checked: Catznip-5.0
void LLAttachmentsMgr::refreshAttachments()
{
    if (!isAgentAvatarValid())
        return;

    for (const auto& kvpAttachPt : gAgentAvatarp->mAttachmentPoints)
    {
        for (const LLViewerObject* pAttachObj : kvpAttachPt.second->mAttachedObjects)
        {
            const LLUUID& idItem = pAttachObj->getAttachmentItemID();
            if (idItem.isNull() || isWithdrawn(idItem) || mDetachRequests.count(idItem)
                || mAttachmentRequests.wasRequestedRecently(idItem) || pAttachObj->isTempAttachment())
                continue;

            AttachmentsInfo attachment;
            attachment.mItemID = idItem;
            attachment.mAttachmentPt = static_cast<U8>(kvpAttachPt.first);
            attachment.mAdd = true;
            attachment.mSource = Source::REFRESH;
            const auto held = std::find_if(mPendingAttachments.begin(), mPendingAttachments.end(),
                [&](const AttachmentsInfo& q) { return q.mItemID == idItem; });
            if (held == mPendingAttachments.end())
                mPendingAttachments.push_back(attachment);
            else if (held->mSource == Source::RESTORE && isReallyWorn(idItem))
                *held = attachment;
            else
                continue; // preserve an existing user action or refresh
            LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Refresh, idItem, {}, attachment.mAttachmentPt);
            mAttachmentRequests.addTime(idItem);
        }
    }
}
// [/SL:KB]


//-----------------------------------------------------------------------------
// The teleport gate and forced-teleport notice only observe the current outfit.
//-----------------------------------------------------------------------------

// static
bool LLAttachmentsMgr::isAnnouncedByCurrentRegion(const LLViewerObject* objectp)
{
    if (!objectp || !gAgent.getRegion())
    {
        return false;
    }
    return LLOutfitCheck::isReallyWorn(true, objectp->mLastUpdateHost == gAgent.getRegionHost(),
                                       objectp->mLastUpdateTime, gAgent.getRegionChangeStartTime());
}

bool LLAttachmentsMgr::isReallyWorn(const LLUUID& inv_item_id) const
{
    if (inv_item_id.isNull() || !isAgentAvatarValid())
    {
        return false;
    }
    const LLUUID& base_item_id = gInventory.getLinkedItemID(inv_item_id);
    for (const auto& kvpAttachPt : gAgentAvatarp->mAttachmentPoints)
    {
        for (const LLViewerObject* pAttachObj : kvpAttachPt.second->mAttachedObjects)
        {
            if (pAttachObj && pAttachObj->getAttachmentItemID() == base_item_id
                && isAnnouncedByCurrentRegion(pAttachObj))
            {
                return true;
            }
        }
    }
    return false;
}

// Can the outfit be compared with the COF now?
bool LLAttachmentsMgr::canJudgeOutfit() const
{
    return isAgentAvatarValid()
        && LLStartUp::getStartupState() >= STATE_STARTED
        && LLAppearanceMgr::instance().getCOFVersion() != LLViewerInventoryCategory::VERSION_UNKNOWN
        && !LLAppearanceMgr::instance().isOutfitChangeRunning();
}

bool LLAttachmentsMgr::countMissingAttachments(S32& missing) const
{
    missing = 0;
    if (!canJudgeOutfit())
    {
        return false;
    }

    LLInventoryModel::cat_array_t cats;
    LLInventoryModel::item_array_t items;
    LLIsType is_object(LLAssetType::AT_OBJECT);
    gInventory.collectDescendentsIf(LLAppearanceMgr::instance().getCOF(), cats, items,
                                    LLInventoryModel::EXCLUDE_TRASH, is_object);

    const LLViewerInventoryItem* bridge = FSLSLBridge::instance().getBridge();
    const std::string bridge_name = FSLSLBridge::instance().currentFullName();

    std::set<LLUUID> seen;
    for (const LLPointer<LLViewerInventoryItem>& link : items)
    {
        const LLUUID& item_id = link->getLinkedUUID();
        const LLViewerInventoryItem* item = gInventory.getItem(item_id);
        if (item_id.isNull() || !item || !seen.insert(item_id).second)
        {
            continue;
        }
        // Not the bridge, and not an item that is being taken off
        LLTimer detaching;
        if ((bridge && bridge->getUUID() == item_id)
            || (!bridge_name.empty() && item->getName() == bridge_name)
            || mDetachRequests.getTime(item_id, detaching))
        {
            continue;
        }

        if (!isReallyWorn(item_id))
        {
            ++missing;
        }
    }
    return true;
}

void LLAttachmentsMgr::onTeleportFinished(bool region_changed)
{
    // Only a server-initiated teleport during loading needs an arrival notice.
    // A duplicate finish must not cancel a notice for an actual region change.
    if (mTeleportedWhileLoading && region_changed)
    {
        mArrivalNoticePending = true;
        mArrivalTime = LLTimer::getTotalSeconds();
    }
    mTeleportedWhileLoading = false;
}

void LLAttachmentsMgr::onTeleportFailed()
{
    mTeleportedWhileLoading = false;
    mArrivalNoticePending = false;
}

void LLAttachmentsMgr::onRegionCrossed()
{
    // The new region announces our attachments after a moment: the gate does not judge before that
    mRegionCrossTime = LLTimer::getTotalSeconds();
}

void LLAttachmentsMgr::onServerTeleportStart()
{
    // The server teleports us (home, eject, script, god): the viewer cannot hold it
    mArrivalNoticePending = false;
    mTeleportedWhileLoading = !isOutfitReadyForTeleport();
    if (mTeleportedWhileLoading)
    {
        LL_INFOS("Outfit") << "OUTFIT server teleport while the outfit was loading" << LL_ENDL;
    }
}

void LLAttachmentsMgr::notifyOnArrival()
{
    if (isTeleportUnderWay() || !mPendingAttachments.empty()
        || !LLOutfitCheck::quietWindowOpen(LLTimer::getTotalSeconds(), mArrivalTime, mLastArrivalTime))
    {
        return;
    }
    S32 missing;
    if (!countMissingAttachments(missing))
    {
        return;
    }
    mArrivalNoticePending = false;
    if (missing > 0)
    {
        LLSD args;
        args["COUNT"] = missing;
        LLNotificationsUtil::add("OutfitTeleportedWhileLoading", args);
    }
}

// static
bool LLAttachmentsMgr::isDetachBlocked(const LLInventoryItem* item)
{
    return item && rlv_handler_t::isEnabled() && !gRlvAttachmentLocks.canDetach(item)
        && !FSLSLBridge::instance().canDetach(item->getUUID());
}

// static
void LLAttachmentsMgr::detachPhantomByUser(const LLUUID& object_id, const LLUUID& item_id)
{
    // The user takes off an object the current region never announced.  The sim may have no such object, so no
    // kill may ever come: the local object is dropped here, like the duplicate-item branch of
    // LLViewerJointAttachment::addObject does.  unregisterAttachment then runs once (a late real kill finds the
    // object dead) and removes the COF link, as for any deliberate removal.
    const LLInventoryItem* item = gInventory.getItem(item_id);
    LLViewerObject* objectp = gObjectList.findObject(object_id);
    const bool announced = !objectp || isAnnouncedByCurrentRegion(objectp);
    const bool blocked = isDetachBlocked(item);
    if (announced || blocked)
    {
        if (!announced)
        {
            LL_INFOS("Outfit") << "OUTFIT phantom of item " << item_id << " not dropped: detach blocked" << LL_ENDL;
        }
        return;
    }
    const bool sent = detachAttachmentByItem(item_id);
    if (!LLOutfitCheck::dropPhantomLocally(announced, blocked, sent, item != nullptr))
    {
        // The item is known but no detach could be sent (its object is not on the avatar yet): the sim may
        // have it, so it stays visible, and its detach state is untouched
        LL_WARNS("Outfit") << "OUTFIT phantom detach by item not sent, object kept, item " << item_id
                           << " object " << object_id << LL_ENDL;
        return;
    }
    if (!sent)
    {
        LL_WARNS("Outfit") << "OUTFIT item gone from the inventory, dropping the phantom object, item " << item_id
                           << " object " << object_id << LL_ENDL;
    }
    // The user expects the COF link to go with the object.
    instance().onDetachRequested(item_id);
    gObjectList.killObject(objectp);
    // Like processKill: a dead object must not stay in the selection
    LLSelectMgr::getInstance()->removeObjectFromSelections(object_id);
}

// static
bool LLAttachmentsMgr::detachAttachmentByItem(const LLUUID& item_id)
{
    // The local removal handles the COF link. Only send for an item with a local object.
    LLInventoryItem* item = gInventory.getItem(item_id);
    if (!item || !isAgentAvatarValid() || !gAgentAvatarp->isWearingAttachment(item_id))
    {
        return false;
    }
    if (isDetachBlocked(item))
    {
        return false;
    }
    gMessageSystem->newMessageFast(_PREHASH_DetachAttachmentIntoInv);
    gMessageSystem->nextBlockFast(_PREHASH_ObjectData);
    gMessageSystem->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
    gMessageSystem->addUUIDFast(_PREHASH_ItemID, item_id);
    gMessageSystem->sendReliable(gAgent.getRegionHost());
    return true;
}

// Is any request or COF link still on its way?  A COF link request older than a few seconds counts as done.
bool LLAttachmentsMgr::isOutfitTrafficBusy() const
{
    if (!mPendingAttachments.empty() || !mAttachmentRequests.empty() || !mDetachRequests.empty()
        || !mRecentlyArrivedAttachments.empty())
    {
        return true;
    }
    const F64 now = LLTimer::getTotalSeconds();
    for (const auto& id : mPendingAttachLinks)
    {
        if (const auto link = mLinkCallbacks.find(id); link != mLinkCallbacks.end()
            && now - link->second.sent < LLOutfitCheck::PENDING_LINK_STALE)
        {
            return true;
        }
    }
    return false;
}

// How many outfit items hold a teleport back?  0: the outfit is ready.  cannot_judge: the count is not known
// (the COF is not loaded, an outfit change is running, or requests are still on their way).
S32 LLAttachmentsMgr::countOutfitNotReady(bool& cannot_judge)
{
    cannot_judge = false;
    if (!isAgentAvatarValid() || LLStartUp::getStartupState() < STATE_STARTED)
    {
        return 0;   // no outfit to wait for yet
    }
    if (LLTimer::getTotalSeconds() - mRegionCrossTime < LLOutfitCheck::QUIET_AFTER_ARRIVAL)
    {
        cannot_judge = true;    // just crossed into a region: it has not announced our attachments yet
        return 1;
    }
    S32 not_ready;
    if (!countMissingAttachments(not_ready))
    {
        cannot_judge = true;
        return 1;
    }
    if (not_ready == 0 && isOutfitTrafficBusy())
    {
        cannot_judge = true;    // requests or COF links still on their way
        return 1;
    }
    return not_ready;
}

bool LLAttachmentsMgr::isOutfitReadyForTeleport()
{
    bool cannot_judge = false;
    return countOutfitNotReady(cannot_judge) == 0;
}

void LLAttachmentsMgr::endGate()
{
    if (mGateHolding)
    {
        LL_INFOS("Outfit") << "OUTFIT gate release" << LL_ENDL;
    }
    mGateHolding = false;
    mGateForced = false;
    mGateOverride = false;
    mGateNoticeShown = false;
    mGateWarned = false;
    if (mGateNotice)
    {
        LLNotificationPtr notice = mGateNotice;
        mGateNotice.reset();
        LLNotificationsUtil::cancel(notice);
    }
}

bool LLAttachmentsMgr::holdTeleport()
{
    if (mGateOverride)
    {
        endGate();      // also consumes the override
        return false;
    }
    if (gSavedSettings.getBOOL("OutfitTeleportGateDisabled"))
    {
        return false;   // automated runs only
    }
    if (isOutfitReadyForTeleport())
    {
        endGate();
        return false;
    }
    if (!mGateHolding)
    {
        mGateHolding = true;
        mGateOverride = false;
        mGateNoticeShown = false;
        mGateWarned = false;
        mGateStart = LLTimer::getTotalSeconds();
        mGateForced = RlvActions::isRlvEnabled() && (RlvUtil::isForceTp() || !gRlvHandler.getCanCancelTp());
        LL_INFOS("Outfit") << "OUTFIT gate hold" << (mGateForced ? " (forced teleport)" : "") << LL_ENDL;
        if (!mGateForced)
        {
            // The user can give up waiting
            gViewerWindow->setProgressCancelButtonVisible(true, LLTrans::getString("Cancel"));
        }
    }
    return true;
}

// The held teleport is started again when the outfit is ready, or after the limit
void LLAttachmentsMgr::gateIdle()
{
    if (!mGateHolding)
    {
        return;
    }
    if (!gAgent.hasHeldTeleport())
    {
        // cancelled, or something else took the teleport over
        endGate();
        return;
    }
    bool cannot_judge = false;
    const S32 not_ready = countOutfitNotReady(cannot_judge);
    if (not_ready == 0)
    {
        gAgent.resumeHeldTeleport();
        return;
    }
    const F64 limit = mGateForced ? LLOutfitCheck::GATE_LIMIT : LLOutfitCheck::GATE_LIMIT_USER;
    if (LLTimer::getTotalSeconds() - mGateStart < limit)
    {
        return;
    }
    if (mGateForced)
    {
        // A teleport that RLVa forces cannot wait for ever
        if (!mGateWarned)
        {
            mGateWarned = true;
            FSCommon::report_to_nearby_chat(LLTrans::getString("OutfitForcedTeleportWarning"));
            LL_INFOS("Outfit") << "OUTFIT gate limit, forced teleport goes" << LL_ENDL;
        }
        mGateOverride = true;
        gAgent.resumeHeldTeleport();
        return;
    }
    if (!mGateNoticeShown)
    {
        mGateNoticeShown = true;
        LL_INFOS("Outfit") << "OUTFIT gate limit, asking the user" << LL_ENDL;
        LLSD args;
        args["COUNT"] = not_ready;
        mGateNotice = LLNotificationsUtil::add(cannot_judge ? "OutfitTeleportWaitUnknown" : "OutfitTeleportWait", args, LLSD(),
            [](const LLSD& notification, const LLSD& response)
            {
                LLAttachmentsMgr::instance().onGateNotice(notification, response);
            });
    }
}

void LLAttachmentsMgr::onGateNotice(const LLSD& notification, const LLSD& response)
{
    if (!mGateHolding)
    {
        return;     // the gate ended already (ready, or cancelled)
    }
    mGateNotice.reset();
    switch (LLNotificationsUtil::getSelectedOption(notification, response))
    {
        case 1:     // Teleport anyway
            LL_INFOS("Outfit") << "OUTFIT gate: the user chose to teleport anyway" << LL_ENDL;
            mGateOverride = true;
            gAgent.resumeHeldTeleport();
            break;
        case 2:     // Cancel
            endGate();
            gAgent.teleportCancel();
            break;
        default:    // Keep waiting: ask again after another limit
            mGateNoticeShown = false;
            mGateStart = LLTimer::getTotalSeconds();
            break;
    }
}
