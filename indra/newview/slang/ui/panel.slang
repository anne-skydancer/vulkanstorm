// SPDX-License-Identifier: GPL-3.0-or-later
// Screen and editor primitives keep their established combined transform.
// World-space overlays use a separate projection in overlay.slang.
struct Panel
{
    float4x4 modelview_projection_matrix;
    float4x4 modelview_matrix;
    float4x4 texture_matrix0;
    float4 color;
    float4 clip_plane;
    float2 direction;
    float resScale;
    float minimum_alpha;
    float alpha_scale;
    float ambiance;
    float tint;
    float tolerance;
    float dither_scale_s;
    float dither_scale_t;
    float dither_scale;
};
[[vk::binding(6, 0)]] ConstantBuffer<Panel> panel;
[[vk::binding(0, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(1, 0)]] Sampler2D<float4> tex0;
[[vk::binding(2, 0)]] Sampler2D<float4> tex1;
[[vk::binding(3, 0)]] Sampler2D<float4> dither_tex;
[[vk::binding(4, 0)]] Sampler2D<float4> diffuseRect;

float4 panelPosition(float3 position)
{
    return mul(float4(position, 1), panel.modelview_projection_matrix);
}

[shader("vertex")]
float4 uiV(float3 position : POSITION, float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
           out float2 vary_texcoord0 : TEXCOORD0, out float4 vertex_color : COLOR) : SV_Position
{
    vary_texcoord0 = mul(float4(texcoord0, 0, 1), panel.texture_matrix0).xy;
    vertex_color = diffuse_color;
    return panelPosition(position);
}

[shader("fragment")]
float4 uiF(float2 vary_texcoord0 : TEXCOORD0, float4 vertex_color : COLOR) : SV_Target
{
    return vertex_color * diffuseMap.Sample(vary_texcoord0);
}

[shader("fragment")]
float4 alphamaskF(float2 vary_texcoord0 : TEXCOORD0, float4 vertex_color : COLOR) : SV_Target
{
    float4 pixel = vertex_color * diffuseMap.Sample(vary_texcoord0);
    if (pixel.a < panel.minimum_alpha) discard;
    return max(pixel, 0);
}

[shader("vertex")]
float4 clipV(float3 position : POSITION, out float3 vary_position : TEXCOORD0) : SV_Position
{
    vary_position = mul(float4(position, 1), panel.modelview_matrix).xyz;
    return panelPosition(position);
}

[shader("fragment")]
float4 clipF(float3 vary_position : TEXCOORD0) : SV_Target
{
    if (dot(vary_position, panel.clip_plane.xyz) + panel.clip_plane.w < 0) discard;
    return max(panel.color, 0);
}

[shader("vertex")]
float4 benchmarkV(float3 position : POSITION, out float2 tc0 : TEXCOORD0) : SV_Position
{
    tc0 = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

[shader("fragment")]
float4 benchmarkF(float2 tc0 : TEXCOORD0) : SV_Target
{
    return diffuseMap.Sample(tc0);
}

[shader("vertex")]
float4 splattexturerectV(float3 position : POSITION, out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = position.xy * 0.5 + 0.5;
    return panelPosition(position);
}

[shader("fragment")]
float4 reflectionmipF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    return float4(diffuseRect.Sample(vary_texcoord0).rgb, 0);
}

[shader("fragment")]
float4 gaussianF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    static const float weights[9] = {0.0002, 0.0060, 0.0606, 0.2417, 0.3829,
                                     0.2417, 0.0606, 0.0060, 0.0002};
    float3 sum = 0;
    for (int i = 0; i < 9; ++i)
    {
        float2 uv = vary_texcoord0 + (i - 4) * panel.direction * panel.resScale;
        sum += diffuseRect.Sample(uv).rgb * weights[i];
    }
    return max(float4(sum, 0), 0);
}

[shader("vertex")]
float4 solidcolorV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                   out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = texcoord0;
    return panelPosition(position);
}

[shader("fragment")]
float4 solidcolorF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    return float4(panel.color.rgb, tex0.Sample(vary_texcoord0).a * panel.color.a);
}

[shader("fragment")]
float4 onetexturefilterF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    float3 rgb = tex0.Sample(vary_texcoord0).rgb;
    if (rgb.r + rgb.g + rgb.b < panel.tolerance) discard;
    return float4(rgb, 0.95);
}

// Preserve the two-coordinate vertex layout even though the comparison
// intentionally samples both textures at the first coordinates.
[shader("vertex")]
float4 twotexturecompareV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0, float2 texcoord1 : TEXCOORD1,
                          out float2 vary_texcoord0 : TEXCOORD0, out float2 vary_texcoord1 : TEXCOORD1) : SV_Position
{
    vary_texcoord0 = texcoord0;
    vary_texcoord1 = texcoord1;
    return panelPosition(position);
}

[shader("fragment")]
float4 twotexturecompareF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    float4 delta = abs(tex0.Sample(vary_texcoord0) - tex1.Sample(vary_texcoord0));
    float2 scale = float2(panel.dither_scale_s, panel.dither_scale_t);
    float3 limit = dither_tex.Sample(vary_texcoord0 * scale).rgb * panel.dither_scale;
    return float4(select(delta.rgb < limit, float3(0), delta.rgb), delta.a);
}

[shader("vertex")]
float4 pathfindingV(float3 position : POSITION, float4 diffuse_color : COLOR, float3 normal : NORMAL,
                    out float4 vertex_color : COLOR) : SV_Position
{
    float light = max(dot(normal, float3(-0.75, 1, 1) * 0.5), 0);
    light += max(dot(normal, float3(0.5, -0.6, 0.4) * 0.25), 0);
    light += max(dot(normal, float3(0.5, -0.8, 0.3) * 0.5), 0);
    vertex_color = float4(diffuse_color.rgb * panel.tint * clamp(light, panel.ambiance, 1),
                          diffuse_color.a * panel.alpha_scale);
    return panelPosition(position);
}

[shader("vertex")]
float4 pathfindingNoNormalV(float3 position : POSITION, float4 diffuse_color : COLOR,
                            out float4 vertex_color : COLOR) : SV_Position
{
    vertex_color = float4(diffuse_color.rgb * panel.tint, diffuse_color.a * panel.alpha_scale);
    return panelPosition(position);
}

[shader("fragment")]
float4 pathfindingF(float4 vertex_color : COLOR) : SV_Target
{
    return vertex_color;
}
