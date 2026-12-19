// SPDX-License-Identifier: GPL-3.0-or-later
// M4 mixed opaque, masked and ordered forward surfaces. Positions are
// relative to the snapshot anchor. This adapter has a two-joint palette.
import material_response;
import pbr_response;
import local_response;
import cubic_filter;

struct Face { float4 apex, right, up, front; };
struct Beam {
    Face faces[6];
    float4 centreRadius, rgbFalloff, cone; // tan X/Y, projector, ambiance
};
struct View {
    float4 eyeSign;  // +1 looks down -Z, -1 down +Z
    float4 sizeScale;
    float4 depth;    // clip coefficients, allow fixed and moving shadows
    float4 joints[6];
    Beam lamps[2];
};
struct Surface {
    float4 tint, gloss, emissiveRoughness, properties; // metal, cutoff, legacy environment / has emission map, brightness
    float4 flags; // program, family, draw ID, glare
};
[[vk::binding(7,0)]] ConstantBuffer<View> view;
[[vk::binding(13,0)]] ConstantBuffer<Surface> surface;
[[vk::binding(14,0)]] ConstantBuffer<Face> faceView;
[[vk::binding(0,0)]] Sampler2D<float4> baseMap;
[[vk::binding(1,0)]] Sampler2D<float4> packedMap;
[[vk::binding(2,0)]] Sampler2D<float4> normalMap;
[[vk::binding(3,0)]] Sampler2D<float4> emissionMap;
[[vk::binding(4,0)]] Sampler2DArray<float> fixedA;
[[vk::binding(5,0)]] Sampler2DArray<float> fixedB;
[[vk::binding(6,0)]] Sampler2D<float4> highlight;
[[vk::binding(8,0)]] Sampler2D<float4> slide;
[[vk::binding(9,0)]] Sampler2DArray<uint> movingA;
[[vk::binding(10,0)]] Sampler2DArray<uint> movingB;
[[vk::binding(11,0)]] Sampler2D<float> depthMap;
[[vk::binding(12,0)]] Sampler2D<float4> geometryMap;

struct Vertex {
    float4 position : POSITION;
    float4 normal : NORMAL;
    float4 uv : TEXCOORD0;
    float4 tint : COLOR;
    float4 tangent : TANGENT;
};
struct Raster {
    float4 clip : SV_Position;
    float3 pos : TEXCOORD0;
    float3 n : NORMAL;
    float3 tangent : TANGENT;
    nointerpolation float hand : TEXCOORD2;
    float2 uv : TEXCOORD1;
    float4 tint : COLOR;
};
float3 pose(float4 p, int j) {
    return float3(dot(p,view.joints[j]),dot(p,view.joints[j+1]),dot(p,view.joints[j+2]));
}
float3 skin(float3 p,float w,float t) {
    float4 v=float4(p,w);
    return lerp(pose(v,0),pose(v,3),t);
}

[shader("vertex")]
Raster mixedVertex(Vertex v) {
    Raster r;
    bool rigged=(uint(surface.flags.x)&16)!=0;
    r.pos=rigged?skin(v.position.xyz,1,v.position.w):v.position.xyz;
    r.n=rigged?normalize(skin(v.normal.xyz,0,v.position.w)):v.normal.xyz;
    r.tangent=rigged?normalize(skin(v.tangent.xyz,0,v.position.w)):v.tangent.xyz;
    r.hand=v.tangent.w;
    r.uv=v.uv.xy;
    r.tint=v.tint*surface.tint;
    float3 eye=r.pos-view.eyeSign.xyz;
    eye.xz*=view.eyeSign.w;
    r.clip=float4(eye.xy*view.sizeScale.zw,eye.z*view.depth.x+view.depth.y,-eye.z);
    return r;
}

