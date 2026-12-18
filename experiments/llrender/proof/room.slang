// SPDX-License-Identifier: GPL-3.0-or-later
// Independent room diagnostic. Eye-relative affine rows and linear colours.
// Capture geometry is sampled directly, without access to viewer GL objects.
struct Surface {
    float4 base;
    float4 emissiveRoughness;
    float4 parameters; // metallic, alpha cutoff, alpha mode, flags
    float4 uv;         // scale.xy, offset.xy
    float4 image;      // rotation, layer, glTF convention, reserved
};
struct Light {
    float4 positionRadius;
    float4 colour;
};
struct Affine {
    float4 a;
    float4 b;
    float4 c;
};
[[vk::binding(0,0)]] StructuredBuffer<float4> frame;
[[vk::binding(1,0)]] StructuredBuffer<Affine> palette;
[[vk::binding(2,0)]] StructuredBuffer<Surface> surfaces;
[[vk::binding(3,0)]] StructuredBuffer<Light> lights;
[[vk::binding(4,0)]] RWStructuredBuffer<uint> masks;
[[vk::binding(5,0)]] RWStructuredBuffer<float4> samples;
[[vk::binding(6,0)]] Sampler2DArray<float4> albedo;

struct Vertex {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    uint4 joints : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
    uint2 instance : TEXCOORD1; // surface, first affine transform
};

struct Geometry {
    float3 position;
    float3 normal;
    uint mirrored;
};

Geometry pose(Vertex v) {
    float4 a = 0, b = 0, c = 0;
    for (uint j = 0; j < 4; ++j) {
        float weight = v.weights[j];
        if (weight > 0) {
            Affine t = palette[v.instance.y + v.joints[j]];
            a += t.a*weight;
            b += t.b*weight;
            c += t.c*weight;
        }
    }
    Geometry g;
    float4 p = float4(v.position,1);
    // The packet admits tiny rounding errors in each weight. Normalize
    // once to match the CPU bound, after subtracting the camera origin.
    g.position = float3(dot(a,p),dot(b,p),dot(c,p))/dot(v.weights,float4(1));
    // The cofactor matrix is det(A) * transpose(inverse(A)). Preserve
    // orientation under reflection without dividing by a small determinant.
    float3 row0 = cross(b.xyz,c.xyz);
    g.mirrored = dot(a.xyz,row0) < 0 ? 1u : 0u;
    float3 n = float3(dot(row0,v.normal),dot(cross(c.xyz,a.xyz),v.normal),
                      dot(cross(a.xyz,b.xyz),v.normal));
    g.normal = dot(n,n)>1e-24 ? normalize(n)*(g.mirrored!=0 ? -1.0 : 1.0) : float3(0,0,1);
    return g;
}

// Diagnostic draw uses points and rasterizer discard. It runs the same
// vertex fetch and palette arithmetic, including the per-draw instance ID.
[shader("vertex")]
float4 inspectPose(Vertex v, uint index : TEXCOORD2) : SV_Position {
    samples[index] = float4(pose(v).position,1);
    return float4(0,0,0,1);
}

struct Hit {
    float4 clip : SV_Position;
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    nointerpolation uint2 info : TEXCOORD2;
    float2 uv : TEXCOORD3;
};
float3 viewPoint(float3 p) {
    return float3(dot(p,frame[1].xyz),dot(p,frame[2].xyz),dot(p,frame[0].xyz));
}

// Mesh UVs and the sampled image both have bottom-left origin. Legacy
// rotation is about the face centre, followed by nonuniform scaling.
// The glTF transform operates in top-left coordinates with scaling first.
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
Hit roomVertex(Vertex v) {
    Geometry g = pose(v);
    Hit hit;
    float3 eye = viewPoint(g.position);
    float n = frame[0].w, f = frame[3].z;
    hit.clip = float4(eye.x/frame[1].w,eye.y/frame[2].w,n*(f-eye.z)/(f-n),eye.z);
    hit.position = g.position;
    hit.normal = g.normal;
    hit.info = uint2(v.instance.x,g.mirrored);
    hit.uv = transformUV(v.uv,surfaces[v.instance.x]);
    return hit;
}

static const uint tileWidth = 16;
uint2 dimensions() {
    return (uint2(frame[3].xy) + tileWidth - 1) / tileWidth;
}
uint maskIndex(uint2 tile, uint word) {
    return (tile.y*dimensions().x+tile.x)*((uint(frame[3].w)+31)/32)+word;
}

