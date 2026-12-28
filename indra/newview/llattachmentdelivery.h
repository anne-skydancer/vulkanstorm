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

// Viewer thread only. No observation here can trigger a request, move a scene
// object, or affect the existing presentation deadline.
enum class Route : U8 { Ordinary, Compressed, Cached, Filtered };

void start();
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
void retire(LLViewerRegion* region, U32 local_id, const LLUUID& object_id);
void leaveRegion(LLViewerRegion* region);
void request(LLViewerObject& object, const LLUUID& asset, S32 lod);
}