struct Caster { float4 clip : SV_Position; float2 uv : TEXCOORD0; float alpha : COLOR; };
[shader("vertex")]
Caster fixedVertex(Vertex v) {
    float3 p=v.position.xyz-faceView.apex.xyz;
    float z=dot(p,faceView.front.xyz), n=faceView.apex.w, f=faceView.front.w;
    Caster o;
    o.clip=float4(dot(p,faceView.right.xyz)*faceView.right.w,dot(p,faceView.up.xyz)*faceView.up.w,
                  2*(z-n)*f/(f-n)-z,z);
    o.uv=v.uv.xy;
    o.alpha=v.tint.a*surface.tint.a;
    return o;
}
bool rejectMask(float a,float opacity) {
    if ((uint(surface.flags.x)&3)!=2) return false;
    return surface.flags.y==3 ? pbrReject(a,opacity,surface.properties.y,false) :
                               a<surface.properties.y-1.0/512.0;
}
[shader("fragment")]
void fixedMask(Caster i) {
    if (rejectMask(baseMap.Sample(i.uv).a,i.alpha)) discard;
}

struct Sampled {
    float4 base, spec, frame;
    float3 normal, emission;
    float opacity;
};
Sampled sampleSurface(Raster r,bool front) {
    uint key=uint(surface.flags.x);
    float4 base=baseMap.Sample(r.uv);
    float4 bump=(key&8)!=0?normalMap.Sample(r.uv):float4(.5,.5,1,1);
    float4 spec=(key&4)!=0?packedMap.Sample(r.uv):float4(1);
    float3 em=surface.flags.y==3 && surface.properties.z>0 ? emissionMap.Sample(r.uv).rgb : float3(1);
    if (rejectMask(base.a,r.tint.a)) discard;
    Sampled s;
    if (surface.flags.y==3) {
        PbrResponse m=resolvePbr(base,r.tint,spec.rgb,bump.xyz,em,surface.emissiveRoughness.xyz,
            surface.emissiveRoughness.w,surface.properties.x,r.n,r.tangent,r.hand,front);
        s.base=float4(m.base.rgb,0);
        s.spec=float4(m.orm,0);
        s.frame=pbrFrame(m.normal);
        s.normal=m.normal;
        s.emission=m.emissive;
        s.opacity=m.base.a;
    } else {
        // Keep the encoded inputs expected by the legacy lighting module.
        MaterialResponse m=resolveSurface((key&3)==1?0:key&3,base,r.tint,surface.gloss,spec,bump,
            r.n,r.tangent,r.hand,surface.properties.z,surface.properties.w,0);
        s.base=m.diffuse;
        s.spec=m.specular;
        s.frame=m.frame;
        float3 mapped=bump.xyz*2-1;
        s.normal=normalize(mapped.x*r.tangent+mapped.y*r.hand*cross(r.n,r.tangent)+mapped.z*r.n);
        if (s.normal.z<=-1) s.frame.xy=float2(1,.5);
        s.emission=linearize(m.diffuse.rgb)*m.diffuse.a;
        s.opacity=blendAlpha(base.a,r.tint.a,surface.flags.w,surface.properties.w);
    }
    return s;
}

struct GBuffer {
    float4 base : SV_Target0;
    float4 spec : SV_Target1;
    float4 frame : SV_Target2;
    float4 emission : SV_Target3;
    float4 geometric : SV_Target4;
};
float3 planeNormal(float3 p) {
    float3 g=cross(ddx(p),ddy(p));
    return dot(g,g)>1e-14?normalize(g):float3(0);
}
[shader("fragment")]
GBuffer mixedGeometry(Raster r,bool front:SV_IsFrontFace) {
    float3 g=planeNormal(r.pos);
    Sampled s=sampleSurface(r,front);
    return {s.base,s.spec,s.frame,float4(s.emission,surface.flags.z),float4(g,0)};
}

// All four reads use the same guarded pixel convention as the existing
// receiver. Compare the two coverage depths before cubic reconstruction.
float movingVisibility(Sampler2DArray<uint> tex,float2 pixel,int face,float z,float farZ) {
    float2 b=floor(pixel);
    float4 x=proxyWeights(pixel.x-b.x), y=proxyWeights(pixel.y-b.y);
    float a=proxyQuad(tex.GatherRed(float3(b/544.0,face)),x.xy,y.xy,z,farZ);
    float c=proxyQuad(tex.GatherRed(float3((b+float2(2,0))/544.0,face)),x.zw,y.xy,z,farZ);
    float d=proxyQuad(tex.GatherRed(float3((b+float2(0,2))/544.0,face)),x.xy,y.zw,z,farZ);
    float e=proxyQuad(tex.GatherRed(float3((b+2)/544.0,face)),x.zw,y.zw,z,farZ);
    return 1-gentleOnset(saturate(a+c+d+e));
}

