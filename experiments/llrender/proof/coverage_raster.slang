// SPDX-License-Identifier: GPL-3.0-or-later
// Read the depth of every physical sample. Never resolve a multisample pixel.
[[vk::binding(5,0)]] RWStructuredBuffer<float> depths;
[[vk::binding(6,0)]] Sampler2DMSArray<float> source;

[shader("vertex")]
float4 readSamples(uint layer : TEXCOORD0, uint pixel : SV_VertexID) : SV_Position {
    uint width, height, layers, count;
    source.GetDimensions(width,height,layers,count);
    int3 address = int3(pixel%width,pixel/width,layer);
    for (uint s=0; s<count; ++s) {
        depths[pixel*count+s] = source.Load(address,s);
    }
    return float4(0,0,0,1);
}
