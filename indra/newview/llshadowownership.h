// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llviewerobject.h"

namespace llproxy
{
// A rigid child can have neither weights nor a draw-time avatar, even
// when its root is worn. An animated linkset can precede its control avatar.
// Only apply this rule to a lamp whose moving layer is owned by the proxy.
inline bool fixedWorldObject(const LLViewerObject* object)
{
    if (!object || object->isDead()) return false;
    const auto* root = object->getRootEdit();
    return root && !root->isDead() && !root->isAvatar() &&
        !root->isAttachment() && !root->isHUDAttachment() &&
        !root->isAnimatedObject() && !root->getAvatar() &&
        (object == root || (!object->isAvatar() && !object->isAttachment() &&
                            !object->isHUDAttachment() && !object->getAvatar()));
}
}
