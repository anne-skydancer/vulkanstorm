// SPDX-License-Identifier: GPL-3.0-or-later
// Sky surfaces set the skip-atmosphere flag to zero. On four-attachment
// pipelines only the emissive attachment receives their radiance.
struct SkySurface
{
    float4 albedo : SV_Target0;
    float4 specular : SV_Target1;
    float4 normal : SV_Target2;
#ifdef HAS_EMISSIVE
    float4 emissive : SV_Target3;
#endif
};

SkySurface packSky(float4 value, float up)
{
    SkySurface target;
    target.specular = 0;
    target.normal = float4(0, up, 0, 0);
#ifdef HAS_EMISSIVE
    target.albedo = 0;
    target.emissive = value;
#else
    target.albedo = value;
#endif
    return target;
}
