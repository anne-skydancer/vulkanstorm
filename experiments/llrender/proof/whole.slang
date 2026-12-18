// SPDX-License-Identifier: GPL-3.0-or-later
// Native viewport resolution. Every framebuffer pixel participates exactly
// once, without a projected box, reduction to key points or a brightness gate.
[[vk::binding(0,0)]] Sampler2D<float4> beforeLocal;
[[vk::binding(1,0)]] Sampler2D<float4> afterLocal;
[[vk::binding(2,0)]] Sampler2D<float4> liveSum;
[[vk::binding(3,0)]] Sampler2D<float4> freshSum;
[[vk::binding(4,0)]] Sampler2D<float4> afterForward;
[[vk::binding(5,0)]] Sampler2D<float4> sceneZ;
[[vk::binding(6,0)]] Sampler2D<float4> ownZ;
[[vk::binding(7,0)]] Sampler2D<float4> forwardCoverage;
[[vk::binding(8,0)]] RWStructuredBuffer<uint4> records;

uint two(float a,float b) { return f32tof16(a) | (f32tof16(b)<<16); }
float luma(float4 v) { return dot(v.rgb,float3(.2126,.7152,.0722)); }
[shader("compute")]
[numthreads(16,16,1)]
void collectWhole(uint3 id:SV_DispatchThreadID)
{
    uint w,h;
    afterForward.GetDimensions(w,h);
    if (id.x<w && id.y<h)
    {
        int3 p=int3(id.xy,0);
        float scene=sceneZ.Load(p).x;
        float z=ownZ.Load(p).x;
        bool opaque=(z<1 && z==scene);
        float alpha=forwardCoverage.Load(p).w;
        float post=luma(afterForward.Load(p));
        if (opaque || alpha>0)
        {
            uint idx;
            InterlockedAdd(records[0].x,1,idx);
            uint xy=id.x | (id.y<<16) | (opaque?0x40000000u:0u) | (alpha>0?0x80000000u:0u);
            records[idx+1]=uint4(xy,two(luma(beforeLocal.Load(p)),luma(afterLocal.Load(p))),
                                 two(luma(liveSum.Load(p)),luma(freshSum.Load(p))),two(post,alpha));
        }
        else
        {
            InterlockedAdd(records[0].y,1);
            InterlockedAdd(records[0].z,uint(round(clamp(post,0.,3.99)*256)));
        }
    }
}
