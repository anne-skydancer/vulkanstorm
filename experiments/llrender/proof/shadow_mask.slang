// SPDX-License-Identifier: GPL-3.0-or-later
// Independent alpha-mask depth pass. Discard must precede depth writes.
[[vk::binding(0,0)]] Sampler2D<float4> baseMap;

[shader("fragment")]
void writeMask([[vk::location(0)]] float4 colour : COLOR,
               [[vk::location(1)]] float2 uv : TEXCOORD0,
               [[vk::location(2)]] nointerpolation float2 policy : TEXCOORD1) {
    float alpha = baseMap.Sample(uv).a;
    float cutoff = policy.x;
    uint mode = uint(policy.y);
    if (mode == 0) {
        if (alpha * colour.a < cutoff) discard;
    } else {
        // Classic: the texture cutoff and the observed shadow-coverage
        // threshold are separate tests. Fullbright ignores vertex alpha.
        float factor = mode == 1 ? colour.a : 1.0;
        if (alpha < cutoff || alpha * factor < 0.88) discard;
    }
}
