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
bool pendingOutfit(LLVOAvatar& avatar);
void depart(LLVOAvatar& avatar);
void crossing(LLVOAvatar& avatar);
void leaveRegion(LLViewerRegion* region);
// This local ID came from the occupied region's cache for this parent.
bool recoverCachedChild(const LLViewerObject& root, U32 child_id);
void forgetCachedChild(LLViewerRegion& region, U32 child_id);
void flushCachedChildren(LLViewerRegion& region);

// Temporary AvatarArrivalTrace diagnostics. Limits apply per region visit.
enum class TraceEvent { AvatarMapping, FullAvatar, UnknownLocal, LiveOrphan, CachedOrphan,
                        Appearance, AcceptedAppearance, ObjectMapping, AvatarRemoval,
                        MissingObject, CachedAvatar, RejectedAvatar, Reunited, InterestReset,
                        Kill, EarlyAppearance, RejectedAppearance, CacheRecovery, Count };
struct TraceInfo
{
    const char* detail = nullptr;
    const LLUUID& mapped = LLUUID::null; // value before a table change or cache recovery
    U32 index = 0;
    S32 expected = -1;
};
void traceArrival(TraceEvent event, const LLUUID& id, U32 local_id, U32 parent_id,
                  U32 ip, U32 port, TraceInfo info = {});
}
