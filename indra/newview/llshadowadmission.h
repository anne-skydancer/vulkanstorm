// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace llshadowadmission
{
using Word = std::uint32_t;

// What the recorder reports about one update's lamp groups.
struct Stats
{
    Word lamps=0, faces=0, selected=0, fallback=0, restored=0, draws=0, stale=0;
    Word groups=0, invalid=0, rollbacks=0, byTime=0, byCount=0, churn=0;
    float cpuMs=0;
};
} // namespace llshadowadmission
