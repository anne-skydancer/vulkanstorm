// SPDX-License-Identifier: GPL-3.0-or-later
// Targets are reserved exclusively for this update. No GPU readback in
// the build path. Dirty pages are distinct in logical and physical space.
static const uint width = 64;
struct Job {
    uint4 address; // logical key, depth layer, first tint layer, reserved
    uint4 stamp;   // owner, light revision, local caster revision, reserved
};
[[vk::binding(0,0)]] RWStructuredBuffer<uint> counts;
[[vk::binding(1,0)]] [[vk::image_format("rgba16")]] RWTexture2DArray<float4> layers;
// Four scalar words per entry, read as one uint4 by the resolve stage.
[[vk::binding(2,0)]] RWStructuredBuffer<uint> tableOut;
[[vk::binding(3,0)]] StructuredBuffer<Job> work;

uint addressOf(uint2 xy, uint layer) {
    return (layer*width+xy.y)*width+xy.x;
}

void stamp(uint key, uint3 revision) {
    tableOut[4*key+1] = revision.x;
    tableOut[4*key+2] = revision.y;
    tableOut[4*key+3] = revision.z;
}

[shader("compute")]
[numthreads(8,8,1)]
void resetLayers(uint3 id : SV_DispatchThreadID) {
    uint4 job = work[id.z].address;
    // Owner zero is never valid. Keep the table private until the
    // post-publication barrier orders all lanes before the first reader.
    if (all(id.xy == 0)) {
        tableOut[4*job.x] = job.y | (job.z<<10);
        stamp(job.x,uint3(0));
    }
    counts[addressOf(id.xy,job.y)] = 0;
    layers[uint3(id.xy,job.z)] = float4(1);
    layers[uint3(id.xy,job.z+1)] = float4(1);
}

// Reversed-Z opaque depth is already complete. The test MUST precede
// storage side effects. An unordered pair is sufficient because the two
// depths are tested independently and the RGB factors multiply.
[shader("fragment")]
[earlydepthstencil]
void collect(float4 position : SV_Position, float3 tint : TEXCOORD0,
             nointerpolation uint2 dst : TEXCOORD1) {
    uint2 xy = uint2(position.xy);
    uint index;
    InterlockedAdd(counts[addressOf(xy,dst.x)],1,index);
    if (index < 2)
        layers[uint3(xy,dst.y+index)] = float4(tint,1.0 / (position.w * 16.0));
}

[shader("compute")]
[numthreads(128,1,1)]
void publish(uint3 group : SV_GroupID, uint thread : SV_GroupIndex) {
    Job job = work[group.x];
    // Separate scalar stores leave the count word exclusively atomic.
    if (thread == 0) stamp(job.address.x,job.stamp.xyz);
    uint value = 0;
    for (uint i = thread; i < width*width; i += 128)
        value = max(value,counts[job.address.y*width*width+i]);
    if (value > 0) {
        // Count 3 is an explicit overflow sentinel even if only one
        // texel overflowed. Never present its truncated stack as valid.
        uint word = job.address.y | (min(value,3u)<<8) | (job.address.z<<10);
        InterlockedMax(tableOut[4*job.address.x],word);
    }
}

[shader("compute")]
[numthreads(1,1,1)]
void publishOpaque(uint3 group : SV_GroupID) {
    Job job = work[group.x];
    tableOut[4*job.address.x] = job.address.y | (job.address.z<<10);
    stamp(job.address.x,job.stamp.xyz);
}
