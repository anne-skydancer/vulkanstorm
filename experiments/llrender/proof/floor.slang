// SPDX-License-Identifier: GPL-3.0-or-later
// Explicit rows make the same binary32 view, projection and product available
// to the control and the two-step path.
[[vk::binding(0,0)]] StructuredBuffer<float4> rows;

float4 applyRows(uint first, float4 p) {
    return float4(dot(rows[first], p), dot(rows[first+1], p),
                  dot(rows[first+2], p), dot(rows[first+3], p));
}

[shader("vertex")]
float4 combined(float4 vertex : POSITION) : SV_Position {
    return applyRows(8, vertex);
}

[shader("vertex")]
float4 separated(float4 vertex : POSITION) : SV_Position {
    float4 eye = applyRows(0, vertex);
    return applyRows(4, eye);
}

[shader("fragment")]
float4 overlay() : SV_Target {
    // Opaque white with blending disabled. The sheet attenuates destination
    // colour with ZERO, ONE_MINUS_SRC_ALPHA, equivalent to a black tint.
    return float4(1, 1, 1, 0.5);
}
