// SPDX-License-Identifier: GPL-3.0-or-later
// The ordinary alpha helpers stay bit-identical. Only the mesh input ABI
// remaps a draw-local primitive number to its original face triangle.
#include "coverage.slang"

[shader("fragment")]
int validateMeshCoverage(float opacity : TEXCOORD0,
                         nointerpolation uint2 meshTriangleOrigin : TEXCOORD1,
                         uint primitive : SV_PrimitiveID, float4 p : SV_Position) : SV_Target
{
    uint source = meshTriangleOrigin.x + (primitive - meshTriangleOrigin.y);
    return alpha_stochastic_mask(opacity, source, p.xy);
}
