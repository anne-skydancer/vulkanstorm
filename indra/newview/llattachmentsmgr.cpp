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

class LLRegisterAttachmentCallback : public LLRequestServerAppearanceUpdateOnDestroy
{
public:
    void fire(const LLUUID& item_id) override
    {
        LLAttachmentsMgr::instance().onRegisterAttachmentComplete(item_id);
        LLRequestServerAppearanceUpdateOnDestroy::fire(item_id);
    }
};

LLAttachmentsMgr::LLAttachmentsMgr():
    mAttachmentRequests("attach",MIN_RETRY_REQUEST_TIME),
    mDetachRequests("detach",MIN_RETRY_REQUEST_TIME)
{
}

LLAttachmentsMgr::~LLAttachmentsMgr()
{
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
// [SL:KB] - Appearance-Fixes
    if (item_id.isNull())
        return false;
// [/SL:KB]

    LLViewerInventoryItem *item = gInventory.getItem(item_id);

    if (mAttachmentRequests.wasRequestedRecently(item_id))
    {
        LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Recent, item_id);
        LL_DEBUGS("Avatar") << "ATT not adding attachment to mPendingAttachments, recent request is already pending: "
                            << (item ? item->getName() : "UNKNOWN") << " id " << item_id << LL_ENDL;
        return true;
    }

    LL_DEBUGS("Avatar") << "ATT adding attachment to mPendingAttachments "
                        << (item ? item->getName() : "UNKNOWN") << " id " << item_id << LL_ENDL;

    AttachmentsInfo attachment;
    attachment.mItemID = item_id;
    attachment.mAttachmentPt = attachment_pt;
    attachment.mAdd = add;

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
        RlvAttachmentLockWatchdog::instance().onWearAttachment(pItem, (add) ? RLV_WEAR_ADD : RLV_WEAR_REPLACE);
        attachment.mAdd = true;
    }
