// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"

namespace llshadowbridge
{
// The spatial bridge has a separate drawable state but shares its
// viewer object and POOL_ACTIVE history with the root. Resolve ownership
// through the live object before trusting a bridge notification.
template<class Drawable, class Object>
Drawable* activityOwner(Drawable* drawable, Object* object, Object* root)
{
    if (!drawable->isSpatialBridge()) return drawable;
    if (object != root || object->isDead() || drawable->isDead()) return nullptr;
    auto* owner = object->mDrawable.get();
    if (!owner || owner->isDead() || !owner->isRoot() || owner->getVObj().get() != object)
        return nullptr;
    auto* bridge = owner->getSpatialBridge();
    if (bridge != drawable || bridge->mDrawable != owner) return nullptr;
    // Both endpoints can still look connected during insertion or teardown.
    auto* group = owner->getSpatialGroup();
    auto* part = group ? group->getSpatialPartition() : nullptr;
    return part && part->asBridge() == bridge ? owner : nullptr;
}

// Only an object already excluded from the fixed layer can take the
// steady active shortcut. The first event at either transition pushes.
inline bool skip(const llprojectorpool::ObjectFlags& object,
                 const llprojectorpool::ObjectFlags& root,
                 bool active, bool fixture, bool& wasActive)
{
    if ((object.physical || object.mover || root.physical || root.mover) && wasActive != active)
    {
        wasActive = active;
        return false;
    }
    return llprojectorpool::hookSkips(object,root,active,fixture);
}
}
