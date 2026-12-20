// SPDX-License-Identifier: GPL-3.0-or-later
// Relative transform is the CPU face writer's pairwise affine sum.
// Combined projection follows the unrigged directional shadow pass.
struct Matrix { float4 x, y, z, w; };
struct Caster { Matrix relative, clip; };
[[vk::binding(0,0)]] StructuredBuffer<Caster> draws;

[shader("vertex")]
float4 project([[vk::location(0)]] float4 position : POSITION,
               uint start : SV_StartInstanceLocation) : SV_Position
{
    Caster draw=draws[start];
    Matrix m=draw.relative;
    precise float3 local=(position.x*m.x.xyz+position.y*m.y.xyz) +
                         (position.z*m.z.xyz+m.w.xyz);
    Matrix q=draw.clip;
    precise float4 clip=mul(float4(local,1),float4x4(q.x,q.y,q.z,q.w));
    return clip;
}

[shader("fragment")]
void depthOnly() {}

// Match the solid directional pass even when the host enables colour writes.
[shader("fragment")]
float4 white() : SV_Target0 { return float4(1,1,1,1); }

[shader("vertex")]
float4 screen(uint id : SV_VertexID) : SV_Position
{
    return float4(id==1 ? 3 : -1,id==2 ? 3 : -1,0,1);
}

[[vk::binding(1,0)]] Sampler2D<float> original;
[[vk::binding(2,0)]] Sampler2D<float> candidate;

[shader("fragment")]
void difference(float4 p : SV_Position)
{
    int3 at=int3(int2(p.xy),0);
    if (original.Load(at)==candidate.Load(at)) discard;
}
