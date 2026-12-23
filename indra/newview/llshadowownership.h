// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llviewerobject.h"

namespace llproxy
{
// A rigid child can have neither weights nor a draw-time avatar, even
// when its root is worn. An animated linkset can precede its control avatar.
// Only apply this rule to a lamp whose moving layer is owned by the proxy.
inline bool movingLampRoot(const LLViewerObject* root)
{
    // Unknown or dying roots must still invalidate the old footprint.
    return root && !root->isDead() &&
        (root->isAvatar() || root->isAttachment() || root->isHUDAttachment() ||
         root->isAnimatedObject() || root->getAvatar());
}

// The attachment point enumerates the root for the current wearer.
// Child prim state can be zero. Confirm membership in this very linkset
// so a detach or reparent cannot make two wearers submit the same mesh.
inline bool wornLampPart(const LLViewerObject* object, const LLViewerObject* attachment)
{
    return object && attachment && !object->isDead() && !attachment->isDead() &&
        object->getRootEdit() == attachment && attachment->isAttachment() &&
        !attachment->isHUDAttachment() && !attachment->isAnimatedObject() &&
        !object->isHUDAttachment() && !object->isAnimatedObject();
}

inline bool fixedWorldObject(const LLViewerObject* object)
{
    if (!object || object->isDead()) return false;
    const auto* root = object->getRootEdit();
    return root && !root->isDead() && !movingLampRoot(root) &&
        (object == root || (!object->isAvatar() && !object->isAttachment() &&
                            !object->isHUDAttachment() && !object->getAvatar()));
}
}
