// SPDX-License-Identifier: GPL-3.0-or-later
// One SSBO, three regions. The directory maps a slot to the current
// generation, then to local-space probe masks. Hits have no atlas coordinates.
// Writers and readers are separate programs on one ordered submission queue.
#ifdef TINT_PRODUCER
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> tintHeap;
#else
[[vk::binding(6, 0)]] StructuredBuffer<uint> tintHeap;
#endif
static const uint slotCount = 2048;
static const uint masks = 4096;
static const uint flags = 2048;
static const uint hitCount = 4194304;
static const uint base = slotCount + (masks + flags) * slotCount;

uint tintHash(uint x)
{
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return x ^ (x >> 16);
}

// Every layer of a pixel visits the same addresses. Unrelated pixels may
// add bits to the mask but cannot lengthen a linked list or hide a hit.
// The odd stride spans the entire power-of-two table. Never stop at an
// expired slot: a newer producer may have reused an earlier probe.
uint hitAddress(uint hash, uint probe)
{
    uint step = tintHash(hash ^ 0x9e3779b9u) | 1u;
    return base + 4 * ((hash + probe * step) & (hitCount - 1));
}

#ifdef TINT_PRODUCER
public void recordTint(uint slot, uint2 pixel, float z, float4 rgba, float3 linearFactor)
{
    uint key = pixel.x | (pixel.y << 16);
    uint h = tintHash(key);
    uint group = slotCount + slot * (masks + flags);
    uint owner = tintHeap[slot];
    uint hash = tintHash(h ^ owner);
    float3 c = saturate(rgba.rgb);
    float3 linear = select(c <= .04045, c / 12.92, pow((c + .055) / 1.055, 2.4));
    float3 absorb = (1 - saturate(linear * linearFactor)) * 2.4 + 0.35;
    float3 t = exp(-rgba.a * absorb) * (1 - smoothstep(.80, .95, rgba.a));
    uint3 code = uint3(floor(saturate(t) * 1023 + .5));

    // No locks or waiting for neighbours. Expired records may be claimed
    // only after the owner has advanced past that generation.
    for (uint attempt = 0; attempt < 32; ++attempt)
    {
        uint p = hitAddress(hash, attempt);
        uint old;
        InterlockedAdd(tintHeap[p], 0u, old);
        if (old != 0 && tintHeap[old & (slotCount - 1)] == old) continue;
        uint prior;
        InterlockedCompareExchange(tintHeap[p], old, owner, prior);
        if (prior != old) continue;
        tintHeap[p+1] = key;
        tintHeap[p+2] = asuint(z);
        tintHeap[p+3] = code.x | (code.y << 10) | (code.z << 20);
        InterlockedOr(tintHeap[group + (h & (masks - 1))], 1u << attempt);
        return;
    }
    // A conservative bit per hash subgroup. An exhausted ray may lose
    // colour but cannot affect depth or turn off the whole lamp.
    InterlockedOr(tintHeap[group + masks + ((h >> 5) & (flags - 1))], 1u << (h & 31));
}

[shader("fragment")]
float4 checkTintWrite(float4 ray : TEXCOORD0, float4 sheet : TEXCOORD1, float3 factor : TEXCOORD2) : SV_Target
{
    recordTint(uint(ray.x), uint2(ray.yz), ray.w, sheet, factor);
    return sheet;
}
#else
public float3 readTint(uint slot, uint2 pixel, float reference)
{
    if (slot == 0 || slot >= slotCount) return 1;
    uint key = pixel.x | (pixel.y << 16);
    uint h = tintHash(key);
    uint group = slotCount + slot * (masks + flags);
    uint probes = tintHeap[group + (h & (masks - 1))];
    if (probes == 0) return 1;
    uint failed = tintHeap[group + masks + ((h >> 5) & (flags - 1))];
    if ((failed & (1u << (h & 31))) != 0) return 1;
    uint owner = tintHeap[slot];
    uint hash = tintHash(h ^ owner);
    float3 transmission = 1;
    while (probes != 0)
    {
        uint p = hitAddress(hash, firstbitlow(probes));
        probes &= probes - 1;
        if (tintHeap[p] == owner && tintHeap[p+1] == key && asfloat(tintHeap[p+2]) < reference)
        {
            uint packed = tintHeap[p+3];
            transmission *= float3(uint3(packed, packed >> 10, packed >> 20) & 1023u) / 1023.0;
        }
    }
    return transmission;
}

[shader("fragment")]
float3 checkTintRead(float4 ray : TEXCOORD0) : SV_Target
{
    return readTint(uint(ray.x), uint2(ray.yz), ray.w);
}
#endif
