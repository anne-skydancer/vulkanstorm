// SPDX-License-Identifier: GPL-3.0-or-later
// Posed agent-space surfaces. A light uses the same coordinate system as
// its static face, with 16 texels of overscan on all four sides.
// Keep the cubic reconstruction's midpoint and soften the first eighth.
float gentleOnset(float shadow) {
    float t = saturate(shadow*8);
    return shadow*t*(2-t);
}

struct Settings {
    float4 originNear;
    float4 rightScale;
    float4 upScale;
    float4 frontFar;
};
[[vk::binding(0,0)]] ConstantBuffer<Settings> settings;
[[vk::binding(12,0)]] Sampler2DMSArray<float> hits;
[[vk::binding(23,0)]] Sampler2DArray<uint> proxyMap;

[shader("vertex")]
float4 proxyCast(float3 p : POSITION) : SV_Position {
    float3 v = p - settings.originNear.xyz;
    float d = dot(v,settings.frontFar.xyz);
    float n=settings.originNear.w, f=settings.frontFar.w;
    float2 xy=float2(dot(v,settings.rightScale.xyz)*settings.rightScale.w,
                     dot(v,settings.upScale.xyz)*settings.upScale.w);
    return float4(xy, 2*(d-n)*f/(f-n)-d, d);
}

[shader("fragment")]
void proxyDepth() {}

[shader("vertex")]
float4 proxyScreen(uint id : SV_VertexID) : SV_Position {
    return float4(id==1 ? 3 : -1, id==2 ? 3 : -1, 0, 1);
}

// Keep two weighted distances. At a silhouette a small foreground arm
// and the torso behind it must not become one floating occluder.
[shader("fragment")]
uint proxyResolve(float4 clip : SV_Position) : SV_Target {
    float n=settings.originNear.w, f=settings.frontFar.w;
    float depths[8];
    float lo=1, hi=0;
    for (int i=0;i<8;i++) {
        float z=hits.Load(int3(int2(clip.xy),0),i);
        float d=z<1 ? n/(f-z*(f-n)) : 1;
        depths[i]=d;
        lo=min(lo,d);
        hi=max(hi,d<1 ? d : 0);
    }
    if (lo>=1) return 0;
    float mid=.5*(lo+hi);
    float2 sums=0;
    uint2 votes=0;
    for (int j=0;j<8;j++) {
        float d=depths[j];
        if (d>=1) continue;
        bool first=d<=mid;
        sums += first ? float2(d,0) : float2(0,d);
        votes += first ? uint2(1,0) : uint2(0,1);
    }
    uint2 code=uint2(round(saturate(sums/float2(max(votes,uint2(1))))*4095.0));
    return code.x | (code.y<<12) | (votes.x<<24) | (votes.y<<28);
}

float4 proxyWeights(float t) {
    float s=1-t;
    return float4(s*s*s,4-6*t*t+3*t*t*t,4-6*s*s+3*s*s*s,t*t*t)/6;
}

// GLSL gather components are NW, NE, SE, SW. Compare before filtering.
float proxyQuad(uint4 taps, float2 wx, float2 wy, float axial, float farZ) {
    uint4 p=taps.wzxy;
    float4 a=float4(p & 4095u)*(farZ/4095.0);
    float4 b=float4((p>>12) & 4095u)*(farZ/4095.0);
    float4 ca=float4((p>>24) & 15u);
    float4 cb=float4(p>>28);
    float bias=max(.012,farZ/4095.0);
    float4 occlusion=ca*smoothstep(bias,bias+.035,axial-a)+
                     cb*smoothstep(bias,bias+.035,axial-b);
    return dot(occlusion,wx.xyxy*wy.xxyy)*.125;
}

float proxyVisibility(float2 pixel, int face, float axial, float farZ) {
    float2 base=floor(pixel);
    float4 x=proxyWeights(pixel.x-base.x), y=proxyWeights(pixel.y-base.y);
    float a=proxyQuad(proxyMap.GatherRed(float3(base/544.0,face)),x.xy,y.xy,axial,farZ);
    float b=proxyQuad(proxyMap.GatherRed(float3((base+float2(2,0))/544.0,face)),x.zw,y.xy,axial,farZ);
    float c=proxyQuad(proxyMap.GatherRed(float3((base+float2(0,2))/544.0,face)),x.xy,y.zw,axial,farZ);
    float d=proxyQuad(proxyMap.GatherRed(float3((base+2)/544.0,face)),x.zw,y.zw,axial,farZ);
    return 1-gentleOnset(saturate(a+b+c+d));
}

[shader("fragment")]
float proxyCheck(float4 input : TEXCOORD0) : SV_Target {
    return proxyVisibility(input.xy,int(input.z),input.w,10);
}

// A shadow texel at grazing incidence can be far in front of the centre
// receiver even on a bare wall. Preserve the actual plane on the lit side.
// Suppress unstable estimates within about 2.6 degrees of a tangent.
public float2 solidSlope(float2 raw, float cosine)
{
    return raw * smoothstep(0.0, 0.045, cosine);
}

// At most a disc radius plus the diagonal of one bilinear quad. Bound
// geometric extrapolation near a silhouette. This is a cap on per-tap
// plane correction, never a constant offset from the whole receiver.
public float solidLimit(float2 slope, float radius, float width, float zTex, float original)
{
    float rise = min(length(slope) / width, 24.0 * zTex);
    return max(original, rise * (radius + 1.414214));
}

[shader("fragment")]
float4 checkPlane(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : SV_Target
{
    float2 g = solidSlope(a.xy, a.z);
    return float4(g, solidLimit(g, a.w, b.x, b.y, b.z), 1.0);
}