// [/RLVa:KB]

    // Queued and held (a teleport is under way): a second entry would send it twice.  The newer request
    // replaces it when the attachment point or the mode differs.
    selectAttachment(item_id);
    for (AttachmentsInfo& queued : mPendingAttachments)
    {
        if (queued.mItemID == item_id)
        {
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
    if (isWithdrawn(item_id))
    {
        mAwaitingArrival[item_id] = ArrivalIntent::ADD;
    }
    if (auto link = mLinkCallbacks.find(item_id); link != mLinkCallbacks.end())
    {
        link->second.intent = LinkIntent::KEEP;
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

// Send request(s) for a group of attachments: one per call (see
// max_objects_per_request below), taken from the front of the queue.
void LLAttachmentsMgr::requestAttachments(attachments_vec_t& attachment_requests)
{
    // Make sure we got a region before trying anything else
    if( !gAgent.getRegion() )
    {
        return;
    }

    // For unknown reasons, requesting many attachments at once causes
    // frequent server-side failures. Here we're limiting the number
    // of attachments requested per idle loop.
    // <FS:Ansariel> FIRE-6070: Batching attachment requests is most-likely causing issues
    //               when replacing already worn attachments
    //const S32 max_objects_per_request = 5;
    const S32 max_objects_per_request = 1;
    S32 obj_count = llmin((S32)attachment_requests.size(),max_objects_per_request);
    if (obj_count == 0)
    {
        return;
    }

    // Limit number of packets to send
    const S32 MAX_PACKETS_TO_SEND = 10;
    const S32 OBJECTS_PER_PACKET = 4;
    const S32 MAX_OBJECTS_TO_SEND = MAX_PACKETS_TO_SEND * OBJECTS_PER_PACKET;
    if( obj_count > MAX_OBJECTS_TO_SEND )
    {
        LL_WARNS() << "ATT Too many attachments requested: " << obj_count
                   << " exceeds limit of " << MAX_OBJECTS_TO_SEND << LL_ENDL;

        obj_count = MAX_OBJECTS_TO_SEND;
    }

    LL_DEBUGS("Avatar") << "ATT [RezMultipleAttachmentsFromInv] attaching multiple from attachment_requests,"
        " total obj_count " << obj_count << LL_ENDL;

    LLUUID compound_msg_id;
    compound_msg_id.generate();
    LLMessageSystem* msg = gMessageSystem;

    // by construction above, obj_count <= attachment_requests.size(), so no
    // check against attachment_requests.empty() is needed.
    llassert(obj_count <= attachment_requests.size());

    for (S32 i=0; i<obj_count; i++)
    {
        if( 0 == (i % OBJECTS_PER_PACKET) )
        {
            // Start a new message chunk
            msg->newMessageFast(_PREHASH_RezMultipleAttachmentsFromInv);
            msg->nextBlockFast(_PREHASH_AgentData);
            msg->addUUIDFast(_PREHASH_AgentID, gAgent.getID());
            msg->addUUIDFast(_PREHASH_SessionID, gAgent.getSessionID());
            msg->nextBlockFast(_PREHASH_HeaderData);
            msg->addUUIDFast(_PREHASH_CompoundMsgID, compound_msg_id );
            msg->addU8Fast(_PREHASH_TotalObjects, obj_count );
            msg->addBOOLFast(_PREHASH_FirstDetachAll, false );
        }

        const AttachmentsInfo& attachment = attachment_requests.front();
        LLViewerInventoryItem* item = gInventory.getItem(attachment.mItemID);
        if (item)
        {
            LL_DEBUGS("Avatar") << "ATT requesting from attachment_requests " << item->getName()
                                << " " << item->getLinkedUUID() << LL_ENDL;
            S32 attachment_pt = attachment.mAttachmentPt;
            if (attachment.mAdd)
                attachment_pt |= ATTACHMENT_ADD;

            msg->nextBlockFast(_PREHASH_ObjectData );
            msg->addUUIDFast(_PREHASH_ItemID, item->getLinkedUUID());
            msg->addUUIDFast(_PREHASH_OwnerID, item->getPermissions().getOwner());
            msg->addU8Fast(_PREHASH_AttachmentPt, attachment_pt);
            pack_permissions_slam(msg, item->getFlags(), item->getPermissions());
            msg->addStringFast(_PREHASH_Name, item->getName());
            msg->addStringFast(_PREHASH_Description, item->getDescription());

            // The request ages from when it is sent, not from when it was queued
            mAttachmentRequests.addTime(attachment.mItemID);
            // Restoring an existing COF item cannot authorize creating a new
            // link if the outfit changes before the object arrives.
            if (!mAwaitingArrival.count(attachment.mItemID))
            {
                mAwaitingArrival.emplace(attachment.mItemID,
                    !mDetachRequests.count(attachment.mItemID) && LLAppearanceMgr::instance().isLinkedInCOF(attachment.mItemID)
                        ? ArrivalIntent::RESTORE : ArrivalIntent::ADD);
            }
        }
        else
        {
            LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::NoItem, attachment.mItemID);
            LL_WARNS("Avatar") << "ATT Attempted to add non-existent item ID:" << attachment.mItemID << LL_ENDL;
        }

        if( (i+1 == obj_count) || ((OBJECTS_PER_PACKET-1) == (i % OBJECTS_PER_PACKET)) )
        {
            // End of message chunk
            msg->sendReliable( gAgent.getRegion()->getHost() );
            if (item)
            {
                LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Send, attachment.mItemID, {},
                                              attachment.mAttachmentPt | (attachment.mAdd ? ATTACHMENT_ADD : 0));
            }
        }
        attachment_requests.pop_front();
    }
}

void LLAttachmentsMgr::linkRecentlyArrivedAttachments()
{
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
            if (isAgentAvatarValid() &&
                gAgentAvatarp->isWearingAttachment(*it) &&
                !gAgentAvatarp->getWornAttachment(*it)->isTempAttachment() && // Don't link temp attachments in COF!
                !LLAppearanceMgr::instance().isLinkedInCOF(*it))
            {
                LLUUID item_id = *it;
                LLViewerInventoryItem *item = gInventory.getItem(item_id);
                LL_DEBUGS("Avatar") << "ATT adding COF link for attachment "
                                    << (item ? item->getName() : "UNKNOWN") << " " << item_id << LL_ENDL;
                ids_to_link.push_back(item_id);
            }
        }
        if (ids_to_link.size())
        {
            LLPointer<LLInventoryCallback> cb = new LLRegisterAttachmentCallback();
            for (const LLUUID& id_item: ids_to_link)
            {
                if (mPendingAttachLinks.insert(id_item).second)
                {
                    mLinkCallbacks[id_item] = {LLTimer::getTotalSeconds(), LinkIntent::CHECK_WORN};
                    LLAppearanceMgr::instance().addCOFItemLink(id_item, cb);
                }
            }
        }
        mRecentlyArrivedAttachments.clear();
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
}

