// SPDX-License-Identifier: GPL-3.0-or-later
// M3 control. Camera-relative metres, +Y up, -Z forward. Conventional
// OpenGL depth for the two pinned deferred light subjects.
struct Frame {
    float4 camera[4];
    float4 sun[4];
    float4 joints[6]; // two posed affine transforms, rows
    float4 view;      // extent, inverse projection scale
    float4 projection; // inverse depth coefficients, exposure, selected part
    float4 water;     // height, cutoff, camera below plane, ambient phase
    float4 flags;     // sample sun map, draw water, glass side, selection
};
[[vk::binding(7,0)]] ConstantBuffer<Frame> scene;
[[vk::binding(0,0)]] Sampler2D<float4> a;
[[vk::binding(1,0)]] Sampler2D<float4> b;
[[vk::binding(2,0)]] Sampler2D<float4> c;
[[vk::binding(3,0)]] Sampler2D<float4> d;
[[vk::binding(4,0)]] Sampler2D<float4> e;

struct Vertex {
    [[vk::location(0)]] float4 position : POSITION;
    [[vk::location(1)]] float4 direction : NORMAL;
    [[vk::location(2)]] float4 surface : TEXCOORD0;
    [[vk::location(3)]] float4 colour : COLOR;
};
struct Raster {
    float4 clip : SV_Position;
    [[vk::location(0)]] float4 colour : COLOR;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : TEXCOORD1;
    [[vk::location(3)]] float3 eye : TEXCOORD2;
    [[vk::location(4)]] nointerpolation float2 material : TEXCOORD3;
};

float3 applyJoint(float4 p,int i) {
    return float3(dot(scene.joints[i],p),dot(scene.joints[i+1],p),dot(scene.joints[i+2],p));
}

float3 pose(Vertex v, float4 p) {
    if (v.direction.w==0) return p.xyz;
    return lerp(applyJoint(p,0),applyJoint(p,3),v.position.w);
}

float4 transform(float4 rows[4], float3 p) {
    float4 v=float4(p,1);
    return float4(dot(rows[0],v),dot(rows[1],v),dot(rows[2],v),dot(rows[3],v));
}

Raster vertex(Vertex v, bool caster) {
    Raster r;
    r.eye=pose(v,float4(v.position.xyz,1));
    r.normal=pose(v,float4(v.direction.xyz,0));
    r.clip=caster?transform(scene.sun,r.eye):transform(scene.camera,r.eye);
    r.uv=v.surface.xy;
    r.material=v.surface.zw;
    r.colour=v.colour;
    return r;
}

[shader("vertex")] Raster eyeVertex(Vertex v) { return vertex(v,false); }
[shader("vertex")] Raster sunVertex(Vertex v) { return vertex(v,true); }

[shader("fragment")]
void shadow(Raster r) {
    if (a.Sample(r.uv).a*r.colour.a < scene.water.y) discard;
}

// Diagnostic only. Read three independent retained layers after an edit.
[shader("fragment")]
float4 inspectFaces(float4 pixel:SV_Position):SV_Target {
    int3 q=int3(int2(pixel.xy),0);
    return float4(a.Load(q).r,b.Load(q).r,c.Load(q).r,scene.water.y);
}

struct Surface {
    float4 base : SV_Target0;
    float4 properties : SV_Target1;
    float4 frame : SV_Target2;
    float4 pick : SV_Target3;
};

[shader("fragment")]
Surface geometry(Raster r) {
    float4 texel=a.Sample(r.uv);
    if (texel.a*r.colour.a < scene.water.y) discard;
    float3 n=normalize(r.normal);
    float2 packed=n.xy*rsqrt(max(1.e-6,2*(1+n.z)));
    float kind=r.material.y;
    Surface outp;
    outp.base=float4(texel.rgb*r.colour.rgb,kind==3 ? 1:0);
    outp.properties=float4(1,kind==2?.4:.72,kind==2?.62:.04,0);
    outp.frame=float4(.5*packed+.5,0,.67);
    outp.pick=float4(r.material.x,r.uv,r.eye.y);
    return outp;
}

float3 unproject(float2 pixel,float z) {
    float2 ray=(pixel/scene.view.xy*2-1)*scene.view.zw;
    return float3(ray,-1)/(scene.projection.x*(2*z-1)+scene.projection.y);
}

