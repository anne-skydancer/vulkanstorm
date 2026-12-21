// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// The mask table has 2,048 seeds followed by two rows of 64 x 64 blue noise.
[[vk::binding(0, 0)]] Sampler2D<uint> stoch_masks;
struct Coverage
{
    int st_mode;
    float st_min_alpha;
    int st_samples_hw;
    int st_samples;
    int st_seed;
    int st_frame;
};
[[vk::binding(1, 0)]] ConstantBuffer<Coverage> pass;

uint stoch_hash(uint key)
{
    uint x = key * 747796405u + 2891336453u;
    x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
    return (x >> 22u) ^ x;
}

uint stoch_frame_seed(uint seed, int frame)
{
    if (frame != 0) seed = stoch_hash(seed + uint(frame) * 0x9e3779b9u);
    return seed;
}

bool stoch_finite(float value)
{
    return (asuint(value) & 0x7f800000u) != 0x7f800000u;
}

float stoch_dither(uint2 pixel, uint seed, int frame, uint count)
{
    uint index = (pixel.y & 63u) * 64u + (pixel.x & 63u);
    int2 cell = int2(index & 2047u, count + 1u + (index >> 11u));
    float blue = (float(stoch_masks.Load(int3(cell, 0))) + 0.5) / 4096.0;
    float face = float(stoch_hash(seed ^ 0x2545f491u) >> 8u) / 16777216.0;
    float shift = frame != 0 ? float((uint(frame) * 0x9e3779b9u) >> 8u) / 16777216.0 : 0;
    return frac(blue + face + shift);
}

uint stoch_mask(float opacity, uint seed, int frame, uint2 pixel, uint count)
{
    uint scrambled = stoch_frame_seed(seed, frame);
    uint address = stoch_hash(pixel.x | (pixel.y << 16u));
    float noise = stoch_dither(pixel, seed, frame, count);
    float x = float(stoch_hash(scrambled ^ address ^ 0x5bd1e995u) >> 8u) / 16777216.0;
    uint row = min(uint(floor(clamp(opacity, 0.0, 1.0) * float(count) + noise)), count);
    return stoch_masks.Load(int3(min(uint(x * 2048), 2047u), row, 0));
}

int alpha_stochastic_mask(float opacity, uint primitive, float2 position)
{
    if (!stoch_finite(opacity)) discard;
    if (pass.st_mode == 3 && opacity < pass.st_min_alpha) discard;
    if (pass.st_mode != 2) return -1;
    uint n = uint(pass.st_samples_hw);
    uint bits = n >= 32u ? 0xffffffffu : (1u << n) - 1u;
    uint seed = stoch_hash(uint(pass.st_seed) * 0x9e3779b9u + 0x7f4a7c15u);
    seed = stoch_hash(seed ^ stoch_hash(primitive + 0x632be5abu));
    return int(stoch_mask(opacity, seed, pass.st_frame, uint2(position), uint(pass.st_samples)) & bits);
}

// The viewer attaches the two libraries to material and alpha programs.
// Compile this harness for SPIR-V validation, then export only the libraries.
[shader("fragment")]
int validateCoverage(float opacity : TEXCOORD0, uint primitive : SV_PrimitiveID, float4 p : SV_Position) : SV_Target
{
    return alpha_stochastic_mask(opacity, primitive, p.xy);
}
