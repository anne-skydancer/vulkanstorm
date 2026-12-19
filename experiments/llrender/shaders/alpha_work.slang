// SPDX-License-Identifier: GPL-3.0-or-later
import material_response;
import coverage;

// Post-skin input shared by all three ordered passes. The host certifies
// one fully resident mip, ordinary blend, no custom blend or glow passes.
struct Input {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float4 tint : COLOR;
    uint4 id : TEXCOORD1; // layer, face, frame, material bits
};
struct V {
    float4 p : SV_Position;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    nointerpolation float4 tint : COLOR;
    nointerpolation uint4 id : TEXCOORD1;
};

[[vk::binding(0,0)]] Sampler2D<uint> masks;
[[vk::binding(4,0)]] Sampler2DArray<float4> diffuse;
[[vk::binding(5,0)]] Sampler2D<float> sunMap;

[shader("vertex")]
V project(Input i) {
    V v;
    v.p=float4(i.pos,1);
    v.normal=i.normal;
    v.uv=i.uv;
    v.tint=i.tint;
    v.id=i.id;
    return v;
}

float4 surface(V v) {
    return diffuse.SampleLevel(float3(v.uv,float(v.id.x)),0.0);
}
[shader("fragment")]
void occluder(V v) {
    if ((v.id.w & 4u)!=0 && surface(v).a*v.tint.a < v.tint.r) discard;
}

float opacity(V v,float a) {
    // The test supplies a controlled reflected glare, including clear
    // glass with a visible reflection. Never drop it on diffuse alone.
    return blendAlpha(a,v.tint.a,(v.id.w & 1u)!=0 ? .375 : 0.0,
                      (v.id.w & 2u)!=0 ? 1.0 : 0.0);
}

[shader("fragment")]
float4 total(V v) : SV_Target {
    return float4(0,0,0,opacity(v,surface(v).a));
}

// For this transmittance attachment a zero source would multiply by one.
// The pass has neither depth writes nor stencil side effects.
[shader("fragment")]
[earlydepthstencil]
float4 coveredTotal(V v) : SV_Target {
    float a=opacity(v,surface(v).a);
    if (a==0.0) discard;
    return float4(0,0,0,a);
}

[shader("fragment")]
uint depth8(V v,uint primitive : SV_PrimitiveID) : SV_Coverage {
    return coverage8(masks,opacity(v,surface(v).a),uint2(v.p.xy),v.id.yz,primitive);
}

[shader("fragment")]
uint coveredDepth(V v,uint primitive : SV_PrimitiveID) : SV_Coverage {
    float a=opacity(v,surface(v).a);
    if (a==0.0) return 0;
    return coverage8(masks,a,uint2(v.p.xy),v.id.yz,primitive);
}

// Controlled single directional map. Eight disc rays, four depth
// intervals per ray, with four blockers under each gather. This is a
// workload for testing which fragments require a visibility query.
// It does not approximate the viewer's full cascade fit or projector.
float visibility(float3 p) {
    float2 uv=p.xy/512.0;
    float phase=frac(dot(p.xy,float2(.06711056,.00583715)))*6.2831853;
    float sum=0;
    for (int k=0;k<8;++k) {
        float angle=phase+float(k)*2.39996323;
        float2 delta=float2(cos(angle),sin(angle))*(sqrt(float(k)+.5)/1024.0);
        float blocked=0;
        for (int j=0;j<4;++j) {
            float4 z=sunMap.GatherRed(uv+float(j+1)*delta);
            float4 hit=select(z < p.z-.004*float(j),float4(1),float4(0));
            blocked=max(blocked,dot(hit,float4(.25)));
        }
        sum+=1-blocked;
    }
    return sum*.125;
}

// Ordinary additive RGB*alpha and alpha, no depth writes. No change to
// depth restoration, custom blends, glow or stochastic depth coverage.
float4 light<let mode : int>(V v) {
    float4 texel=surface(v);
    float a=opacity(v,texel.a);
    bool gloss=(v.id.w & 1u)!=0;
    bool fullbright=(v.id.w & 2u)!=0;
    float nl=dot(v.normal,float3(.48,.64,.6));
    float diffuseTerm=saturate(nl);
    // Keep a nonzero back-face highlight for the glossy negative control.
    float spec=gloss ? (.035+diffuseTerm*.2) : 0.0;
    float3 base=texel.rgb*v.tint.rgb;
    if (mode==4 && a==0.0) discard;
    if (mode>=1 && a==0.0) return float4(0);
    float vis=1.0;
    if (mode==0 || (!fullbright && (nl>0 || (gloss && mode!=3))))
        vis=visibility(v.p.xyz);
    float3 lit=base*(.125+diffuseTerm*vis)+spec*vis;
    return float4(fullbright ? base : lit,a);
}
[shader("fragment")]
float4 reference(V v) : SV_Target { return light<0>(v); }
[shader("fragment")]
float4 gated(V v) : SV_Target { return light<1>(v); }
[shader("fragment")]
[earlydepthstencil]
float4 early(V v) : SV_Target { return light<1>(v); }
[shader("fragment")]
[earlydepthstencil]
float4 coveredLight(V v) : SV_Target { return light<4>(v); }
[shader("fragment")]
float4 brokenGloss(V v) : SV_Target { return light<3>(v); }
