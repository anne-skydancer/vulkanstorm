// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "scene_extract.h"

namespace render::adapters
{
// Preserve the v1 census and its historical counts in fromSample(). The
// M4 route also decodes the independent emissive flag. The recorder writes
// alpha 3 for both legacy material emissive and unknown/default modes.
// Only emissive sets bit 2. A translucent face tint can override coverage
// to blend while leaving that bit set. Respect the explicit blend then.
inline scene::Input fromWorldSample(const render_extract::Sample& sample)
{
    auto input=fromSample(sample);
    for (auto& object:input.objects)
        for (auto& surface:object.surfaces)
            if (surface.family==scene::Family::material && surface.emissiveAlpha &&
                surface.coverage==scene::Coverage::unresolved)
                surface.coverage=scene::Coverage::solid;
    return input;
}
} // namespace render::adapters