// Intersect the receiver plane at each of the four adjacent texel centres.
// This keeps a flat floor from occluding itself at a grazing angle.
float fixedVisibility(Sampler2DArray<float> tex,float2 pixel,int face, Face f,
                      float3 delta,float3 geometric,float z) {
    float2 b=floor(pixel);
    float4 taps=tex.GatherRed(float3((b+1)/544.0,face)).wzxy;
    float2 t=pixel-b;
    float4 wx=float4(1-t.x,t.x,1-t.x,t.x);
    float4 wy=float4(1-t.y,1-t.y,t.y,t.y);
    float4 u=(b.x+float4(0,1,0,1)-271.5)/(272*f.right.w);
    float4 v=(b.y+float4(0,0,1,1)-271.5)/(272*f.up.w);
    float4 denominator=dot(f.front.xyz,geometric)+u*dot(f.right.xyz,geometric)+v*dot(f.up.xyz,geometric);
    float4 plane=dot(delta,geometric)/select(abs(denominator)>.001,denominator,float4(1));
    float4 compare=select(abs(denominator)>.001,clamp(plane,.9*z,1.1*z),float4(z))-.004;
    float4 depth=f.front.w*(1-f.apex.w/max(compare,f.apex.w))/(f.front.w-f.apex.w);
    return dot(select(taps<depth,float4(0),float4(1)),wx*wy);
}

