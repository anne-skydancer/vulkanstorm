// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module point_light;

import core.bindings;
import lights.light_common;

// Pick dominant cube face (0=-Z, 1=+X, 2=-X, 3=+Y, 4=-Y, 5=+Z) for omnidirectional point-light VSM.
public int pickCubeFace(float3 d)
{
    float3 a = abs(d);
    if (a.z >= a.x && a.z >= a.y)
    {
        return (d.z <= 0.0) ? 0 : 5;
    }
    if (a.x >= a.y)
    {
        return (d.x >= 0.0) ? 1 : 2;
    }
    return (d.y >= 0.0) ? 3 : 4;
}

public struct PointLight : ILight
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
        float atten = calcSlDistanceAttenuation(dist / radius, data.colorFalloff.w);
        int face = (data.shadowViewBase >= 0 && data.shadowViewCount >= 6) ? pickCubeFace(-dir) : -1;

        s.dir          = dir;
        s.radiance     = data.colorFalloff.rgb * atten;
        s.dist         = dist;
        s.shadowViewId = (face >= 0) ? (data.shadowViewBase + face) : -1;
        s.emitterSize  = data.spotParams.y;
        s.ambiance     = 0.0;
        s.valid        = (dot(surface.normalView, dir) > 0.0) && (atten > 0.0);
        return s;
    }
};
