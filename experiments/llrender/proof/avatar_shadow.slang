// SPDX-License-Identifier: GPL-3.0-or-later
// A shadow index buffer selects a subset of the current skinned positions.
// No previous-frame vertex, visibility, camera distance or beauty LOD input.
public struct Projection {
    public float4 origin;
    public float4 right;
    public float4 up;
    public float4 front;
};

public float4 castAvatar(float3 position, Projection face) {
    float3 ray = position - face.origin.xyz;
    float d = dot(face.front.xyz,ray);
    float n = face.origin.w, f = face.front.w;
    return float4(dot(face.right.xyz,ray), dot(face.up.xyz,ray), n*(f-d)/(f-n), d);
}

// A completed composite is keyed to the exact fixed page snapshot plus
// the current caster set / pose revision (including removals).
public bool currentComposite(uint4 source, uint4 fixedPage, uint2 outputPage,
                             uint pose, uint capacity) {
    return all(source==fixedPage) && outputPage.y==pose && outputPage.x<capacity;
}
