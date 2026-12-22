// SPDX-License-Identifier: GPL-3.0-or-later
// The original opacity entry emits all current-frame values and position.
// This second object reconstructs only the previous-frame clip coordinate.
__target_intrinsic(glsl, "alpha_motion_surface")
void currentSurface();

struct Previous
{
    float4x4 motionModelView;
    float4x4 motionProjection;
    int motionValid;
#ifdef HAS_SKIN
    float3x4 motionPalette[110];
#endif
};
[[vk::binding(6, 0)]] ConstantBuffer<Previous> history;

[shader("vertex")]
void alphaStochasticMotionV(float3 position : POSITION,
#ifdef HAS_SKIN
                            float4 weight4 : BLENDWEIGHT,
#endif
                            out float4 motionPrevious : TEXCOORD0)
{
    currentSurface();
    motionPrevious = 0;
    if (history.motionValid == 0) return;
    float4x4 view = history.motionModelView;
#ifdef HAS_SKIN
    float4 w = frac(weight4);
    float total = w.x + w.y + w.z + w.w;
    // Reject malformed weights and disocclusions. Do not fetch a joint
    // from a subsequent pose or send zero velocity for an invalid pose.
    if (!(total > 0) || !all(weight4 >= 0) || !all(weight4 < float(history.motionValid)))
    {
        motionPrevious = asfloat(0x7fc00000u);
        return;
    }
    w *= 1.0 / total;
    int4 indices = int4(floor(weight4));
    float3x4 skin = history.motionPalette[indices.x] * w.x + history.motionPalette[indices.y] * w.y
                  + history.motionPalette[indices.z] * w.z + history.motionPalette[indices.w] * w.w;
    float4x4 pose = float4x4(float4(skin[0].xyz, 0), float4(skin[1].xyz, 0), float4(skin[2].xyz, 0),
                             float4(skin[0].w, skin[1].w, skin[2].w, 1));
    // Complete the skin and previous view product before applying the
    // point. Reassociating these terms moves the motion sample at altitude.
    precise float4x4 posed = mul(pose, view);
    view = posed;
#endif
    motionPrevious = mul(mul(float4(position, 1), view), history.motionProjection);
}
