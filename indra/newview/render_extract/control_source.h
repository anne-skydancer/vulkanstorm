// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mesh_packet.h"
#include "../llcontrolavatar.h"
#include "../lldrawable.h"
#include "llprimitive.h"
#include "llvolume.h"
#include <algorithm>
#include <map>
#include <set>

namespace render_extract
{
// The control avatar supplies a pose, not a second system body. Enumerate
// the linkset independently of the child-to-skeleton links in the census.
// The caller reconciles both sets and the actual mesh payloads afterwards.
inline void captureControl(LLVOAvatar& avatar, const std::map<LLUUID, LLViewerObject*>& census,
                           Ids<LLUUID>& objects, Word tick, MeshObject& dest)
{
    auto* control = dynamic_cast<LLControlAvatar*>(&avatar);
    if (!control || control->isDead() || control->mMarkedForDeath || !control->mRootVolp)
    {
        dest.issues |= MeshCoverage | MeshMissing;
        return;
    }
    const auto& bones = avatar.getSkeleton();
    if (!control->mPlaying || bones.empty() ||
        std::any_of(bones.begin(), bones.end(), [](const auto* bone) { return !bone; }))
        dest.issues |= MeshCoverage | MeshNoPose;

    // getAnimatedVolumes() calls isAnimatedObject(), which caches a flag
    // on each live child. Read the common root flag without changing it.
    auto* root = control->mRootVolp;
    if (root->isDead() || root->getRootEdit() != root || root->getControlAvatar() != control ||
        !(root->getExtendedMeshFlags() & LLExtendedMeshParams::ANIMATED_MESH_ENABLED_FLAG))
    {
        dest.issues |= MeshCoverage | MeshInvalid;
        return;
    }
    bool hasSkin = false;
    std::set<Word> seen;
    auto append = [&](LLVOVolume& member)
    {
        auto found = census.find(member.getID());
        if (found == census.end() || found->second != &member || member.isDead() ||
            member.mDrawable.isNull() || member.mDrawable->isDead())
        {
            dest.issues |= MeshCoverage | MeshMissing;
            return;
        }
        const Key key = objects.touch(found->first, tick);
        if (!seen.insert(key.slot).second || key == dest.key)
        {
            dest.issues |= MeshCoverage | MeshInvalid;
            return;
        }
        dest.expected.push_back(key);
        const auto* volume = member.getVolume();
        if (!volume || volume->getNumVolumeFaces() <= 0 ||
            (member.isMesh() && !volume->isMeshAssetLoaded()))
            dest.issues |= MeshCoverage | MeshMissing;
        hasSkin |= member.isRiggedMesh();
    };
    append(*root);
    const auto firstChild = dest.expected.size();
    for (const auto& child : root->getChildren())
    {
        if (child.isNull())
        {
            dest.issues |= MeshCoverage | MeshMissing;
            continue;
        }
        // A seated resident is not part of the animated mesh.
        auto* volume = dynamic_cast<LLVOVolume*>(child.get());
        if (!volume) continue;
        if (volume->getParent() != root || volume->getRootEdit() != root)
        {
            dest.issues |= MeshCoverage | MeshInvalid;
            continue;
        }
        append(*volume);
    }
    if (!hasSkin) dest.issues |= MeshCoverage | MeshMissing;
    std::sort(dest.expected.begin()+firstChild, dest.expected.end(),
              [](Key a, Key b) { return a.slot < b.slot; });
}
}
