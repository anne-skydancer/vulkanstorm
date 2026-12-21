// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llvoavatar.h"

// Follow the same first-appearance latch as the world draw. A worn animated
// object belongs to its wearer. Free-standing animated objects have no cloud.
inline bool avatarPresented(const LLVOAvatar& avatar)
{
    if (avatar.isControlAvatar())
    {
        const auto* wearer = avatar.getAttachedAvatar();
        return !wearer || wearer->isFullyLoaded();
    }
    return avatar.isUIAvatar() || avatar.isFullyLoaded();
}
