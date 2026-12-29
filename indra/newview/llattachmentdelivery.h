// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "lluuid.h"
#include <map>
#include <vector>

class LLDataPackerBinaryBuffer;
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

// Viewer thread only. No observation here can trigger a request, move a scene
// object, or affect the existing presentation deadline.
enum class Route : U8 { Ordinary, Compressed, Cached, Filtered };

// These observations never claim a scene slot. A rejected packet can describe
// a different occupant of a live local ID. Keep the two lifetimes separate.
enum class Step : U8
{
    Full, Compressed, CacheHit, Replay, BadPCode, CacheOrder, LiveOrder,
    Duplicate, ActiveCache, ValidCache, Blocked, IgnoredDead, CreateFailed,
    Created, LocalMesh, Accepted, Unparented, Removed, CacheRemoved, Replaced,
    Count
};
void note(LLViewerRegion* region, U32 local, const LLUUID& id, Step step);
void packed(LLViewerRegion* region, U32 local, const LLDataPackerBinaryBuffer* dp, Step step);
enum class Unkeyed : U8 { UnknownRegion, Incomplete, CacheMiss, CrcMiss, Count };
void unkeyed(Unkeyed reason, U32 count = 1);

void start();
void beginStartup();
void beginDisplay();
void endDisplay();
void tick();
void finish();
void arrive(LLVOAvatar& avatar);
void appearance(LLVOAvatar& avatar, Outfit&& outfit);
void checkpoint(LLVOAvatar& avatar, const char* reason);
void depart(LLVOAvatar& avatar);
void receipt(LLViewerRegion* region, U32 local_id, const LLUUID& object_id,
             U32 parent_id, U32 packet_id, Route route);
void wait(LLViewerObject* child, U32 parent_id);
void resolved(LLViewerObject* child, LLViewerObject* parent);
void retire(LLViewerRegion* region, U32 local_id, const LLUUID& object_id,
            Step reason = Step::Removed);
void leaveRegion(LLViewerRegion* region);
void request(LLViewerObject& object, const LLUUID& asset, S32 lod);
}
