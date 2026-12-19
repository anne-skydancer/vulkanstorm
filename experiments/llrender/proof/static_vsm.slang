// SPDX-License-Identifier: GPL-3.0-or-later
// One independently resident, guarded root per light face. xy uses integer
// texel centres. The complete filter lies in the same physical allocation.
public static const float rootPitch = 544.0;
public static const float guardWidth = 16.0;

// Entry = physical layer, logical light-face owner, projection revision,
// static content revision. Allocation is published only after drawing.
public bool resident(uint4 entry, uint3 expected, uint capacity) {
    return entry.x < capacity && all(entry.yzw == expected);
}

// Positive cubic B-spline weights factored into two linear taps per axis.
// GPU Gems 2, ch.20. Each hardware lookup filters *comparisons*.
public float3 pairTaps(float pixel) {
    float base = floor(pixel);
    float t = pixel-base, a = 1-t;
    float w0 = a*a*a/6;
    float w1 = (4-6*t*t+3*t*t*t)/6;
    float w2 = (4-6*a*a+3*a*a*a)/6;
    float w3 = t*t*t/6;
    return float3((base-0.5+w1/(w0+w1))/rootPitch,
                  (base+1.5+w3/(w2+w3))/rootPitch, w2+w3);
}

[[vk::binding(6,0)]] Sampler2DArrayShadow shadowDepth;

float compareAt(float2 uv, uint layer, float z) {
    return shadowDepth.SampleCmpLevelZero(float3(uv,layer),z);
}

public float linearVisibility(float3 p, uint layer) {
    return compareAt((p.xy+0.5)/rootPitch,layer,p.z);
}

public float cubicVisibility(float3 p, uint layer) {
    float3 x = pairTaps(p.x), y = pairTaps(p.y);
    float lo = lerp(compareAt(float2(x.x,y.x),layer,p.z),
                    compareAt(float2(x.y,y.x),layer,p.z),x.z);
    float hi = lerp(compareAt(float2(x.x,y.y),layer,p.z),
                    compareAt(float2(x.y,y.y),layer,p.z),x.z);
    return lerp(lo,hi,y.z);
}

// For a sloped receiver the reference depth varies inside one hardware
// lookup. Fetch the four raw depths in each quadrant and compare each
// with the receiver plane at that texel. z is affine in projected xy.
[[vk::binding(7,0)]] Sampler2DArray<float> rawDepth;

float4 cubicKernel(float4 d) {
    float4 a = abs(d);
    float4 b = max(2-a,0);
    return select(a<1,(4-6*a*a+3*a*a*a)/6,b*b*b/6);
}

public float2 planeVisibility(float3 p, float2 slope, uint layer) {
    float2 sum = 0, total = 0;
    [ForceUnroll] for (int i=0;i<4;i++) {
        float2 corner = floor(p.xy)+float2(2*(i&1),i&2);
        float4 depth = rawDepth.Gather(float3(corner/rootPitch,layer));
        float4 dx = corner.x-p.x+float4(-1,0,0,-1);
        float4 dy = corner.y-p.y+float4(0,0,-1,-1);
        float4 refZ = p.z + slope.x*dx + slope.y*dy;
        float4 valid = select((refZ>0) & (refZ<=1),float4(1),float4(0));
        float4 lit = select(refZ>=depth,float4(1),float4(0));
        float4 linear = saturate(1-abs(dx))*saturate(1-abs(dy))*valid;
        float4 cubic = cubicKernel(dx)*cubicKernel(dy)*valid;
        total += float2(dot(linear,float4(1)),dot(cubic,float4(1)));
        sum += float2(dot(linear,lit),dot(cubic,lit));
    }
    if (any(total<=0)) return float2(-1);
    return saturate(sum/total);
}
