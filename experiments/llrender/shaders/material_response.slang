// SPDX-License-Identifier: GPL-3.0-or-later
module material_response;

public struct MaterialResponse {
    public float4 diffuse;
    public float4 specular;
    public float4 frame;
};

// Legacy texture and tint are multiplied in encoded space. Only the
// forward path consumes linear colour at this boundary.
float3 toLinear(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

public float blendAlpha(float opacity, float vertexAlpha, float glare, float emission) {
    return max(0.0, vertexAlpha * max(opacity, min(1.0, glare * (1.0 - emission))));
}

public MaterialResponse resolveSurface(uint mode, float4 texel, float4 tint, float4 reflectance,
    float4 glossMap, float4 bump, float3 normal, float3 tangent, float handedness,
    float environment, float brightness, float glare) {
    float3 bitangent = cross(normal, tangent) * handedness;
    float3 local = bump.xyz * 2.0 - 1.0;
    float3 n = normalize(local.x * tangent + local.y * bitangent + local.z * normal);
    float3 colour = texel.rgb * tint.rgb;
    float3 spec = glossMap.rgb * reflectance.rgb;
    float shine = reflectance.a * bump.a;
    float env = glossMap.a * environment;
    float emission = mode == 3 ? max(brightness, texel.a) : brightness;
    MaterialResponse result;
    if (mode == 1) {
        result.diffuse = float4(toLinear(colour), blendAlpha(texel.a, tint.a, glare, emission));
        result.specular = float4(toLinear(spec), shine);
        result.frame = float4(n, env);
    } else {
        result.diffuse = max(float4(colour, emission), 0);
        result.specular = max(float4(spec, shine), 0);
        float2 packed = n.xy / sqrt(max(1.e-12, 8.0 * (1.0 + n.z))) + 0.5;
        result.frame = float4(packed, env, 0.34);
    }
    return result;
}
