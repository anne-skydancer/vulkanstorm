// SPDX-License-Identifier: GPL-3.0-or-later
// Called after the fixed surface shader has computed the effective opacity.
// The collector runs only on the depth-tested, read-only total alpha pass.
[[vk::binding(1,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> motionX;
[[vk::binding(2,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> motionY;
[[vk::binding(3,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> motionIdentity;

// Each axis packs the minimum and negated maximum at 1/1024 px.
// UINT_MAX is empty. Zero permanently disqualifies this pixel this frame.
void extendMotion(RWTexture2D<uint> target, int2 pixel, uint v)
{
    uint proposal = v == 0 ? 0 : v | ((65536u - v) << 16);
    uint expected = 0xffffffffu;
    for (int i = 0; i < 16; ++i)
    {
        uint old;
        InterlockedCompareExchange(target[pixel], expected, proposal, old);
        if (old == expected) return;
        expected = old;
        proposal = min(proposal & 65535u, old & 65535u) | (min(proposal >> 16, old >> 16) << 16);
        if (proposal == old) return;
    }
    InterlockedMin(target[pixel], 0u);
}

// Upper twelve bits identify the owner of the previous transform. The
// twenty low bits name distinct submitted runs under that same transform.
// Overlap with an unrelated owner or an unverified run rejects history.
void mergeIdentity(int2 pixel, uint key)
{
    uint expected = 0xffffffffu;
    uint proposal = key;
    for (int i = 0; i < 16; ++i)
    {
        uint old;
        InterlockedCompareExchange(motionIdentity[pixel], expected, proposal, old);
        if (old == expected) return;
        expected = old;
        proposal = (old >> 20) == (key >> 20) ? (old | key) : 0u;
        if (proposal == old) return;
    }
    InterlockedMin(motionIdentity[pixel], 0u);
}

[noinline]
void collectMotion(float2 center, float4 previous, float2 size, uint key)
{
    uint2 encoded = 0;
    if (key != 0 && previous.w > 0 && all((asuint(previous) & 0x7f800000u) != 0x7f800000u))
    {
        float3 ndc = previous.xyz / previous.w;
        if (all(ndc >= -1) && all(ndc.xy < 1) && ndc.z <= 1)
        {
            float2 q = round(((ndc.xy * .5 + .5) * size - center) * 1024);
            if (all(abs(q) < 32767)) encoded = uint2(q + 32768);
        }
    }
    int2 pixel = int2(center);
    extendMotion(motionX, pixel, encoded.x);
    extendMotion(motionY, pixel, encoded.y);
    mergeIdentity(pixel, key);
}

// Validation driver. The live caller supplies the same values through the
// existing alpha program's uniforms and the previous vertex projection.
[shader("fragment")]
[earlydepthstencil]
void checkMotion(float4 position : SV_Position,
                 [[vk::location(0)]] float4 previous : TEXCOORD0,
                 [[vk::location(1)]] nointerpolation float2 size : TEXCOORD1,
                 [[vk::location(2)]] nointerpolation uint key : TEXCOORD2)
{
    collectMotion(position.xy, previous, size, key);
}

// The viewer links the fixed surface and the stochastic mask as separate
// shader objects. Only their declarations and the GL interface live here.
#ifdef VIEWER_GL
int originalCoverage(float opacity)
{
    __intrinsic_asm "alpha_stochastic_mask($0)";
}
void originalSurface()
{
    __intrinsic_asm "alpha_motion_surface()";
}
float2 pixelCenter()
{
    __intrinsic_asm "gl_FragCoord.xy";
}
float4 previousPoint()
{
    __intrinsic_asm "(motionPrevious)";
}
float2 targetSize()
{
    __intrinsic_asm "(motionSize)";
}
uint ownerKey()
{
    __intrinsic_asm "(motionKey)";
}

[noinline]
int alpha_motion_mask(float opacity)
{
    int coverage = originalCoverage(opacity);
    if (opacity > 0.0)
        collectMotion(pixelCenter(), previousPoint(), targetSize(), ownerKey());
    return coverage;
}

// Export the non-inlined mask to the linked surface.
[shader("fragment")]
int exportMask(float opacity : TEXCOORD0) : SV_Target0
{
    __requirePrelude("int alpha_stochastic_mask(float);");
    __requirePrelude("in vec4 motionPrevious;");
    __requirePrelude("uniform vec2 motionSize;");
    __requirePrelude("uniform uint motionKey;");
    return alpha_motion_mask(opacity);
}

[shader("fragment")]
[earlydepthstencil]
void motionEntry()
{
    __requirePrelude("void alpha_motion_surface();");
    originalSurface();
}
#endif
