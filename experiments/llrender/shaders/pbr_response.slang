// SPDX-License-Identifier: GPL-3.0-or-later
module pbr_response;

// Encoded base and emissive samples. Use linear storage for their raw
// texels to avoid a second sRGB decode. ORM and normal data are linear.
public struct PbrResponse {
    public float4 base;
    public float3 orm;
    public float3 normal;
    public float3 emissive;
};

float3 decodeColour(float3 encoded) {
    return select(encoded <= 0.04045, encoded / 12.92, pow((encoded + 0.055) / 1.055, 2.4));
}

// Forward clipping (if enabled) tests the source texel. Opaque cutouts
// and their shadow masks compare the product with the vertex opacity.
public bool pbrReject(float texelAlpha, float tintAlpha, float cutoff, bool forward) {
    return (forward ? texelAlpha : texelAlpha * tintAlpha) < cutoff;
}

public PbrResponse resolvePbr(float4 texel, float4 tint, float3 orm, float3 bump,
        float3 emissiveMap, float3 emissiveFactor, float roughness, float metallic,
        float3 normal, float3 tangent, float handedness, bool frontFacing) {
    float3 bitangent = cross(normal, tangent) * handedness;
    float3 local = bump * 2.0 - 1.0;
    float3 n = local.x * tangent + local.y * bitangent + local.z * normal;
    PbrResponse m;
    m.base = max(float4(decodeColour(texel.rgb), texel.a) * tint, 0.0);
    m.orm = max(orm * float3(1.0, roughness, metallic), 0.0);
    m.normal = normalize(n) * (frontFacing ? 1.0 : -1.0);
    m.emissive = max(decodeColour(emissiveMap) * emissiveFactor, 0.0);
    return m;
}

public float4 pbrFrame(float3 n) {
    // At the exact south pole the reference has 0/0. Any point on
    // the encoded rim decodes to -Z. Choose one deterministically.
    float2 packed = n.z <= -1.0 ? float2(1.0, 0.5) : n.xy / sqrt(8.0 * n.z + 8.0) + 0.5;
    return float4(packed, 0.0, 0.67);
}

public float pbrGlow(float3 emissiveMap, float3 emissiveFactor, float strength) {
    float3 e = decodeColour(emissiveMap) * emissiveFactor;
    return strength * max(e.x, max(e.y, e.z));
}

// Scalar reference shadow coverage for blended surfaces only. Coloured
// transmission and proxy coverage use independent visibility contracts.
public bool pbrBlendReject(float opacity, float targetX, float clipW) {
    return opacity < 0.05 || (opacity < 0.88 && frac(0.5 * floor(targetX / clipW)) < 0.25);
}

// Right-handed SL texture animation precedes the per-map glTF transform.
// animationX/Y are rows of the affine SL matrix, khr is (scale.xy, rotation).
public float2 pbrUV(float2 uv, float4 animationX, float4 animationY, float3 khr, float2 offset) {
    float4 v = float4(uv, 0, 1);
    float2 q = float2(dot(animationX, v), 1.0 - dot(animationY, v)) * khr.xy;
    float2 basis = float2(cos(khr.z), sin(khr.z));
    float2 transformed = float2(dot(q,basis), q.y*basis.x - q.x*basis.y) + offset;
    return float2(transformed.x, 1.0 - transformed.y);
}

// Remove texture scale while preserving orientation. The adjusted tangent
// and sign must use the normal map's transform independently of the base UV.
public float4 pbrTangent(float4 tangent, float3 normal, float4 animationX, float4 animationY, float3 khr) {
    float2 orientation = sign(khr.xy);
    float2 rot = float2(cos(khr.z), sin(khr.z)) * orientation;
    float2 coeff = float2(dot(animationX.xy, rot), -dot(animationY.xy, rot));
    coeff = any(coeff != 0.0) ? normalize(coeff) : float2(1.0, 0.0);
    float3 bitangent = tangent.w * cross(normal, tangent.xyz);
    float3 t = normalize(tangent.xyz * coeff.x + bitangent * coeff.y);
    return float4(t, tangent.w * orientation.x * orientation.y);
}
