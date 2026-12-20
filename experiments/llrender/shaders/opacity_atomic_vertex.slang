// SPDX-License-Identifier: GPL-3.0-or-later
#include "surface_motion.slang"
#include "opacity_atomic_io.slang"

struct Panel
{
    Draw geometry;
    float4 rect;          // rest-space pixel bounds
    float4 tint;          // texture opacity scale, vertex alpha, glare, emission
    float4 grid;          // columns, rows, texture slice
    float4 padding[4];    // 768 byte stride for rebinding ranked draw groups
};
[[vk::binding(8,0)]] StructuredBuffer<Panel> panels;


[shader("vertex")]
Vertex panes(uint id : SV_VertexID)
{
    // Tessellate a panel into a regular grid for the draw-heavy control.
    uint cols = uint(panels[0].grid.x);
    uint rows = uint(panels[0].grid.y);
    uint cell = id / 6;
    Panel p = panels[cell / (cols * rows)];
    uint k = id % 6;
    float2 corner = float2((k == 1 || k == 3 || k == 5) ? 1 : 0,
                           (k == 2 || k == 4 || k == 5) ? 1 : 0);
    float2 q = (float2(cell % cols, (cell / cols) % rows) + corner) / float2(cols, rows);
    float2 obj = lerp(p.rect.xy, p.rect.zw, q);
    float4 rest = float4(obj, p.geometry.dimensions.z, 1);
    float weight = .25 + .5 * q.y;
    Vertex v;
    v.pixel = project(p.geometry.current, rest, weight);
    v.previous = project(p.geometry.previous, rest, weight);
    v.uv = float3(obj * (1.0 / 64), p.grid.z);
    v.material = p.tint;
    v.size = p.geometry.dimensions.xy;
    return v;
}
