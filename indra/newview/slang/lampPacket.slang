// SPDX-License-Identifier: GPL-3.0-or-later
// Eight 3-bit cube corners or six compact layer addresses. All 24 bits
// survive a numeric conversion to float, including 0 and the maximum.
public uint lampIndex(float packed, uint slot)
{
    return (uint(packed) >> (3u * slot)) & 7u;
}

public float3 lampCorner(float fan, uint vertex)
{
    uint corner = lampIndex(fan, vertex);
    return float3((corner & 4u) != 0 ? 1 : -1,
                  (corner & 2u) != 0 ? 1 : -1,
                  (corner & 1u) != 0 ? 1 : -1);
}

// The generator extracts these functions for the boxed vertex and the
// shadow receiver. The validation driver ships on neither draw path.
[shader("fragment")]
float4 checkLampPacket(float4 data : TEXCOORD0) : SV_Target
{
    return float4(lampCorner(data.x, uint(data.y)), float(lampIndex(data.z, uint(data.w))));
}
