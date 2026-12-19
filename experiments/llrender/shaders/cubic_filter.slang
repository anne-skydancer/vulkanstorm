// SPDX-License-Identifier: GPL-3.0-or-later
module cubic_filter;
// The build checks these arithmetic functions against the accepted viewer
// sources without importing the proof programs' descriptor bindings.
public float gentleOnset(float shadow) {
    float t = saturate(shadow*8);
    return shadow*t*(2-t);
}


public float4 proxyWeights(float t) {
    float s=1-t;
    return float4(s*s*s,4-6*t*t+3*t*t*t,4-6*s*s+3*s*s*s,t*t*t)/6;
}

// GLSL gather components are NW, NE, SE, SW. Compare before filtering.
public float proxyQuad(uint4 taps, float2 wx, float2 wy, float axial, float farZ) {
    uint4 p=taps.wzxy;
    float4 a=float4(p & 4095u)*(farZ/4095.0);
    float4 b=float4((p>>12) & 4095u)*(farZ/4095.0);
    float4 ca=float4((p>>24) & 15u);
    float4 cb=float4(p>>28);
    float bias=max(.012,farZ/4095.0);
    float4 occlusion=ca*smoothstep(bias,bias+.035,axial-a)+
                     cb*smoothstep(bias,bias+.035,axial-b);
    return dot(occlusion,wx.xyxy*wy.xxyy)*.125;
}
