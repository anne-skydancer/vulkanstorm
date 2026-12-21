// SPDX-License-Identifier: GPL-3.0-or-later
module skin;

// Renderer palette convention: xyz of each column is a basis vector,
// w is the corresponding translation component. One joint is 48 bytes.
struct Joint
{
    float4 x, y, z;
};

#ifdef VIEWER_SKIN
// The display device already owns the pose-ring range and the fallback
// uniform palette. Use its linked objectSkinV symbol for either binding.
public float4x4 skinTransform(float4 weights)
{
    __intrinsic_asm "getObjectSkinnedTransform()";
}
#else
// The portable binding is a read-only range for this draw, starting at
// joint zero. At least one joint is required for a skinned mesh.
[[vk::binding(7, 0)]] StructuredBuffer<Joint> joints;

public float4x4 skinTransform(float4 weights)
{
    uint count, stride;
    joints.GetDimensions(count, stride);
    int4 indices = int4(clamp(floor(weights), 0.0, float(min(count, 110u) - 1u)));
    float4 w = frac(weights);
    w *= 1.0 / (w.x + w.y + w.z + w.w);
    Joint a = joints[indices.x], b = joints[indices.y];
    Joint c = joints[indices.z], d = joints[indices.w];
    float4 x = a.x * w.x + b.x * w.y + c.x * w.z + d.x * w.w;
    float4 y = a.y * w.x + b.y * w.y + c.y * w.z + d.y * w.w;
    float4 z = a.z * w.x + b.z * w.y + c.z * w.z + d.z * w.w;
    return float4x4(float4(x.xyz, 0), float4(y.xyz, 0), float4(z.xyz, 0),
                    float4(x.w, y.w, z.w, 1));
}
#endif