void LLAttachmentsMgr::onRegisterAttachmentComplete(const LLUUID& id_item_link)
{
    if (const LLUUID id_item = gInventory.getLinkedItemID(id_item_link); id_item != id_item_link)
    {
        clearPendingAttachmentLink(id_item);

        // A link already on the wire can finish after a replacement outfit.
        // A stale local object is not permission to put that link back.
        const auto link = mLinkCallbacks.extract(id_item);
        const auto intent = link.empty() ? LinkIntent::CHECK_WORN : link.mapped().intent;
        if (isAgentAvatarValid() && (intent == LinkIntent::REMOVE ||
            (intent == LinkIntent::CHECK_WORN && !keepAttachmentLink(id_item))))
        {
            LLAppearanceMgr::instance().removeCOFItemLinks(id_item);
        }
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

// When an attachment arrives, we want to stop waiting for it, and add
// it to the set of recently arrived items.
void LLAttachmentsMgr::onAttachmentArrived(const LLUUID& inv_item_id)
{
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
        if (it->second == ArrivalIntent::CANCELLED || it->second == ArrivalIntent::OBSOLETE)
        {
            it->second = ArrivalIntent::OBSOLETE;
            return;
        }
        if (it->second == ArrivalIntent::RESTORE)
        {
            if (LLAppearanceMgr::instance().isLinkedInCOF(inv_item_id))
            {
                mAwaitingArrival.erase(it);
            }
            else
            {
                it->second = ArrivalIntent::OBSOLETE;
            }
            return;
        }
        mAwaitingArrival.erase(it);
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
    LLSelfAttachmentTrace::record(LLSelfAttachmentTrace::Event::Withdraw, item_id);
    // An unsent request can be cancelled outright. Sent objects and sent link
    // creations complete independently and may arrive in either order.
    std::erase_if(mPendingAttachments,
        [&](const AttachmentsInfo& info) { return info.mItemID == item_id; });
    mAttachmentRequests.erase(item_id);
    const bool arrived = mRecentlyArrivedAttachments.erase(item_id) != 0;
    if (auto it = mAwaitingArrival.find(item_id); it != mAwaitingArrival.end())
    {
        if (it->second != ArrivalIntent::OBSOLETE)
        {
            it->second = ArrivalIntent::CANCELLED;
        }
    }
    else if (arrived || (mLinkCallbacks.count(item_id) && isAgentAvatarValid()
                         && gAgentAvatarp->isWearingAttachment(item_id)))
    {
        mAwaitingArrival.emplace(item_id, ArrivalIntent::OBSOLETE);
    }
    if (auto link = mLinkCallbacks.find(item_id); link != mLinkCallbacks.end())
    {
        link->second.intent = LinkIntent::REMOVE;
        clearPendingAttachmentLink(item_id);
    }
}

void LLAttachmentsMgr::replaceOutfit(const std::set<LLUUID>& wanted)
{
    // Snapshot before cancelling. An item can be waiting at more than one stage.
    std::set<LLUUID> pending;
    getPendingAttachments(pending);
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
            intent = ArrivalIntent::RESTORE;
        }
        else if (intent != ArrivalIntent::CANCELLED && intent != ArrivalIntent::OBSOLETE)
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
        && (it->second == ArrivalIntent::CANCELLED || it->second == ArrivalIntent::OBSOLETE);
}

bool LLAttachmentsMgr::keepAttachmentLink(const LLUUID& item_id) const
{
    return !isWithdrawn(item_id) && (mAttachmentRequests.count(item_id)
        || (isAgentAvatarValid() && gAgentAvatarp->isWearingAttachment(item_id)));
}

void LLAttachmentsMgr::onDetachRequested(const LLUUID& inv_item_id)
{
    // The user (or an outfit change) takes the item off: its COF link goes with it
    removeFromOutfit(inv_item_id);
    mDetachRequests.addTime(inv_item_id);
}

void LLAttachmentsMgr::onDetachCompleted(const LLUUID& inv_item_id)
{
    if (auto it = mAwaitingArrival.find(inv_item_id);
        it != mAwaitingArrival.end() && it->second == ArrivalIntent::OBSOLETE &&
        isAgentAvatarValid() && !gAgentAvatarp->isWearingAttachment(inv_item_id))
    {
        mAwaitingArrival.erase(it);
    }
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
            if (isWithdrawn(idItem) || mDetachRequests.count(idItem)
                || mAttachmentRequests.wasRequestedRecently(idItem) || pAttachObj->isTempAttachment())
                continue;

            AttachmentsInfo attachment;
            attachment.mItemID = idItem;
            attachment.mAttachmentPt = static_cast<U8>(kvpAttachPt.first);
            attachment.mAdd = true;
            mPendingAttachments.push_back(attachment);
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
    if (!isAgentAvatarValid())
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
