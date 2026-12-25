// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module projector;

import core.bindings;
import lights.light_common;

public struct ProjectorLight : ILight
{
    public GpuLight data;

    public __init(GpuLight gpuLight)
    {
        data = gpuLight;
    }

    public LightSample evaluate(SurfaceData surface)
    {
        LightSample s;
        float3 lv = data.posViewRadius.xyz - surface.posView;
        float dist = length(lv);
        float radius = data.posViewRadius.w;
        if (dist >= radius || dist <= 1.0e-4)
        {
            s.dir = float3(0.0, 0.0, 1.0);
            s.radiance = float3(0.0);
            s.dist = dist;
            s.shadowViewId = -1;
            s.emitterSize = 0.0;
            s.ambiance = 0.0;
            s.valid = false;
            return s;
        }

        float3 dir = lv / dist;
        float cosAngle = dot(-dir, data.dirCosOuter.xyz);
        if (cosAngle < data.dirCosOuter.w)
        {
            s.dir = dir;
            s.radiance = float3(0.0);
            s.dist = dist;
            s.shadowViewId = -1;
            s.emitterSize = 0.0;
            s.ambiance = 0.0;
            s.valid = false;
            return s;
        }

        float atten = calcSlDistanceAttenuation(dist / radius, data.colorFalloff.w);
        s.dir          = dir;
        s.radiance     = data.colorFalloff.rgb * atten;
        s.dist         = dist;
        s.shadowViewId = data.shadowViewBase;
        s.emitterSize  = data.spotParams.y;
        s.ambiance     = data.spotParams.x;
        s.valid        = (atten > 0.0) && (dot(surface.normalView, dir) > 0.0 || s.ambiance > 0.0);
        return s;
    }
};