float3 decode(float2 p) {
    float2 q=p*4-2;
    float s=dot(q,q);
    return float3(q*sqrt(saturate(1-s/4)),1-s/2);
}
float3 illuminateAt<let colourOnly : bool = false>(
                    Beam light, Sampler2DArray<float> solid, Sampler2DArray<uint> moving,
                    float3 p,float3 geometric,Sampled s,out float2 visibility,int2 layerBase) {
    bool spot=light.cone.z>0;
    Face f=light.faces[0];
    float3 d=p-f.apex.xyz;
    float3 q=float3(dot(d,f.right.xyz),dot(d,f.up.xyz),dot(d,f.front.xyz));
    float3 aq=abs(q);
    // The slide is a single rectangle in the front plane. Only its
    // shadow storage switches to square faces for a wide projector.
    // Resolve a rounded 1.05 using the actual zoom packed by rows():
    // the CPU chooses its layout in double precision before packing.
    float z=q.z;
    float extent=max(light.cone.x,light.cone.y);
    bool wide=spot && (extent>1.05 ||
        (extent==1.05 && f.right.w==512.0/544.0 && f.up.w==512.0/544.0));
    visibility=1;
    // Reject before indexing. An admitted ray can only be dominated
    // by a lateral axis if that axis has tangent > 1 and both faces.
    if (wide && (z<=f.apex.w || any(abs(q.xy)>z*light.cone.xy))) return 0;
    // Glass consumes only colour. It can skip both shadow maps when
    // this light contributes zero. The other routes also publish
    // visibility outside the attenuation sphere, so keep their gathers.
    // The photometric centre and the projection apex may differ.
    float distance=length(p-light.centreRadius.xyz)/light.centreRadius.w;
    bool outside=distance>=1 || dot(d,d)<1.e-10;
    if (colourOnly && outside) return 0;
    int face=0;
    if (!spot || wide) {
        if (aq.z>=max(aq.x,aq.y)) face=q.z<0?5:0;
        else if (aq.x>=aq.y) face=q.x>0?1:2;
        else face=q.y>0?3:4;
        f=light.faces[face];
    }
    float axial=dot(d,f.front.xyz);
    float2 projected=float2(dot(d,f.right.xyz)*f.right.w,dot(d,f.up.xyz)*f.up.w)/max(axial,.0001);
    // The dominant cube axis proves coverage at ties. A second rounded
    // aperture comparison can otherwise open a bright seam at 45 degrees.
    float2 pixel=271.5+272*clamp(projected,-512.0/544.0,512.0/544.0);
    if (axial>f.apex.w && axial<f.front.w && (!spot || all(abs(q.xy)<=z*light.cone.xy))) {
        if (view.depth.z>0) visibility.x=fixedVisibility(solid,pixel,layerBase.x+face,f,d,geometric,axial);
        if (view.depth.w>0) visibility.y=movingVisibility(moving,pixel,layerBase.y+face,axial,f.front.w);
    }
    if (!colourOnly && outside) return 0;
    float3 L=normalize(-d), V=normalize(view.eyeSign.xyz-p), h=L+V;
    float3 H=h*rsqrt(max(dot(h,h),1.e-10));
    float3 n=s.normal;
    float nl=dot(n,L), nv=dot(n,V), nh=saturate(dot(n,H)), vh=saturate(dot(V,H));
    float a=saturate((1-distance)/(1+light.rgbFalloff.a));
    float att=2*a*a;
    float3 energy=light.rgbFalloff.rgb*(att*visibility.x*visibility.y), bounce=0;
    if (spot) {
        if (z<=f.apex.w) return 0;
        float2 uv=.5+.5*q.xy/(z*light.cone.xy);
        float4 texel=slide.SampleLevel(uv,0);
        float3 tint=linearize(texel.rgb)*texel.a;
        float2 edge=min(uv,1-uv);
        float weight=saturate(4*min(edge.x,edge.y));
        energy*=tint*weight*weight;
        float2 offset=uv*2-1;
        float radial=saturate(1-dot(offset,offset));
        float cosNL=saturate(nl);
        float wrap=2+.5*cosNL*(1+cosNL);
        bounce=light.rgbFalloff.rgb*tint*radial*radial*saturate(att*light.cone.w*wrap);
    }
    Lighting l={energy,bounce,nl,nv,nh,vh,spot};
    if (s.frame.a>.5) {
        Pbr m={s.base.rgb,s.spec};
        return applyLight(m,l);
    }
    float lobe=s.spec.a>0?highlight.SampleLevel(float2(nh,s.spec.a),0).r:0;
    Legacy m={s.base.rgb,s.spec.rgb,lobe};
    return applyLight(m,l);
}

float3 illuminate<let colourOnly : bool = false>(
                  Beam light, Sampler2DArray<float> solid, Sampler2DArray<uint> moving,
                  float3 p,float3 geometric,Sampled s,out float2 visibility) {
    return illuminateAt<colourOnly>(light,solid,moving,p,geometric,s,visibility,int2(0,0));
}

struct Lit {
    float4 colour : SV_Target0;
    float4 coverage : SV_Target1;
    float4 first : SV_Target2;
    float4 second : SV_Target3;
};
Lit shade<let colourOnly : bool>(float3 p,Sampled s,float3 geometric) {
    if (dot(geometric,geometric)==0) geometric=s.normal;
    Lit o;
    float2 a,b;
    float3 x=illuminate<colourOnly>(view.lamps[0],fixedA,movingA,p,geometric,s,a);
    float3 y=illuminate<colourOnly>(view.lamps[1],fixedB,movingB,p,geometric,s,b);
    float3 ambient=s.frame.a>.5?s.base.rgb*s.spec.r:linearize(s.base.rgb);
    o.colour=float4(.075*ambient+s.emission+x+y,1);
    o.coverage=float4(a,b);
    o.first=float4(x,1);
    o.second=float4(y,1);
    return o;
}
[shader("vertex")]
float4 screenVertex(uint i:SV_VertexID):SV_Position {
    return float4(i==1?3:-1,i==2?3:-1,0,1);
}
[shader("fragment")]
Lit mixedLighting(float4 clip:SV_Position) {
    int3 coord=int3(int2(clip.xy),0);
    float z=depthMap.Load(coord);
    float2 ndc=2*clip.xy/view.sizeScale.xy-1;
    float axial=view.depth.y/(2*z-1+view.depth.x);
    float3 p=float3(ndc*axial/view.sizeScale.zw,-axial);
    p.xz*=view.eyeSign.w;
    Sampled s;
    s.base=baseMap.Load(coord);
    s.spec=packedMap.Load(coord);
    s.frame=normalMap.Load(coord);
    s.normal=decode(s.frame.xy);
    s.emission=emissionMap.Load(coord).xyz;
    s.opacity=1;
    Lit result=shade<false>(p+view.eyeSign.xyz,s,geometryMap.Load(coord).xyz);
    if (z>=1) discard;
    return result;
}
[shader("fragment")]
float4 mixedBlend(Raster r,bool front:SV_IsFrontFace):SV_Target {
    float3 g=planeNormal(r.pos);
    Sampled s=sampleSurface(r,front);
    Lit o=shade<true>(r.pos,s,g);
    return float4(o.colour.rgb*s.opacity,s.opacity);
}

