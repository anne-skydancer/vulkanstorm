// SPDX-License-Identifier: GPL-3.0-or-later
// Independent local-light response. The inputs describe a deferred
// G-buffer in GL eye space. All products here are linear radiance.
import local_response;

[[vk::binding(0,0)]] Sampler2D<float4> baseMap;
[[vk::binding(1,0)]] Sampler2D<float4> surfaceMap;
[[vk::binding(2,0)]] Sampler2D<float4> frameMap;
[[vk::binding(3,0)]] Sampler2D<float4> zMap;
[[vk::binding(4,0)]] Sampler2D<float4> highlight;
[[vk::binding(5,0)]] Sampler2D<float4> slide;
[[vk::binding(6,0)]] Sampler2D<float4> visibility;

struct Parameters {
    float4 inverseProjection[4];
    float4 projector[4];
    float4 lamps[16];      // eye xyz, radius
    float4 sources[16];    // linear RGB, falloff
    float4 origin;
    float4 axis;
    float4 nearPoint;
    float4 shadow;         // channel, fade, range, ambiance
    float4 view;           // classic, width, height, far z
    float4 mode;           // point/spot/batched/fullscreen spot, active count
};
[[vk::binding(7,0)]] ConstantBuffer<Parameters> pass;

[shader("vertex")]
float4 fullscreen(uint i : SV_VertexID) : SV_Position {
    return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1);
}

float3 project(float4 rows[4], float4 v) {
    return float3(dot(rows[0],v), dot(rows[1],v), dot(rows[2],v)) / dot(rows[3],v);
}

float3 shade(float3 p, float3 n, float3 base, float4 surface, bool pbr,
             int i, bool batch, bool spot, int3 xy) {
    float3 delta = pass.lamps[i].xyz-p;
    float fraction = length(delta)/pass.lamps[i].w;
    if (fraction>=1) {
        if (!batch) discard;
        return 0;
    }
    // The volume controls attenuation. A projector's optical centre can
    // be offset from the volume and determines the incident direction.
    float3 incident=spot ? pass.origin.xyz-p : delta;
    float3 L=dot(incident,incident)>0 ? normalize(incident) : float3(0);
    float3 V=normalize(-p);
    float3 H=dot(V+L,V+L)>0 ? normalize(V+L) : float3(0);
    float nl=dot(n,L), nv=dot(n,V), nh=saturate(dot(n,H)), vh=saturate(dot(V,H));
    float t=saturate((1-fraction)/(1+pass.sources[i].a));
    float attenuation=2*t*t;
    float3 energy=attenuation*pass.sources[i].rgb;
    float3 bounce=0;
    if (spot) {
        float4 eye=float4(p,1);
        if (dot(pass.projector[2],eye)<0) discard;
        if (dot(pass.projector[3],eye)==0) return 0;
        float3 beam=project(pass.projector,eye);
        if (beam.z<=0 && !pbr) return 0;
        float4 texel=slide.SampleLevel(beam.xy,0);
        float3 tint=linearize(texel.rgb)*texel.a;
        float2 edge=min(beam.xy,1-beam.xy);
        float weight=saturate(4*min(edge.x,edge.y));
        int slot=int(pass.shadow.x);
        float shadow=slot<0 ? 1 : saturate(visibility.Load(xy)[slot+2]+pass.shadow.y);
        energy*=tint*weight*weight*shadow;

        // The soft radial ambiance is independent of the shadow channels.
        float2 offset=2*beam.xy-1;
        float radial=saturate(1-dot(offset,offset));
        float cosine=saturate(nl);
        float wrap=2+0.5*cosine*(1+cosine);
        float indirect=saturate(attenuation*pass.shadow.w*wrap);
        bounce=pass.sources[i].rgb*tint*(radial*radial*indirect);
    }
    Lighting light={energy,bounce,nl,nv,nh,vh,spot};
    if (pbr) {
        Pbr model={base,surface};
        return applyLight(model,light);
    }
    if (batch && nl<=0) return 0;
    // For a nearest-filtered legacy table, evaluate N.H as a scalar
    // projection to avoid rounding three normalized components.
    float3 sumDir=L+V;
    float tableX=saturate(dot(n,sumDir)/max(length(sumDir),1e-10));
    float lobe=surface.a>0 ? highlight.SampleLevel(float2(tableX,surface.a),0).r : 0;
    Legacy model={base,surface.rgb,lobe};
    float3 sum=applyLight(model,light);
    if (!batch && !spot && !any(sum>0)) discard;
    return sum;
}

[shader("fragment")]
float4 deferred(float4 position : SV_Position) : SV_Target {
    int3 xy=int3(int2(position.xy),0);
    // Use the pixel centre directly. Interpolating a second copy of the
    // coordinates shifts steep highlights and projector filter weights.
    float2 uv=position.xy/pass.view.yz;
    float2 ndc=uv*2-1;
    float3 p=project(pass.inverseProjection,float4(ndc,zMap.Load(xy).r*2-1,1));
    float4 encoded=frameMap.Load(xy);
    float2 q=encoded.xy*4-2;
    float d=dot(q,q);
    float3 n=float3(q*sqrt(saturate(1-d/4)),1-d/2);
    bool pbr=abs(encoded.a-0.67)<0.1;
    float3 base=baseMap.Load(xy).rgb;
    float4 surface=surfaceMap.Load(xy);
    int mode=int(pass.mode.x);
    bool batch=mode==2, spot=(mode & 1)!=0;
    if (batch && p.z<pass.view.w) discard;
    float3 result=shade(p,n,base,surface,pbr,0,batch,spot,xy);
    if (batch) {
        for (int i=1; i<int(pass.mode.y); ++i)
            result+=shade(p,n,base,surface,pbr,i,true,false,xy);
    }
    return float4(result*(pass.view.x==1 ? 0.9 : 1),0);
}
