// SPDX-License-Identifier: GPL-3.0-or-later
module skin;

// Inputs already include the bind shape. The test packs one 110-joint
// palette three vec4s into the buffer, in the viewer's column order.
[[vk::binding(6,0)]] StructuredBuffer<float4> skinPalette;

float4 blendColumn(int4 offsets, float4 w)
{
    precise float4 c = skinPalette[offsets.x] * w.x
                     + skinPalette[offsets.y] * w.y
                     + skinPalette[offsets.z] * w.z
                     + skinPalette[offsets.w] * w.w;
    return c;
}

float4x4 skinTransform(float4 packed)
{
    precise float4 w = frac(packed);
    w *= 1.0 / (w.x + w.y + w.z + w.w);
    int4 offsets = 3 + 3 * int4(clamp(floor(packed), 0.0, 109.0));
    float4 a = blendColumn(offsets, w);
    float4 b = blendColumn(offsets + 1, w);
    float4 c = blendColumn(offsets + 2, w);
    return float4x4(float4(a.xyz, 0), float4(b.xyz, 0), float4(c.xyz, 0),
                    float4(a.w, b.w, c.w, 1));
}

// Each Slang row carries a GL column. Apply skin then view as a single
// transform so the position and its two displaced endpoints round together.
public void skinVertex(float3 position, float3 normal, float4 tangent, float4 weight4,
                       float4x4 view, float4x4 projection,
                       out float3 eye, out float3 n, out float4 t, out float4 clip)
{
    precise float4x4 m = mul(skinTransform(weight4), view);
    // Keep the entire product precise. Swizzling the expression directly
    // loses NoContraction on the matrix product in glslang.
    precise float4 p = mul(float4(position, 1), m);
    precise float4 normalEnd = mul(float4(normal + position, 1), m);
    precise float4 tangentEnd = mul(float4(tangent.xyz + position, 1), m);
    precise float4 projected = mul(float4(p.xyz, 1), projection);
    eye = p.xyz;
    n = normalEnd.xyz - p.xyz;
    t = float4(tangentEnd.xyz - p.xyz, tangent.w);
    clip = projected;
}

public float4 skinShadow(float3 position, float4 weight4, float4x4 view, float4x4 projection)
{
    precise float4x4 m = mul(skinTransform(weight4), view);
    precise float4 p = mul(float4(position, 1), m);
    precise float4 projected = mul(p, projection);
    return projected;
}
