// SPDX-License-Identifier: GPL-3.0-or-later
// Agent space rebased to the current frame origin before upload. The
// face order agrees with LLProjectorShadows::cube_face_basis.
import static_vsm;
import coverage;

struct Settings {
    float4 light;       // centre relative to frame origin, range
    float4 plane;       // relative receiver Z, near, unused
    float4 offsets[8];  // hardware sample positions relative to texel centres
};
[[vk::binding(0,0)]] ConstantBuffer<Settings> settings;
[[vk::binding(11,0)]] Sampler2D<float4> image;
[[vk::binding(12,0)]] Sampler2DMSArray<float2> samples;
[[vk::binding(13,0)]] Sampler2DArray<float4> avatarMap;

struct Vertex {
    float4 clip : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
    sample float3 uvHeight : TEXCOORD0;
    nointerpolation float3 material : TEXCOORD1;
};

float3 project(float3 p, uint face) {
    switch (face) {
        case 0: return float3(p.x,p.y,-p.z);
        case 1: return float3(p.z,p.y,p.x);
        case 2: return float3(-p.z,p.y,-p.x);
        case 3: return float3(p.x,p.z,p.y);
        case 4: return float3(p.x,-p.z,-p.y);
        default: return float3(-p.x,p.y,p.z);
    }
}

[shader("vertex")]
Vertex viewerCast(float3 p : POSITION, float2 uv : TEXCOORD0, float3 material : TEXCOORD1,
                  uint layer : TEXCOORD2) {
    Vertex v;
    float3 f = project(p-settings.light.xyz,layer);
    float n=settings.plane.y, farZ=settings.light.w;
    float z = (f.z-n)*farZ/(farZ-n);
    // Viewer GL uses -1..1 clip depth. No glClipControl change in a viewer pass.
    v.clip = float4(f.xy*(512.0/rootPitch),2*z-f.z,f.z);
    v.layer = layer;
    v.uvHeight = float3(uv,p.z-settings.plane.x);
    v.material = material;
    return v;
}

[shader("fragment")]
float2 viewerOpacity(Vertex v) : SV_Target {
    if (v.uvHeight.z<=0) discard;
    uint m=uint(v.material.x);
    // Maximum coverage on repeated cards avoids double darkening from
    // flipped duplicates. The second channel survives even under a solid.
    if (m==3) return float2(0,1);
    if (m==0) return float2(1,0);
    float a = saturate(v.material.y*image.SampleLevel(v.uvHeight.xy,0).w);
    if (m==2) a = a>=v.material.z ? 1 : 0;
    return float2(a,0);
}

struct Fragment {
    float4 clip : SV_Position;
    nointerpolation uint index : TEXCOORD0;
};

[shader("fragment")]
float4 viewerResolve(Fragment f) : SV_Target {
    float height = settings.light.z-settings.plane.x;
    float3 sums=0;
    int2 pixel=int2(f.clip.xy);
    for (int i=0;i<8;i++) {
        float2 t = (float2(pixel)+.5+settings.offsets[i].xy-rootPitch*.5)/256;
        float z = f.index==0 ? -1 : f.index==1 ? t.x : f.index==2 ? -t.x :
                  f.index==3 ? t.y : f.index==4 ? -t.y : 1;
        if (-z*settings.light.w>height && -z*settings.plane.y<height) {
            float2 hit = samples.Load(int3(pixel,f.index),i);
            sums += float3(hit.x,1,hit.y);
        }
    }
    return float4(sums*(1.0/8.0),0);
}

// A separable positive cubic reconstructed by four hardware bilinear reads.
// The generator links this same body into the existing fragment program.
float viewerCoverage(float2 xy,uint layer) {
    float3 x=pairTaps(xy.x), y=pairTaps(xy.y);
    float4 a=avatarMap.SampleLevel(float3(x.x,y.x,layer),0);
    float4 b=avatarMap.SampleLevel(float3(x.y,y.x,layer),0);
    float4 c=avatarMap.SampleLevel(float3(x.x,y.y,layer),0);
    float4 d=avatarMap.SampleLevel(float3(x.y,y.y,layer),0);
    float4 s=lerp(lerp(a,b,x.z),lerp(c,d,x.z),y.z);
    if (s.z>0 || s.y<=0) return -1;
    return 1-gentleOnset(saturate(s.x/s.y));
}

[shader("fragment")]
float viewerLookup(float4 clip: SV_Position, nointerpolation uint layer : TEXCOORD0) : SV_Target {
    return viewerCoverage(clip.xy-.5,layer);
}
