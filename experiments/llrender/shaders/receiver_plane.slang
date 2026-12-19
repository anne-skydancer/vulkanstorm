// SPDX-License-Identifier: GPL-3.0-or-later
// A shadow texel at grazing incidence can be far in front of the centre
// receiver even on a bare wall. Preserve the actual plane on the lit side.
// Suppress unstable estimates within about 2.6 degrees of a tangent.
public float2 solidSlope(float2 raw, float cosine)
{
    return raw * smoothstep(0.0, 0.045, cosine);
}

// At most a disc radius plus the diagonal of one bilinear quad. Bound
// geometric extrapolation near a silhouette. This is a cap on per-tap
// plane correction, never a constant offset from the whole receiver.
public float solidLimit(float2 slope, float radius, float width, float zTex, float original)
{
    float rise = min(length(slope) / width, 24.0 * zTex);
    return max(original, rise * (radius + 1.414214));
}
