// SPDX-License-Identifier: GPL-3.0-or-later
// Opaque and cutout casters. Each sample has its own perspective-correct
// UV and depth test. An alpha rejection never writes that sample's depth.
import avatar_shadow;

struct Surface {
    float4 uv;         // scale.xy, offset.xy
    float4 image;      // rotation, layer, glTF convention, alpha mode
    float4 factors;    // base alpha, cutoff, unused
};
[[vk::binding(0,0)]] StructuredBuffer<Projection> projections;
[[vk::binding(2,0)]] StructuredBuffer<Surface> surfaces;
[[vk::binding(6,0)]] Sampler2DArray<float4> albedo;

struct Hit {
    float4 clip : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
    sample float2 uv : TEXCOORD0;
    nointerpolation uint material : TEXCOORD1;
};

// Match room.slang. Legacy rotates about the face centre before scaling.
// glTF scales first, then rotates and translates in top-left coordinates.
float2 transformUV(float2 uv, Surface s) {
    bool gltf = s.image.z != 0;
    float2 p = gltf ? float2(uv.x,1-uv.y)*s.uv.xy : uv-.5;
    float c = cos(s.image.x), t = sin(s.image.x);
    float2 q = float2(c*p.x+t*p.y,c*p.y-t*p.x);
    if (!gltf) return q*s.uv.xy+.5+s.uv.zw;
    q += s.uv.zw;
    return float2(q.x,1-q.y);
}

[shader("vertex")]
Hit maskVertex(float3 position : POSITION, uint layer : TEXCOORD0,
               float2 uv : TEXCOORD1, uint material : TEXCOORD2) {
    Hit hit;
    hit.clip = castAvatar(position,projections[layer]);
    hit.layer = layer;
    hit.uv = transformUV(uv,surfaces[material]);
    hit.material = material;
    return hit;
}

[shader("fragment")]
void maskPixel(Hit hit) {
    Surface s = surfaces[hit.material];
    if (s.image.w==2) {
        float alpha = albedo.SampleLevel(float3(hit.uv,s.image.y),0).a;
        if (s.factors.x*alpha<s.factors.y) discard;
    }
}
