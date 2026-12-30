// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "lluuid.h"
#include <map>
#include <vector>

class LLViewerObject;
class LLViewerRegion;
class LLVOAvatar;

// The simulator reports task IDs, distinct from inventory items or mesh assets.
// Point zero and unnamed slots are provisional. Keep multiplicity at a point.
namespace LLAttachmentDelivery
{
struct Outfit
{
    std::map<LLUUID, U8> tasks;
    std::vector<U8> unnamed;

    S32 size() const { return static_cast<S32>(tasks.size() + unnamed.size()); }
    bool operator==(const Outfit&) const = default;
};

void start();
void restartInterestClock();
void changeRegion();
void tick(bool in_world);
void finish();
void arrive(LLVOAvatar& avatar);
void appearance(LLVOAvatar& avatar, Outfit&& outfit);
void depart(LLVOAvatar& avatar);
void crossing(LLVOAvatar& avatar);
void leaveRegion(LLViewerRegion* region);
// This local ID came from the occupied region's cache for this parent.
bool recoverCachedChild(const LLViewerObject& root, U32 child_id);
void forgetCachedChild(LLViewerRegion& region, U32 child_id);
void flushCachedChildren(LLViewerRegion& region);

// Temporary, opt-in arrival diagnostics. Event limits last for one viewer session.
enum class TraceEvent { AvatarMapping, FullAvatar, UnknownLocal, LiveOrphan, CachedOrphan,
                        Appearance, AcceptedAppearance, Count };
void traceArrival(TraceEvent event, const LLUUID& id, U32 local_id, U32 parent_id,
                  U32 ip, U32 port);
}
