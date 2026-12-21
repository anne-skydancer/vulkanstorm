// SPDX-License-Identifier: GPL-3.0-or-later
// View-space metres. Keep the start off the receiver and reject foreground
// silhouettes separated from the ray by more than the thickness window.
public float4 contactWindow(float viewZ, float lightDistance)
{
    return float4(min(min(0.14, 0.015 * viewZ), 0.5 * lightDistance),
                  max(0.012, 0.0035 * viewZ),
                  max(0.014, 0.0045 * viewZ),
                  max(0.070, 0.022 * viewZ));
}

public float contactHit(float delta, float4 window)
{
    return smoothstep(window.z, 2.0 * window.z, delta)
         * (1.0 - smoothstep(0.6 * window.w, window.w, delta));
}

public float contactStrength(float viewZ, float facing)
{
    return 0.85 * (1.0 - smoothstep(12.0, 18.0, viewZ)) * smoothstep(0.20, 0.45, facing);
}

// Stable across frames and identical for all lights affecting the pixel.
public float contactPhase(float2 pixel)
{
    return 0.25 + 0.5 * frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

[shader("fragment")]
float4 checkLampContact(float4 data : TEXCOORD0) : SV_Target
{
    float4 window = contactWindow(data.x, data.y);
    return float4(contactHit(data.z, window), contactStrength(data.x, data.w),
                  contactPhase(data.yz), window.x + window.y);
}
