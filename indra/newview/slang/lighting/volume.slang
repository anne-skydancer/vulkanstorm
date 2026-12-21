// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class3\deferred\pointLightV.glsl
 *
 * $LicenseInfo:firstyear=2022&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2022, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */
// A negative radius selects a fullscreen triangle for a camera inside the
// light volume. Packet instances reconstruct the selected fan's corners.
#if PACKET
#include "../lampPacket.slang"
#endif

cbuffer LampVolume
{
    float4x4 modelview_projection_matrix;
    float4x4 modelview_matrix;
#if PACKET
    float4 lampData[352];
#else
    float3 center;
    float size;
#endif
};

struct Volume
{
    float4 clip : SV_Position;
    float4 vary_fragcoord : TEXCOORD0;
    float3 trans_center : TEXCOORD1;
#if PACKET
    nointerpolation int lampOffset : TEXCOORD2;
#endif
};

[shader("vertex")]
Volume lightVolume(float3 position : POSITION
#if PACKET
                   , uint instance : SV_InstanceID, uint vertex : SV_VertexID
#endif
)
{
    Volume v;
#if PACKET
    int offset = int(instance) * 44;
    v.lampOffset = offset;
    float3 origin = lampData[offset].xyz;
    float radius = lampData[offset].w;
#else
    float3 origin = center;
    float radius = size;
#endif
    v.trans_center = mul(float4(origin, 1), modelview_matrix).xyz;
#if !SCALAR
    if (radius < 0)
    {
        v.clip = float4(position.xy, 0, 1);
    }
    else
#endif
    {
#if PACKET
        float3 corner = lampCorner(lampData[offset + 2].x, vertex);
#else
        float3 corner = position;
#endif
        float3 p = corner * radius + origin;
        v.clip = mul(float4(p, 1), modelview_projection_matrix);
    }
    v.vary_fragcoord = v.clip;
    return v;
}