// Each group covers an 8x8 region of tiles. Allocate a complete bitset
// per tile, shared by opaque and forward alpha. Never truncate the lamps.
[shader("compute")]
[numthreads(8,8,1)]
void cullLights(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dimensions())) return;
    float2 step = (2.0 * float(tileWidth))/frame[3].xy;
    float2 scale = float2(frame[1].w,frame[2].w);
    float2 lo = (float2(id.xy)*step-1)*scale;
    float2 hi = (float2(id.xy+1)*step-1)*scale;
    float2 a = sqrt(1+lo*lo), b = sqrt(1+hi*hi);
    uint bits = 0;
    uint start = id.z*32;
    uint end = min(start+32,uint(frame[3].w));
    for (uint i = start; i < end; ++i) {
        float4 sphere = lights[i].positionRadius;
        float3 v = viewPoint(sphere.xyz);
        float r = sphere.w+1e-4;
        if (v.z+r < frame[0].w || v.z-r > frame[3].z) continue;
        if (all(v.xy >= lo*v.z-r*a) && all(v.xy <= hi*v.z+r*b))
            bits |= 1u << (i-start);
    }
    masks[maskIndex(id.xy,id.z)] = bits;
}

float3 unitOrZero(float3 v) {
    return v*rsqrt(max(dot(v,v),1.e-16));
}

// Diagnostic studio lighting. A hemispheric fill and soft key supplement
// the measured local lights. Material inputs come only from the packet.
float3 shade(Hit hit, Surface s, bool front) {
    float3 base = max(s.base.rgb,0);
    float3 emission = max(s.emissiveRoughness.xyz,0);
    if ((uint(s.parameters.w)&1u) != 0) return base+emission;
    float3 n = unitOrZero(hit.normal)*(front ? 1.0 : -1.0);
    float3 v = unitOrZero(-hit.position);
    float metal = saturate(s.parameters.x);
    float rough = clamp(s.emissiveRoughness.w,0.08,1.0);
    float3 f0 = lerp(float3(0.04),base,metal);
    float3 sky = lerp(float3(.17,.13,.115),float3(.42,.52,.65),.5+.5*n.z);
    float3 key = normalize(float3(.33,-.55,.76));
    float3 rgb = base*(sky+float3(.86,.76,.61)*saturate(dot(n,key)))*(1-.68*metal);
    float power = min(256.,2./(rough*rough));
    rgb += f0*(.12+.55*pow(saturate(dot(n,unitOrZero(v+key))),power));
    uint words = (uint(frame[3].w)+31)/32;
    for (uint word=0; word<words; ++word) {
        uint bits = masks[maskIndex(uint2(hit.clip.xy)/tileWidth,word)];
        while (bits!=0) {
            uint index = 32*word+uint(firstbitlow(bits));
            bits &= bits-1;
            Light light = lights[index];
            float3 l = light.positionRadius.xyz-hit.position;
            float radius = light.positionRadius.w;
            float d = dot(l,l)/(radius*radius);
            if (d>=1.0) continue;
            l = unitOrZero(l);
            float3 h = unitOrZero(v+l);
            float falloff = (1-d)*(1-d)/(1+8*d);
            float spec = (power+2)*.125*pow(saturate(dot(h,n)),power);
            rgb += light.colour.rgb*falloff*saturate(dot(l,n))*(base*(1-metal)+f0*spec);
        }
    }
    return max(0,rgb+emission);
}

[shader("fragment")]
float4 roomPixel(Hit hit, bool facing : SV_IsFrontFace) : SV_Target {
    Surface s = surfaces[hit.info.x];
    // Sample before divergent discards so implicit gradients are valid.
    // sRGB decode affects RGB only. Layer zero is neutral white.
    s.base *= albedo.Sample(float3(hit.uv,s.image.y));
    bool front = facing != (hit.info.y != 0);
    if (!front && (uint(s.parameters.w)&2u)==0) discard;
    uint mode = uint(s.parameters.z);
    float alpha = saturate(s.base.w);
    if (mode==2 && alpha<s.parameters.y) discard;
    if (mode==1 && alpha<=0) discard;
    return float4(shade(hit,s,front),mode==1 ? alpha : 1.);
}
