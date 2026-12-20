// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 68. Same transformed vertices in sorted, opacity, depth and shade.
#include "surface_motion.slang"

struct Sheet
{
    Draw geometry;
    float4 meta; // opacity, angle, kind, prior identity and pose valid
    float4 strips[160];
};

[[vk::binding(8,0)]] ConstantBuffer<Sheet> sheet;

[shader("vertex")]
float4 drawSheet(uint id : SV_VertexID,
    [[vk::location(0)]] out float2 obj : TEXCOORD0,
    [[vk::location(1)]] out float2 across : TEXCOORD1,
    [[vk::location(2)]] out float4 previous : TEXCOORD2,
    [[vk::location(3)]] out nointerpolation float4 info : COLOR0,
    [[vk::location(4)]] out nointerpolation float2 size : TEXCOORD3) : SV_Position
{
    uint i = id % 6;
    float2 q = float2((i == 1 || i == 3 || i == 5) ? 1 : 0,
                      (i == 2 || i == 4 || i == 5) ? 1 : 0);
    float4 dim = sheet.geometry.dimensions;
    size = dim.xy;
    across = 0;
    obj = (q * float2(3,2) - float2(1,.5)) * dim.xy;
    if (sheet.meta.z > 0)
    {
        float2 s = sheet.strips[id / 6].xy;
        float2 direction = float2(sin(sheet.meta.y),cos(sheet.meta.y));
        float2 normal = float2(direction.y,-direction.x);
        across = float2(q.x * 2 - 1, id / 6);
        obj = float2(s.x,dim.y * .5) + normal * (across.x * s.y)
            + direction * ((q.y * 2 - 1) * dim.y);
    }
    float4 rest = float4(obj,dim.z,1);
    float weight = saturate(.375 + .25 * obj.y / dim.y);
    info = float4(sheet.meta.x, dim.w, sheet.meta.w, 0);
    previous = project(sheet.geometry.previous, rest, weight);
    return project(sheet.geometry.current, rest, weight);
}
