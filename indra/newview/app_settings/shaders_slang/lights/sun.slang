// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module sun;

import core.bindings;
import lights.light_common;

public struct SunLight : ILight
{
    public float3 dirView;
    public float3 radiance;
    public float  angularRadius;
    public int    shadowViewBase;

    public __init(PerViewUBO view)
    {
        dirView        = normalize(view.sunDir.xyz);
        angularRadius  = view.sunDir.w;
        radiance       = view.sunRadiance.rgb;
        shadowViewBase = int(view.sunRadiance.a);
    }

    public LightSample evaluate(SurfaceData surface)
    {
        LightSample s;
        s.dir          = dirView;
        s.radiance     = radiance;
        s.dist         = 1.0e6;
        s.shadowViewId = shadowViewBase;
        s.emitterSize  = angularRadius;
        s.ambiance     = 0.0;
        s.valid        = (dot(surface.normalView, dirView) > 0.0) && (max(radiance.r, max(radiance.g, radiance.b)) > 1.0e-5);
        return s;
    }
};