[shader("fragment")]
float4 illumination(float4 pixel:SV_Position):SV_Target {
    int3 ij=int3(int2(pixel.xy),0);
    float4 base=a.Load(ij);
    float2 q=b.Load(ij).xy*4-2;
    float3 n=float3(q*sqrt(saturate(1-dot(q,q)/4)),1-dot(q,q)/2);
    float3 p=unproject(pixel.xy,c.Load(ij).r);
    float3 s=transform(scene.sun,p).xyz*.5+.5;
    float z=d.SampleLevel(s.xy,0).r;
    float shadow=scene.flags.x>0 && all(s>=0) && all(s<=1) && s.z>z+.0025 ? 0:1;
    float3 incident=normalize(-scene.sun[2].xyz);
    float3 sky=float3(.22,.31,.40)*(.87+.25*n.y);
    float3 direct=float3(1.25,1.08,.82)*saturate(dot(n,incident))*shadow;
    float3 hdr=base.rgb*(sky+direct+base.a*2.7)+e.Load(ij).rgb;
    return float4(hdr,shadow);
}

// Transparent lists load the immutable opaque depth, preserving it for
// both sides of the plane. Output is premultiplied and sorted back to front.
[shader("fragment")]
float4 glass(Raster r):SV_Target {
    if (r.clip.z >= a.Load(int3(int2(r.clip.xy),0)).r) discard;
    bool opposite=(r.eye.y<scene.water.x)!=(scene.water.z>0);
    if (opposite!=(scene.flags.z>0)) discard;
    return float4(r.colour.rgb*r.colour.a,r.colour.a);
}

float3 over(float4 fg,float3 bg) { return fg.rgb + bg*(1-fg.a); }

[shader("fragment")]
float4 waterPass(float4 pixel:SV_Position):SV_Target {
    int3 q=int3(int2(pixel.xy),0);
    float3 bg=over(b.Load(q),a.Load(q).rgb);
    float3 end=unproject(pixel.xy,c.Load(q).r);
    bool below=scene.water.z>0;
    bool across=(end.y<scene.water.x)!=below;
    if (scene.flags.y<=0 || (!below && !across)) return float4(bg,0);
    float t=across ? saturate(scene.water.x/end.y) : 1;
    float distance=length(end)*(below?t:1-t);
    float3 transmission=exp(-float3(.88,.32,.19)*distance);
    float3 result=lerp(float3(.025,.20,.27),bg,transmission);
    if (across) {
        float3 v=end*t;
        float phase=v.z*18 + sin(v.x*6+scene.water.w) + .4*sin(v.x*12-v.z*4);
        float glint=.5+.5*sin(phase+scene.water.w);
        result=lerp(result,float3(.21,.56,.67),.15+.09*glint);
    }
    return float4(result,across?1:0);
}

float3 transfer(float3 x) {
    return select(x<.0031308,12.92*x,1.055*pow(x,1./2.4)-.055);
}

[shader("fragment")]
float4 exposed(float4 pixel:SV_Position):SV_Target {
    int3 q=int3(int2(pixel.xy),0);
    float3 hdr=over(b.Load(q),a.Load(q).rgb);
    float3 x=max(hdr*scene.projection.z,0);
    return float4(transfer(x/(1+x)),1);
}

[shader("fragment")]
float4 label(float4 pixel:SV_Position):SV_Target {
    int2 at=int2(pixel.xy)-int2(9,int(scene.view.y)-37);
    if (any(at<0) || at.x>=128 || at.y>=30) discard;
    return a.Load(int3(at,0));
}

struct Composite {
    float4 display:SV_Target0;
    float4 hit:SV_Target1;
};

[shader("fragment")]
Composite present(float4 pixel:SV_Position) {
    int3 ij=int3(int2(pixel.xy),0);
    float4 world=b.Load(ij);
    float3 rgb=a.Load(ij).rgb;
    float4 hud=c.Load(ij);
    if (scene.flags.w>0 && world.x==scene.projection.w) {
        bool edge=false;
        for (int i=0;i<4;i++) {
            int2 v=int2(i<2?(i==0?-1:1):0, i<2?0:(i==2?-1:1));
            int2 sampleAt=clamp(ij.xy+v,int2(0),int2(scene.view.xy)-1);
            if (b.Load(int3(sampleAt,0)).x!=world.x) edge=true;
        }
        if (edge) rgb=float3(1,.86,.27);
    }
    Composite result;
    result.display=float4(over(hud,rgb),1);
    result.hit=hud.a>0?float4(900,pixel.xy,1):world;
    return result;
}
