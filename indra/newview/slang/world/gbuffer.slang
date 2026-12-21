// SPDX-License-Identifier: GPL-3.0-or-later
module gbuffer;

// The lighting passes identify material families by the normal target's alpha.
public static const float GBufferAtmos = 0.34;
public static const float GBufferPbr = 0.67;

public struct GBuffer
{
    public float4 diffuse : SV_Target0;
    public float4 specular : SV_Target1;
    public float4 normal : SV_Target2;
#if GBUFFER_EMISSIVE
    public float4 emissive : SV_Target3;
#endif
}

public void mirrorClip(float3 position, float mirrorFlag, float4 plane)
{
    if (mirrorFlag > 0.0 && dot(position, plane.xyz) + plane.w < 0.0)
        discard;
}

public float3 tangentNormal(float3 sampleRGB, float3 normal, float3 tangent, float handedness)
{
    float3 local = sampleRGB * 2.0 - 1.0;
    float3 bitangent = handedness * cross(normal, tangent);
    return normalize(local.x * tangent + local.y * bitangent + local.z * normal);
}

// The normal decoder expects the sphere-map projection in XY. Its Z and
// W channels carry independent values and must bypass the colour clamp.
public GBuffer packGBufferRaw(float4 diffuse, float4 specular, float3 normal,
                              float environment, float flag, float3 emissive)
{
    GBuffer result;
    result.diffuse = diffuse;
    result.specular = specular;
    float2 encoded = normal.xy / sqrt(8.0 * normal.z + 8.0) + 0.5;
    result.normal = float4(encoded, environment, flag);
#if GBUFFER_EMISSIVE
    result.emissive = float4(emissive, 0);
#endif
    return result;
}

// Material surfaces require non-negative colour even on float targets.
// The simple diffuse and bump families preserve their original signed values.
public GBuffer packGBuffer(float4 diffuse, float4 specular, float3 normal,
                           float environment, float flag, float3 emissive)
{
    return packGBufferRaw(max(diffuse, float4(0)), max(specular, float4(0)), normal,
                          environment, flag, max(emissive, float3(0)));
}
