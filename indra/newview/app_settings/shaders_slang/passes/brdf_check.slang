// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

// Validation-only entry point: compiles core/brdf.slang to GLSL 460 and Vulkan SPIR-V in CI.
// It is not shipped; the viewer keeps using the GLSL pbrPunctual() in deferredUtil.glsl.

import core.brdf;

RWStructuredBuffer<float4> gOut;

[shader("compute")]
[numthreads(1, 1, 1)]
void csMain(uint3 tid : SV_DispatchThreadID)
{
    float nl;
    float3 diff;
    float3 spec;
    pbrPunctual(float3(0.8), float3(0.04), 0.5, 0.0,
                float3(0.0, 0.0, 1.0), float3(0.0, 0.0, 1.0), float3(0.0, 0.0, 1.0),
                nl, diff, spec);
    gOut[tid.x] = float4(diff + spec, nl);
}
