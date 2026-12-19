// SPDX-License-Identifier: GPL-3.0-or-later
// Hard point source control on a known plane. Each of the four taps tests
// the receiver along the ray that actually produced its depth sample.
[[vk::binding(0,0)]] Sampler2D<float> atlas;
[[vk::binding(1,0)]] Sampler2D<float4> receivers;
[[vk::binding(5,0)]] StructuredBuffer<float4> setup;

[shader("fragment")]
float planeVisibility(float4 screen : SV_Position) : SV_Target {
    float4 sample = receivers.Load(int3(int2(screen.xy),0));
    if (sample.w == 0) return -1;
    float3 p = sample.xyz-setup[0].xyz;
    float farZ = setup[0].w;
    float nearZ = setup[1].x;
    int size = int(setup[1].y);
    float interior = setup[1].z;
    int spacing = int(setup[1].w);
    float3 normal = setup[2].xyz;
    float3 a = abs(p);
    uint face = a.z >= max(a.x,a.y) ? (p.z <= 0 ? 0 : 5) :
                a.x >= a.y ? (p.x >= 0 ? 1 : 2) : (p.y >= 0 ? 3 : 4);
    float3 forward = setup[3+3*face].xyz;
    float3 right = setup[4+3*face].xyz;
    float3 up = setup[5+3*face].xyz;
    float depth = dot(p,forward);
    if (depth <= nearZ || depth >= farZ) return 1;
    float2 uv = float2(dot(p,right),dot(p,up))/depth;
    float2 pixel = (uv*interior+size-1)*0.5;
    int2 origin = int2(face%3,face/3)*spacing;
    float lit = 0;
    float total = 0;
    for (int i=0;i<4;i++) {
        // The native guard contains the entire one-texel footprint.
        int2 t = int2(floor(pixel))+int2(i&1,i>>1);
        float2 delta = 1-abs(pixel-float2(t));
        float weight = delta.x*delta.y;
        float2 h = (2*float2(t)+1-size)/interior;
        float3 ray = forward+h.x*right+h.y*up;
        float incidence = dot(ray,normal);
        if (abs(incidence)<1.e-6) continue;
        float d = dot(p,normal)/incidence;
        if (d<=nearZ || d>=farZ) continue;
        // Stop 1 mm off the receiver measured along the plane normal.
        d = max(nearZ,d-0.001/abs(incidence));
        float z = farZ*(d-nearZ)/((farZ-nearZ)*d);
        lit += atlas.Load(int3(origin+t,0))>=z ? weight : 0;
        total += weight;
    }
    // Fail the study on any in-range receiver without an eligible tap.
    return total>1.e-6 ? lit/total : -2;
}
