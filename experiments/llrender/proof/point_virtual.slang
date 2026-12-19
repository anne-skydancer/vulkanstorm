// SPDX-License-Identifier: GPL-3.0-or-later
// Native guarded depth pages. Positions and lamp centres are eye relative.
[[vk::binding(0,0)]] Sampler2D<float> atlas;
[[vk::binding(1,0)]] Sampler2D<float4> receivers;
[[vk::binding(5,0)]] StructuredBuffer<float4> setup;

struct Projection {
    float3 f, x, y;
    float2 uv;
    int face, key;
};

// Blend through a three-fine-texel seam. The maximum projected displacement
// plus seam plus bilinear support stays strictly inside the 16-texel guard.
static const float seam = 6./1024;
float3 weights(float3 p) {
    float3 a = abs(p);
    float major = max(max(a.x,a.y),a.z);
    return smoothstep(1./(1.+seam),1.,a/major);
}

Projection projectRay(float3 p, int axis) {
    Projection q;
    q.face = axis==2 ? (p.z <= 0 ? 0 : 5) :
             axis==0 ? (p.x >= 0 ? 1 : 2) : (p.y >= 0 ? 3 : 4);
    q.f = setup[3+3*q.face].xyz;
    q.x = setup[4+3*q.face].xyz;
    q.y = setup[5+3*q.face].xyz;
    q.uv = float2(dot(p,q.x),dot(p,q.y))/dot(p,q.f);
    int2 cell = clamp(int2((q.uv+1)*4),0,7);
    q.key = q.face*64 + cell.y*8 + cell.x;
    return q;
}

// One vote for each contributing face. Emit additional votes at seams.
// The 384-bin R32F target is exact through 2^24 votes per bin.
[shader("vertex")]
float4 vote(uint id : SV_VertexID) : SV_Position {
    uint w = uint(setup[1].z);
    int axis = int(id%3);
    id /= 3;
    float4 r = receivers.Load(int3(id%w,id/w,0));
    float3 p = r.xyz-setup[0].xyz;
    if (r.w==0 || dot(p,p)>=setup[0].w*setup[0].w || weights(p)[axis]<=0)
        return float4(2,2,0,1);
    return float4((projectRay(p,axis).key+.5)/192-1,0,0,1);
}

[shader("fragment")]
float countVote() : SV_Target { return 1; }

struct Grid {
    int2 origin; // virtual face texel (0,0) translated to physical storage
    float width;
};

struct Hit {
    float valid, blocked, inverseDistance;
};

// The rasterized sample is at the texel centre, not on the receiver ray.
// Solve for its actual plane intersection, including on the native guard.
Hit testDepth(Projection q, Grid g, int2 texel, float plane) {
    float2 st = (2*float2(texel)+1)/g.width-1;
    float3 ray = q.f+st.x*q.x+st.y*q.y;
    float cosN = dot(ray,setup[2].xyz);
    float n = setup[1].x, f = setup[0].w;
    Hit h = {0,0,0};
    if (abs(cosN)<1.e-6) return h;
    float d = plane/cosN;
    if (d<=n || d>=f) return h;
    d = max(n,d-.001/abs(cosN));
    float z = atlas.Load(int3(g.origin+texel,0));
    h.valid = 1;
    if (z > n*(f-d)/((f-n)*d)) {
        h.blocked = 1;
        h.inverseDistance = (n+z*(f-n))/(n*f*length(ray));
    }
    return h;
}

// Numerator, valid weight, inverse blocker distance, blocker weight.
float4 bilinear(Projection q, Grid g, float2 uv, float plane) {
    float2 c = (uv+1)*(.5*g.width)-.5;
    float4 result = 0;
    for (int i=0;i<4;i++) {
        int2 t = int2(floor(c))+int2(i&1,i>>1);
        float2 w = 1-abs(c-float2(t));
        Hit h = testDepth(q,g,t,plane);
        result += w.x*w.y*float4(h.valid-h.blocked,h.valid,h.inverseDistance,h.blocked);
    }
    return result;
}

// The same orthogonal disk in world space on either side of a cube seam.
float2 diskShift(Projection q, float3 axis, float2 disk, float angle) {
    float dz = dot(axis.xy,disk);
    float pole = axis.z>0 ? -1 : 1;
    float3 t = float3(disk-axis.xy*(dz/(1-pole*axis.z)),pole*dz);
    float3 ray = axis+t*angle;
    return float2(dot(ray,q.x),dot(ray,q.y))/dot(ray,q.f)-q.uv;
}

// Contact-hardening estimate. All taps, including the blocker search,
// fit in the 16 native guard texels. Never mix depth from different grids.
float3 resolve(Projection q, Grid g, float3 p) {
    float plane = dot(p,setup[2].xyz);
    float4 centre = bilinear(q,g,q.uv,plane);
    if (centre.y<1.e-6) return -2;
    float hard = centre.x/centre.y;
    float radius = setup[1].y;
    if (radius==0) return float3(hard,hard,0);
    float3 axis = normalize(p);
    float invR = 1/length(p);
    float bound = 24./1024;
    float2 blockers = centre.zw;
    // Search near the silhouette first, then farther away. A bounded
    // cone avoids treating the entire light range as the emitter size.
    float search = min(.016,radius*max(0.,1/setup[1].x-invR));
    for (int i=0;i<16;i++) {
        float2 tap = setup[411+i].xy;
        float2 shift = diskShift(q,axis,tap,search*dot(tap,tap));
        int2 t = int2(floor((q.uv+clamp(shift,-bound,bound)+1)*(.5*g.width)));
        Hit h = testDepth(q,g,t,plane);
        blockers += float2(h.inverseDistance,h.blocked);
    }
    if (blockers.y==0) return float3(hard,hard,0);
    float slope = radius*max(0.,blockers.x/blockers.y-invR);
    float capped = slope>.2 ? 1 : 0;
    float2 sum = 0;
    for (int i=0;i<24;i++) {
        float2 shift = diskShift(q,axis,setup[427+i].xy,min(.2,slope));
        float scale = max(1.,max(abs(shift.x),abs(shift.y))/bound);
        if (scale>1) capped = 1;
        sum += bilinear(q,g,q.uv+shift/scale,plane).xy;
    }
    return float3(hard,sum.y>1.e-6 ? sum.x/sum.y : hard,capped);
}

[shader("fragment")]
float4 visibility(float4 screen : SV_Position) : SV_Target {
    float4 r = receivers.Load(int3(int2(screen.xy),0));
    float3 p = r.xyz-setup[0].xyz;
    if (r.w==0 || dot(p,p)>=setup[0].w*setup[0].w) return -1;
    float3 w = weights(p);
    float blend = 1;
    for (int i=0;i<3;i++) {
        if (w[i]>0) blend = min(blend,setup[21+projectRay(p,i).key].z);
    }
    float3 value = 0;
    for (int axis=0;axis<3;axis++) {
        if (w[axis]<=0) continue;
        Projection q = projectRay(p,axis);
        Grid coarse = {int2(setup[405+q.face].xy),128.};
        Grid fine = {int2(setup[21+q.key].xy),1024.};
        if (blend<1) value += resolve(q,coarse,p)*((1-blend)*w[axis]);
        if (blend>0) value += resolve(q,fine,p)*(blend*w[axis]);
    }
    value /= w.x+w.y+w.z;
    return float4(value.xy,blend,value.z);
}