// Each packet uses one slide binding and up to eight shadowed lamps.
// The physical fixed slot is independent of the transient moving index.
struct BankLamp { Beam light; uint4 route; };
struct Packet { uint4 control; BankLamp entries[8]; };
[[vk::binding(15,0)]] ConstantBuffer<Packet> packet;
struct Pair { float4 hdr:SV_Target0; float4 sums:SV_Target1; };
Pair packetShade<let colourOnly : bool>(float3 p,Sampled s,float3 geometric) {
    if (dot(geometric,geometric)==0) geometric=s.normal;
    float3 colour=0;
    if (packet.control.y!=0) {
        float3 ambient=s.frame.a>.5?s.base.rgb*s.spec.r:linearize(s.base.rgb);
        colour=.075*ambient+s.emission;
    }
    float4 sums=0;
    for (uint j=0;j<packet.control.x;++j) {
        BankLamp entry=packet.entries[j];
        float2 visibility;
        colour+=illuminateAt<colourOnly>(entry.light,fixedA,movingA,p,geometric,s,visibility,
                             int2(entry.route.xy)*6);
        // Check the directional sums separately for bulbs and projectors.
        float2 occlusion=1-visibility;
        sums+=entry.light.cone.z>0 ? float4(0,0,occlusion) : float4(occlusion,0,0);
    }
    return {float4(colour,1),sums};
}
[shader("fragment")]
Pair packetLight(float4 clip:SV_Position) {
    int3 coord=int3(int2(clip.xy),0);
    float z=depthMap.Load(coord);
    if (z>=1) return {float4(0),float4(0)};
    float2 ndc=2*clip.xy/view.sizeScale.xy-1;
    float axial=view.depth.y/(2*z-1+view.depth.x);
    float3 p=float3(ndc*axial/view.sizeScale.zw,-axial);
    p.xz*=view.eyeSign.w;
    Sampled s;
    s.base=baseMap.Load(coord);
    s.spec=packedMap.Load(coord);
    s.frame=normalMap.Load(coord);
    s.normal=decode(s.frame.xy);
    s.emission=emissionMap.Load(coord).xyz;
    s.opacity=1;
    return packetShade<false>(p+view.eyeSign.xyz,s,geometryMap.Load(coord).xyz);
}
[shader("fragment")]
float4 packetGlass(Raster r,bool front:SV_IsFrontFace):SV_Target {
    float3 g=planeNormal(r.pos);
    Sampled s=sampleSurface(r,front);
    Pair o=packetShade<true>(r.pos,s,g);
    return float4(o.hdr.rgb*s.opacity,s.opacity);
}
[shader("fragment")]
Pair packetAdd(float4 clip:SV_Position) {
    int3 texel=int3(int2(clip.xy),0);
    float4 lit=baseMap.Load(texel);
    // Coverage and emission enter exactly once. Over is linear in
    // premultiplied colours for a fixed glass order and fixed opacity.
    return {float4(lit.rgb,packet.control.y!=0?lit.a:0),packedMap.Load(texel)};
}
