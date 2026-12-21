// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class3\deferred\multiPointLightV.glsl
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
struct Fullscreen
{
    float4 clip : SV_Position;
    float4 vary_fragcoord : TEXCOORD0;
};

[shader("vertex")]
Fullscreen fullscreen(float3 position : POSITION)
{
    Fullscreen v;
    v.clip = float4(position, 1);
    v.vary_fragcoord = v.clip;
    return v;
}
