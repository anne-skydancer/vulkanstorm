// SPDX-License-Identifier: GPL-3.0-or-later
// Terrain paint and reflection probe preprocessing use the viewer's selected
// precision and sample count. The GL adapter specializes those two fields.
struct Preprocess
{
    float4x4 modelview_projection_matrix;
    float4x4 modelview_matrix;
    float paintLevels;
    float filterSamples;
    float max_probe_lod;
    float mipLevel;
    float probe_strength;
    int sourceIdx;
};
[[vk::binding(6, 0)]] ConstantBuffer<Preprocess> config;
[[vk::binding(0, 0)]] Sampler2D<float4> alpha_ramp;
[[vk::binding(1, 0)]] SamplerCubeArray<float4> reflectionProbes;

[shader("vertex")]
float4 pbrTerrainBakeV(float3 position : POSITION, float2 texcoord1 : TEXCOORD1,
                      out float4 vary_texcoord0 : TEXCOORD0, out float4 vary_texcoord1 : TEXCOORD1) : SV_Position
{
    vary_texcoord0 = float4(0, 0, texcoord1);
    vary_texcoord1 = float4(texcoord1 - float2(2, 0), texcoord1 - float2(1, 0));
    return mul(float4(position, 1), config.modelview_projection_matrix);
}

// Normalize the materialized swatch mix as the terrain pass does.
// Collapsing the masked channels into the final division can move
// half-step rounding by one paint code on Mesa.
struct PaintMix { float4 weight; };
void trimWeights(float4 raw, out PaintMix result)
{
    result.weight = raw * float4(max(int4(0), int4(ceil(raw))));
}

[shader("fragment")]
float4 pbrTerrainBakeF(float4 vary_texcoord0 : TEXCOORD0, float4 vary_texcoord1 : TEXCOORD1) : SV_Target
{
    float a = alpha_ramp.Sample(vary_texcoord0.zw).a;
    float b = alpha_ramp.Sample(vary_texcoord1.xy).a;
    float mix = alpha_ramp.Sample(vary_texcoord1.zw).a;
    // Drop small contributions before normalizing. The implicit first
    // swatch is recovered from the remaining three quantized weights.
    // Keep the exact ramp interpolation before quantization. Replacing the
    // nested lerps and usage mask can flip half-step rounding on Mesa.
    float4 firstPair = lerp(float4(0, 1, 0, 0), float4(1, 0, 0, 0), a);
    float4 lastPair = lerp(float4(0, 0, 0, 1), float4(0, 0, 1, 0), b);
    PaintMix paint;
    trimWeights(lerp(lastPair, firstPair, mix) - 0.1, paint);
    paint.weight /= paint.weight.x + paint.weight.y + paint.weight.z + paint.weight.w;
    return max(float4(round(paint.weight.yzw * config.paintLevels) / config.paintLevels, 1), 0);
}

[shader("vertex")]
float4 reflectionprobeV(float3 position : POSITION, out float2 vary_fragcoord : TEXCOORD0) : SV_Position
{
    vary_fragcoord = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

[shader("vertex")]
float4 radianceGenV(float3 position : POSITION, out float3 vary_dir : TEXCOORD0) : SV_Position
{
    float4 clip = float4(position, 1);
    vary_dir = mul(clip, config.modelview_matrix).xyz;
    return clip;
}

static const float pi = 3.14159265358979323846;

float2 hammersley(uint i, uint n)
{
    return float2(float(i) / float(n), float(reversebits(i)) * 2.3283064365386963e-10);
}

float4 probe(float3 direction, float lod)
{
    float4 coordinate = float4(direction, float(config.sourceIdx));
    return reflectionProbes.SampleLevel(coordinate, clamp(lod, 0, config.max_probe_lod));
}

[shader("fragment")]
float4 irradianceGenF(float3 vary_dir : TEXCOORD0) : SV_Target
{
    // The interpolated face direction retains its length in this basis.
    float3 t = normalize(cross(float3(0, 1, 0), vary_dir));
    float3x3 basis = float3x3(t, cross(vary_dir, t), vary_dir);
    float4 sum = 0;
    for (uint i = 0; i < 32; ++i)
    {
        float2 xi = hammersley(i, 32);
        float cosTheta = sqrt(1 - xi.y);
        float sinTheta = sqrt(xi.y);
        float angle = 2 * pi * xi.x;
        float3 local = normalize(float3(sinTheta * cos(angle), sinTheta * sin(angle), cosTheta));
        float pdf = cosTheta / pi;
        float lod = 0.5 * log2((6.0 * 64 * 64) / (32 * pdf)) + 2;
        sum += probe(mul(local, basis), lod);
    }
    return max(sum / 32.0, 0);
}

float3 halfway(float2 xi, float roughness, float3 n)
{
    float seed = dot(n.xz, float2(12.9898, 78.233));
    float phase = seed - 3.14 * floor(seed / 3.14);
    float angle = 2 * pi * xi.x + 0.1 * frac(sin(phase) * 43758.5453);
    float alpha = roughness * roughness;
    float z = sqrt((1 - xi.y) / (1 + (alpha * alpha - 1) * xi.y));
    float radial = sqrt(1 - z * z);
    float3 up = abs(n.z) < 0.999 ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 t = normalize(cross(up, n));
    float3 b = normalize(cross(n, t));
    return normalize(t * (radial * cos(angle)) + b * (radial * sin(angle)) + n * z);
}

[shader("fragment")]
float4 radianceGenF(float3 vary_dir : TEXCOORD0) : SV_Target
{
    float3 n = normalize(vary_dir);
    uint width, height, layers;
    reflectionProbes.GetDimensions(width, height, layers);
    float texelAngle = 4 * pi / (6.0 * float(width) * float(width));
    float roughness = config.mipLevel / config.max_probe_lod;
    float alpha = roughness * roughness;
    uint count = uint(max(config.filterSamples * roughness, 1));
    float4 sum = 0;
    float weight = 0;
    for (uint i = 0; i < count; ++i)
    {
        float3 h = halfway(hammersley(i, count), roughness, n);
        float3 ray = 2.0 * dot(n, h) * h - n;
        float facing = saturate(dot(n, ray));
        if (facing > 0)
        {
            float nh = saturate(dot(n, h));
            float den = nh * nh * (alpha * alpha - 1) + 1;
            float distribution = (alpha * alpha) / (pi * den * den);
            float pdf = distribution * nh / (4 * nh) + 0.0001;
            float sampleAngle = 1.0 / (float(count) * pdf);
            float lod = roughness == 0 ? 0 : 0.5 * log2(sampleAngle / texelAngle) + 1;
            sum += probe(ray, lod) * facing;
            weight += facing;
        }
    }
    float4 result = max(sum / weight, 0);
    result.a *= config.probe_strength;
    return result;
}
