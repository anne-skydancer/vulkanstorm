// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Execution gate shared by the two own-avatar queues. Selection alone cannot
// predict the number of draws that fit, since elapsed time is measured live.
namespace llprojectorpool
{
constexpr unsigned kOwnAvatarMaxTiles = 24u;
constexpr float kOwnAvatarCapMs = 4.5f;

constexpr bool ownBudgetSpent(unsigned count, float ms)
{
    return count > 0u && (count >= kOwnAvatarMaxTiles || ms >= kOwnAvatarCapMs);
}
}
