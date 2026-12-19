// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../llshadowadmission.h"
class LLVOAvatar;

namespace render_extract
{
// Display-thread measurements only. Rendering uses llshadowadmission::policy.
void casterVisits(unsigned lamp, bool point, const LLVOAvatar* const* avatars, unsigned count);
void pointRepairs(unsigned count, unsigned failed, double ms) noexcept;
void bodyDispatch() noexcept;
void bodyDraw() noexcept;
void beginOverlay() noexcept;
void endOverlay(const llshadowadmission::Stats& stats) noexcept;
void releaseOverlayTimers() noexcept;
}
