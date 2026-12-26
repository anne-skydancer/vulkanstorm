// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
// Ported from Aurora Viewer's app/worn_complete.rs as of 2026-12-22 (PR 5497, Rohacan Hirons and the Aurora Viewer
// contributors, GPL-3.0-or-later).
/**
 * @file llworncompletion.cpp
 * @brief Has the simulator send what the people around wear and did not get (the rules: llworncomplete.h).
 */
#include "llviewerprecompiledheaders.h"

#include "llworncompletion.h"

#include "fsassetblacklist.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llappviewer.h"
#include "llstartup.h"
#include "llviewercamera.h"
#include "llviewerjointattachment.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llworld.h"

namespace
{
// everyone around but the user (whose outfit is checked by LLAttachmentsMgr) and the avatars nobody wears
template <typename Visit>
void for_each_person(Visit visit)
{
    for (LLCharacter* character : LLCharacter::sInstances)
    {
        LLVOAvatar* avatar = static_cast<LLVOAvatar*>(character);
        if (!avatar->isDead() && !avatar->isSelf() && !avatar->isControlAvatar() && !avatar->isUIAvatar() && avatar->getRegion())
        {
            visit(*avatar);
        }
    }
}

// the listed objects that are nowhere in the viewer
std::vector<LLUUID> missing_objects(const LLVOAvatar& avatar)
{
    std::vector<LLUUID> missing;
    for (const auto& [id, point] : avatar.mSimAttachments)
    {
        if ((point < llworncomplete::HUD_FIRST || point > llworncomplete::HUD_LAST)
            && !gObjectList.findObject(id)
            && !FSAssetBlacklist::getInstance()->isBlacklisted(id, LLAssetType::AT_OBJECT)) // the user hid it
        {
            missing.push_back(id);
        }
    }
    return missing;
}

std::size_t worn_prims(const LLUUID& id)
{
    std::size_t prims = 0;
    if (LLViewerObject* object = gObjectList.findObject(id); object && object->isAvatar())
    {
        for (const auto& [point, attachment] : static_cast<LLVOAvatar*>(object)->mAttachmentPoints)
        {
            for (const auto& worn : attachment->mAttachedObjects)
            {
                if (worn.notNull())
                {
                    prims += 1 + worn->getChildren().size();
                }
            }
        }
    }
    return prims;
}

std::size_t objects_received(const std::vector<std::uint64_t>& regions)
{
    std::size_t objects = 0;
    for (const std::uint64_t handle : regions)
    {
        if (const LLViewerRegion* region = LLWorld::getInstance()->getRegionFromHandle(handle))
        {
            objects += region->getObjectsReceived();
        }
    }
    return objects;
}
} // namespace

void LLWornCompletion::update()
{
    if (gDisconnected || LLApp::isExiting() || LLStartUp::getStartupState() < STATE_STARTED
        || gAgent.getTeleportState() != LLAgent::TELEPORT_NONE)
    {
        stop();
        return;
    }
    const double now = LLFrameTimer::getTotalSeconds();
    if (mRunning && now - mLooked < llworncomplete::LOOK)
    {
        return;
    }
    LL_PROFILE_ZONE_SCOPED;
    mRunning = true;
    mLooked = now;

    const LLVector3 eye = LLViewerCamera::getInstance()->getOrigin();
    std::vector<llworncomplete::Person<LLUUID>> around;
    std::vector<llworncomplete::Person<LLUUID>> later; // their region cannot be asked yet
    std::unordered_set<LLUUID> awaited;
    for_each_person([&](LLVOAvatar& avatar)
    {
        std::vector<LLUUID> missing = missing_objects(avatar);
        const LLViewerRegion* region = avatar.getRegion();
        const F32 distance = (avatar.getPositionAgent() - eye).magVec();
        if (distance <= gAgentCamera.mDrawDistance)
        {
            (region->capabilitiesReceived() ? around : later).push_back({ avatar.getID(), region->getHandle(), std::move(missing) });
        }
        else if (!missing.empty())
        {
            awaited.insert(avatar.getID()); // not drawn: not given up, it may come closer
        }
    });

    const auto change = mCompletion.look(around, [](const LLUUID& id) { return gObjectList.findObject(id) != nullptr; },
        worn_prims, objects_received, gAgent.getInterestListMode() == IL_MODE_360, now);
    around.insert(around.end(), std::make_move_iterator(later.begin()), std::make_move_iterator(later.end()));
    awaited.merge(mCompletion.awaited(around, now));
    for_each_person([&](LLVOAvatar& avatar) { avatar.mWornAwaited = awaited.contains(avatar.getID()); });
    tellRegions();

    if (change && change->kind == llworncomplete::Change::STARTED)
    {
        LL_INFOS("Avatar") << "People without what they wear: " << change->people << " within the draw distance, "
                           << change->missing << " objects missing, everything asked of " << mRegions.size() << " region(s)" << LL_ENDL;
    }
    else if (change)
    {
        LL_INFOS("Avatar") << "People without what they wear: request over, " << change->people << " people, "
                           << change->prims << " worn prims, " << change->missing << " objects still missing" << LL_ENDL;
    }
}

void LLWornCompletion::reload(const LLVOAvatar& avatar)
{
    if (mRunning && !avatar.isSelf() && !avatar.isControlAvatar() && !avatar.isUIAvatar() && avatar.getRegion())
    {
        mCompletion.reload(avatar.getID(), avatar.getRegion()->getHandle(), LLFrameTimer::getTotalSeconds());
        tellRegions();
    }
}

bool LLWornCompletion::isRush() const
{
    return !mRegions.empty() && LLFrameTimer::getTotalSeconds() - mRushSince < llworncomplete::RUSH;
}

void LLWornCompletion::stop()
{
    if (mRunning)
    {
        mRunning = false;
        mCompletion = {};
        for_each_person([](LLVOAvatar& avatar) { avatar.mWornAwaited = false; });
        tellRegions();
    }
}

// The regions asked for everything are told so, and the others the mode the open windows want.
void LLWornCompletion::tellRegions()
{
    std::vector<std::uint64_t> regions = mCompletion.regions();
    if (regions.empty() && mRegions.empty())
    {
        return;
    }
    if (regions != mRegions)
    {
        mRushSince = LLFrameTimer::getTotalSeconds();
        mRegions = std::move(regions);
    }
    for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
    {
        region->setWornRequest(std::binary_search(mRegions.begin(), mRegions.end(), region->getHandle()));
    }
}
