// SPDX-License-Identifier: GPL-3.0-or-later

struct Surface
{
    float4 albedo : SV_Target0;
    float4 material : SV_Target1;
    float4 normal : SV_Target2;
    float4 emissive : SV_Target3;
};

void mirror(float3 p) { __intrinsic_asm "mirrorClip"; }
float4 encode(float3 n, float env, float flag) { __intrinsic_asm "encodeNormal"; }
float atmosFlag() { __intrinsic_asm "(GBUFFER_FLAG_HAS_ATMOS)"; }
float pbrFlag() { __intrinsic_asm "(GBUFFER_FLAG_HAS_PBR)"; }
float3 toLinear(float3 c) { __intrinsic_asm "srgb_to_linear"; }

void surfaceInterface()
{
    __requirePrelude("void mirrorClip(vec3);");
    __requirePrelude("vec4 encodeNormal(vec3, float, float);");
}

float3 tangentNormal(float3 sample, float3 n, float3 t, float handedness, bool front)
{
    float3 b = handedness * cross(n, t);
    float3 world = normalize(sample.x * t + sample.y * b + sample.z * n);
    return world * (front ? 1. : -1.);
}
