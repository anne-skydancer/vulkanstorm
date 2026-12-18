// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../llshadowadmission.h"

namespace render_extract
{
// Only called on the main display thread. The scheduler can also be used
// with capture disabled. Measurements are never used as scheduling inputs.
bool scheduleEnabled() noexcept;
bool completeShadows() noexcept;
void casterVisits(unsigned count) noexcept;
void bodyDispatch() noexcept;
void bodyDraw() noexcept;
void beginOverlay() noexcept;
void endOverlay(const llshadowadmission::Stats& stats) noexcept;
void releaseOverlayTimers() noexcept;
}
