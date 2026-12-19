// SPDX-License-Identifier: GPL-3.0-or-later
// Two independent affine steps. Each has one multiply and one add.
// The only arithmetic in this fixture contributes to SV_Position.
struct Inputs {
    float4 vertex : POSITION;
    float4 viewScale : TEXCOORD0;
    float4 viewOffset : TEXCOORD1;
    float4 clipScale : TEXCOORD2;
    float4 clipOffset : TEXCOORD3;
};

[shader("vertex")]
precise float4 returned(Inputs p) : SV_Position {
    precise float4 eye = p.vertex * p.viewScale + p.viewOffset;
    return eye * p.clipScale + p.clipOffset;
}

struct Output {
    precise float4 clip : SV_Position;
};

[shader("vertex")]
Output member(Inputs p) {
    precise float4 eye = p.vertex * p.viewScale + p.viewOffset;
    Output result;
    result.clip = eye * p.clipScale + p.clipOffset;
    return result;
}

[shader("vertex")]
float4 local(Inputs p) : SV_Position {
    precise float4 eye = p.vertex * p.viewScale + p.viewOffset;
    precise float4 clip = eye * p.clipScale + p.clipOffset;
    return clip;
}
