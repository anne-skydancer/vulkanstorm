// SPDX-License-Identifier: GPL-3.0-or-later
import static_vsm;
import avatar_shadow;

[[vk::binding(0,0)]] StructuredBuffer<Projection> projections;

struct Hit {
    float4 clip : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
};

[shader("vertex")]
Hit cast(float3 position : POSITION, uint layer : TEXCOORD0) {
    Hit hit;
    hit.clip = castAvatar(position,projections[layer]);
    hit.layer = layer;
    return hit;
}

struct Page {
    uint4 fixedPage;
    uint4 compositeSource;
    uint4 outputPage; // layer, pose, fixed capacity, composite capacity
    uint4 expected;   // light-face, projection, static, pose
};
[[vk::binding(1,0)]] StructuredBuffer<Page> pages;
[[vk::binding(2,0)]] StructuredBuffer<float4> receivers; // xyz, validated logical page index
[[vk::binding(5,0)]] RWStructuredBuffer<float2> visibility;

uint validatedLayer(float4 r) {
    Page page = pages[uint(r.w)];
    uint4 o = page.outputPage;
    // Negative result is a repair request. Never consume a stale or clear
    // sample as illumination. No tap may escape into another page.
    if (!resident(page.fixedPage,page.expected.xyz,o.z) ||
        !currentComposite(page.compositeSource,page.fixedPage,o.xy,page.expected.w,o.w) ||
        any(r.xy<guardWidth-0.5) || any(r.xy>rootPitch-guardWidth-0.5) ||
        r.z<0 || r.z>1) return ~0u;
    return o.x;
}

[shader("vertex")]
float4 shade(uint index : SV_VertexID) : SV_Position {
    float4 r = receivers[index];
    uint layer = validatedLayer(r);
    if (layer==~0u) visibility[index] = float2(-1);
    else visibility[index] = float2(linearVisibility(r.xyz,layer),cubicVisibility(r.xyz,layer));
    return float4(0,0,0,1);
}

[shader("vertex")]
float4 linearOnly(uint index : SV_VertexID) : SV_Position {
    float4 r = receivers[index];
    uint layer = validatedLayer(r);
    if (layer==~0u) visibility[index] = float2(-1);
    else visibility[index] = float2(linearVisibility(r.xyz,layer),0);
    return float4(0,0,0,1);
}

[shader("vertex")]
float4 cubicOnly(uint index : SV_VertexID) : SV_Position {
    float4 r = receivers[index];
    uint layer = validatedLayer(r);
    if (layer==~0u) visibility[index] = float2(-1);
    else visibility[index] = float2(0,cubicVisibility(r.xyz,layer));
    return float4(0,0,0,1);
}

// Each query supplies its own projected geometric plane.
[[vk::binding(3,0)]] StructuredBuffer<float2> slopes;
[shader("vertex")]
float4 shadePlane(uint index : SV_VertexID) : SV_Position {
    float4 r = receivers[index];
    uint layer = validatedLayer(r);
    if (layer==~0u) visibility[index] = float2(-1);
    else visibility[index] = planeVisibility(r.xyz,slopes[index],layer);
    return float4(0,0,0,1);
}

// CPU oracle can fetch the exact triangle of each full-detail receiver,
// even on tiny folds where a screen-space derivative crosses a silhouette.
[shader("fragment")]
uint receiverID(uint triangleID : SV_PrimitiveID) : SV_Target {
    return triangleID + 1;
}
