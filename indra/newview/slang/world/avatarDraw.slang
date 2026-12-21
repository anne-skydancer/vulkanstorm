// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

struct Fabric
{
    float4 gWindDir;
    float4 gSinWaveParams;
    float4 gGravity;
};
[[vk::binding(5, 0)]] ConstantBuffer<Fabric> cloth;

// System clothing deforms before posing. Preserve the viewer's truncated
// wave and its asymmetric gravity term, including the two phase offsets.
void flutter(float4x4 skin, float4 garment, inout float4 point, inout float3 n)
{
    float exposure = dot(n, cloth.gWindDir.xyz);
    float height = dot(skin[2], point);
    float3 phase = (height * 0.015 + exposure) * cloth.gSinWaveParams.xyz + cloth.gSinWaveParams.w;
    phase.xz = frac(phase.xz * 0.159154943 - float2(0, 1.5707963)) * 6.28318530;
    phase -= 3.141592;
    float3 square = phase * phase;
    float3 wave = -square * 0.00018542 + 0.0083143;
    wave = wave * -square + 0.166666;
    wave = wave * -square + 1.0;
    wave *= phase;
    wave = wave * cloth.gWindDir.w + (exposure * 2.0 + 1.0) * cloth.gWindDir.w;
    wave.x += min(dot(n, cloth.gGravity.xyz), 0.2) * 1.5;
    wave = max(wave * garment.w, -1.0);
    point.xyz += garment.xyz * wave.x;
    n = normalize(n + (cloth.gWindDir.xyz * wave.z + n) * 2.0);
}

[shader("vertex")]
float4 avatarV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
#ifdef AVATAR_CLOTH
               float4 clothing : TEXCOORD1,
#endif
               out float3 vary_normal : TEXCOORD0, out float2 vary_texcoord0 : TEXCOORD1,
               out float3 vary_position : TEXCOORD2) : SV_Position
{
    float4x4 skin = avatarSkin();
    float4 point = float4(position, 1);
    float3 n = avatarDirection(skin, normal);
#ifdef AVATAR_CLOTH
    flutter(skin, clothing, point, n);
#endif
    float4 eye = avatarEye(skin, point);
    vary_texcoord0 = texcoord0;
    vary_normal = n;
    vary_position = eye.xyz;
    return mul(eye, draw.projection_matrix);
}

[shader("vertex")]
float4 avatarPreviewV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
                      out float4 vertex_color : COLOR, out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    float4x4 skin = avatarSkin();
    float4 eye = avatarEye(skin, float4(position, 1));
    float3 n = avatarDirection(skin, normal);
    atmosphere(eye.xyz);
    vertex_color = lighting(eye.xyz, n, draw.color);
    vary_texcoord0 = texcoord0;
    return mul(eye, draw.projection_matrix);
}

// Original forward eye preview. Kept for the offline viewer asset even
// though deferred rendering uses avatarEyesV instead.
__target_intrinsic(glsl, "calcLightingSpecular")
float4 previewSpecular(float3 eye, float3 direction, float4 tint, inout float4 reflection);

[shader("vertex")]
float4 eyeballV(float3 position : POSITION, float3 normal : NORMAL, float4 diffuse_color : COLOR,
                float2 texcoord0 : TEXCOORD0, out float4 vertex_color : COLOR,
                out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    float4 point = float4(position, 1);
    float3 eye = mul(point, draw.modelview_matrix).xyz;
    float3 n = normalize(mul(normal, draw.normal_matrix));
    float4 specular = 1;
    atmosphere(eye);
    vertex_color = previewSpecular(eye, n, diffuse_color, specular);
    vary_texcoord0 = animated(texcoord0);
    return mul(point, draw.modelview_projection_matrix);
}
