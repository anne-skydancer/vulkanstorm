// SPDX-License-Identifier: GPL-3.0-or-later
module position;

// Supply four columns explicitly. A draw record and a GLM mat4 have the
// same bytes on either backend, independent of Slang's matrix layout.
public struct Columns
{
    public float4 x, y, z, w;

    public float4 apply(float4 p)
    {
        precise float4 projected = mul(p, float4x4(x, y, z, w));
        return projected;
    }
}

// A different position producer (e.g. skinning) can supply eye space.
// It cannot fold the projection into the model-view matrix.
public interface IEyePosition
{
    float4 eyePosition(float3 position);
}

public float4 projectWorld<T : IEyePosition>(Columns projection, T source, float3 position)
{
    __target_switch
    {
    case glsl:
        __requirePrelude("invariant gl_Position;");
    default:
    }
    precise float4 eye = source.eyePosition(position);
    precise float4 clip = projection.apply(eye);
    return clip;
}
