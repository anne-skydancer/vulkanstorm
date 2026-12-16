#version 460
// vkstorm-slang-sha256: 5071f98fcd95b9c393edf57a0ad0bf4f8359e20ea69e8248bba119e306287beb
layout(row_major) uniform;
layout(row_major) buffer;
layout(binding = 8)
uniform sampler2D sDepth_0;

layout(binding = 9)
uniform sampler2D sDiffuse_0;

layout(binding = 10)
uniform sampler2D sNormal_0;

layout(binding = 11)
uniform sampler2D sSpecular_0;

struct PerViewUBO_0
{
    mat4x4 viewMatrix_0;
    mat4x4 projMatrix_0;
    mat4x4 invProjMatrix_0;
    mat4x4 viewToWorld_0;
    vec4 cameraPos_0;
    vec4 viewport_0;
    vec4 clusterParams_0;
    vec4 sunDir_0;
    vec4 sunRadiance_0;
    vec4 moonDir_0;
    vec4 moonRadiance_0;
    uint lightCount_0;
    uint frameIndex_0;
    uint flags_0;
    uint pad0_0;
};

layout(binding = 0)
layout(std140) uniform block_PerViewUBO_0
{
    mat4x4 viewMatrix_0;
    mat4x4 projMatrix_0;
    mat4x4 invProjMatrix_0;
    mat4x4 viewToWorld_0;
    vec4 cameraPos_0;
    vec4 viewport_0;
    vec4 clusterParams_0;
    vec4 sunDir_0;
    vec4 sunRadiance_0;
    vec4 moonDir_0;
    vec4 moonRadiance_0;
    uint lightCount_0;
    uint frameIndex_0;
    uint flags_0;
    uint pad0_0;
}uView_0;
struct ClusterCell_0
{
    uint offset_0;
    uint count_0;
};

layout(std430, binding = 2) readonly buffer StructuredBuffer_ClusterCell_t_0 {
    ClusterCell_0 _data[];
} bClusterGrid_0;
layout(std430, binding = 3) readonly buffer StructuredBuffer_uint_t_0 {
    uint _data[];
} bClusterIndices_0;
struct GpuLight_0
{
    vec4 posViewRadius_0;
    vec4 colorFalloff_0;
    vec4 dirCosOuter_0;
    vec4 spotParams_0;
    int lightType_0;
    int shadowViewBase_0;
    int shadowViewCount_0;
    int projectorTexId_0;
};

layout(std430, binding = 1) readonly buffer StructuredBuffer_GpuLight_t_0 {
    GpuLight_0 _data[];
} bLights_0;
layout(binding = 12)
uniform sampler2D sLightFunc_0;

bool hasGbufferFlag_0(float flagVal_0, float flagConst_0)
{
    return (abs(flagVal_0 - flagConst_0)) < 0.10000000149011612;
}

vec3 reconstructViewPos_0(mat4x4 invProj_0, vec2 uv_0, float depth_0)
{
    vec4 pos_0 = (((vec4(uv_0 * 2.0 - 1.0, depth_0 * 2.0 - 1.0, 1.0)) * (invProj_0)));
    return pos_0.xyz / pos_0.w;
}

vec3 decodeSlNormal_0(vec4 normRaw_0)
{
    vec2 fenc_0 = normRaw_0.xy * 4.0 - 2.0;
    float f_0 = dot(fenc_0, fenc_0);
    return normalize(vec3(fenc_0 * sqrt(max(1.0 - f_0 * 0.25, 0.0)), 1.0 - f_0 * 0.5));
}

struct SurfaceData_0
{
    vec3 posView_0;
    vec3 normalView_0;
    vec3 albedo_0;
    float roughness_0;
    float metallic_0;
    float isPbr_0;
};

struct SlGBuffer_0
{
    SurfaceData_0 surface_0;
    vec4 specular_0;
    bool isPbr_1;
};

SlGBuffer_0 decodeSlGBuffer_0(mat4x4 invProj_1, vec2 uv_1, float depth_1, vec4 diffRaw_0, vec4 normRaw_1, vec4 specRaw_0)
{
    SlGBuffer_0 gb_0;
    bool _S1 = hasGbufferFlag_0(normRaw_1.w, 0.67000001668930054);
    gb_0.isPbr_1 = _S1;
    gb_0.specular_0 = specRaw_0;
    gb_0.surface_0.posView_0 = reconstructViewPos_0(invProj_1, uv_1, depth_1);
    gb_0.surface_0.normalView_0 = decodeSlNormal_0(normRaw_1);
    gb_0.surface_0.albedo_0 = diffRaw_0.xyz;
    float _S2;
    if(_S1)
    {
        _S2 = clamp(specRaw_0.y, 0.03999999910593033, 1.0);
    }
    else
    {
        _S2 = 0.5;
    }
    gb_0.surface_0.roughness_0 = _S2;
    if(gb_0.isPbr_1)
    {
        _S2 = clamp(specRaw_0.z, 0.0, 1.0);
    }
    else
    {
        _S2 = 0.0;
    }
    gb_0.surface_0.metallic_0 = _S2;
    if(gb_0.isPbr_1)
    {
        _S2 = 1.0;
    }
    else
    {
        _S2 = 0.0;
    }
    gb_0.surface_0.isPbr_0 = _S2;
    return gb_0;
}

uint computeClusterIndex_0(vec2 uv_2, float viewZ_0)
{
    float _S3 = max(uView_0.clusterParams_0.x, 0.05000000074505806);
    return min(uint(uv_2.x * 16.0), 15U) + min(uint(uv_2.y * 9.0), 8U) * 16U + min(uint(max(log(max(- viewZ_0, _S3) / _S3) * (24.0 / max(uView_0.clusterParams_0.z, 0.00009999999747379)), 0.0)), 23U) * 144U;
}

vec3 srgbToLinear_0(vec3 c_0)
{
    vec3 lo_0 = c_0 / 12.92000007629394531;
    vec3 hi_0 = pow(max((c_0 + 0.05499999970197678) / 1.0549999475479126, vec3(0.0)), vec3(2.40000009536743164));
    float _S4;
    if((c_0.x) <= 0.04044999927282333)
    {
        _S4 = lo_0.x;
    }
    else
    {
        _S4 = hi_0.x;
    }
    float _S5;
    if((c_0.y) <= 0.04044999927282333)
    {
        _S5 = lo_0.y;
    }
    else
    {
        _S5 = hi_0.y;
    }
    float _S6;
    if((c_0.z) <= 0.04044999927282333)
    {
        _S6 = lo_0.z;
    }
    else
    {
        _S6 = hi_0.z;
    }
    return vec3(_S4, _S5, _S6);
}

struct PointLight_0
{
    GpuLight_0 data_0;
};

PointLight_0 PointLight_x24init_0(GpuLight_0 gpuLight_0)
{
    PointLight_0 _S7;
    _S7.data_0 = gpuLight_0;
    return _S7;
}

float calcSlDistanceAttenuation_0(float distance_0, float falloff_0)
{
    float dist_atten_0 = 1.0 - clamp((distance_0 + falloff_0) / (1.0 + falloff_0), 0.0, 1.0);
    return dist_atten_0 * dist_atten_0 * 2.0;
}

int pickCubeFace_0(vec3 d_0)
{
    vec3 a_0 = abs(d_0);
    float _S8 = a_0.z;
    float _S9 = a_0.x;
    bool _S10;
    if(_S8 >= _S9)
    {
        _S10 = _S8 >= (a_0.y);
    }
    else
    {
        _S10 = false;
    }
    int _S11;
    if(_S10)
    {
        if((d_0.z) <= 0.0)
        {
            _S11 = 0;
        }
        else
        {
            _S11 = 5;
        }
        return _S11;
    }
    if(_S9 >= (a_0.y))
    {
        if((d_0.x) >= 0.0)
        {
            _S11 = 1;
        }
        else
        {
            _S11 = 2;
        }
        return _S11;
    }
    if((d_0.y) >= 0.0)
    {
        _S11 = 3;
    }
    else
    {
        _S11 = 4;
    }
    return _S11;
}

struct LightSample_0
{
    vec3 dir_0;
    vec3 radiance_0;
    float dist_0;
    int shadowViewId_0;
    float emitterSize_0;
    float ambiance_0;
    bool valid_0;
};

LightSample_0 PointLight_evaluate_0(PointLight_0 this_0, SurfaceData_0 surface_1)
{
    LightSample_0 s_0;
    vec3 lv_0 = this_0.data_0.posViewRadius_0.xyz - surface_1.posView_0;
    float dist_1 = length(lv_0);
    float radius_0 = this_0.data_0.posViewRadius_0.w;
    bool _S12;
    if(dist_1 >= radius_0)
    {
        _S12 = true;
    }
    else
    {
        _S12 = dist_1 <= 0.00009999999747379;
    }
    if(_S12)
    {
        s_0.dir_0 = vec3(0.0, 0.0, 1.0);
        s_0.radiance_0 = vec3(0.0);
        s_0.dist_0 = dist_1;
        s_0.shadowViewId_0 = -1;
        s_0.emitterSize_0 = 0.0;
        s_0.ambiance_0 = 0.0;
        s_0.valid_0 = false;
        return s_0;
    }
    vec3 dir_1 = lv_0 / dist_1;
    float atten_0 = calcSlDistanceAttenuation_0(dist_1 / radius_0, this_0.data_0.colorFalloff_0.w);
    if((this_0.data_0.shadowViewBase_0) >= 0)
    {
        _S12 = (this_0.data_0.shadowViewCount_0) >= 6;
    }
    else
    {
        _S12 = false;
    }
    int face_0;
    if(_S12)
    {
        face_0 = pickCubeFace_0(- dir_1);
    }
    else
    {
        face_0 = -1;
    }
    s_0.dir_0 = dir_1;
    s_0.radiance_0 = this_0.data_0.colorFalloff_0.xyz * atten_0;
    s_0.dist_0 = dist_1;
    if(face_0 >= 0)
    {
        face_0 = this_0.data_0.shadowViewBase_0 + face_0;
    }
    else
    {
        face_0 = -1;
    }
    s_0.shadowViewId_0 = face_0;
    s_0.emitterSize_0 = this_0.data_0.spotParams_0.y;
    s_0.ambiance_0 = 0.0;
    if((dot(surface_1.normalView_0, dir_1)) > 0.0)
    {
        _S12 = atten_0 > 0.0;
    }
    else
    {
        _S12 = false;
    }
    s_0.valid_0 = _S12;
    return s_0;
}

vec3 fresnelSchlick_0(float cosTheta_0, vec3 f0_0)
{
    float x_0 = clamp(1.0 - cosTheta_0, 0.0, 1.0);
    float x2_0 = x_0 * x_0;
    return f0_0 + (1.0 - f0_0) * (x2_0 * x2_0 * x_0);
}

float distributionGgx_0(float ndoth_0, float a2_0)
{
    float denom_0 = ndoth_0 * ndoth_0 * (a2_0 - 1.0) + 1.0;
    return a2_0 / max(3.14159274101257324 * denom_0 * denom_0, 0.00000999999974738);
}

float geometrySmith_0(float ndotv_0, float ndotl_0, float roughness_1)
{
    float r_0 = roughness_1 + 1.0;
    float k_0 = r_0 * r_0 * 0.125;
    float _S13 = 1.0 - k_0;
    return ndotv_0 / (ndotv_0 * _S13 + k_0) * (ndotl_0 / (ndotl_0 * _S13 + k_0));
}

vec3 shadeDirect_0(SurfaceData_0 surface_2, LightSample_0 light_0, vec3 shadowRgb_0)
{
    if(!light_0.valid_0)
    {
        return vec3(0.0);
    }
    vec3 v_0 = normalize(- surface_2.posView_0);
    float _S14 = max(dot(surface_2.normalView_0, light_0.dir_0), 0.0);
    bool _S15;
    if(_S14 <= 0.0)
    {
        _S15 = (light_0.ambiance_0) <= 0.0;
    }
    else
    {
        _S15 = false;
    }
    if(_S15)
    {
        return vec3(0.0);
    }
    vec3 incident_0 = light_0.radiance_0 * shadowRgb_0;
    if((surface_2.isPbr_0) < 0.5)
    {
        return surface_2.albedo_0 * 0.31830987334251404 * incident_0 * max(_S14, light_0.ambiance_0);
    }
    float _S16 = max(dot(surface_2.normalView_0, v_0), 0.00009999999747379);
    vec3 h_0 = normalize(light_0.dir_0 + v_0);
    float rough_0 = clamp(surface_2.roughness_0, 0.03999999910593033, 1.0);
    float a_1 = rough_0 * rough_0;
    vec3 F_0 = fresnelSchlick_0(max(dot(v_0, h_0), 0.0), mix(vec3(0.03999999910593033), surface_2.albedo_0, vec3(surface_2.metallic_0)));
    float _S17 = max(_S14, 0.00009999999747379);
    return ((vec3(1.0) - F_0) * (1.0 - surface_2.metallic_0) * surface_2.albedo_0 * 0.31830987334251404 + distributionGgx_0(max(dot(surface_2.normalView_0, h_0), 0.0), a_1 * a_1) * geometrySmith_0(_S16, _S17, rough_0) * F_0 / max(4.0 * _S16 * _S17, 0.00009999999747379)) * incident_0 * max(_S14, light_0.ambiance_0 * 0.25);
}

layout(location = 0)
out vec4 entryPointParam_fsMain_0;

layout(location = 0)
in vec2 uv_3;

void main()
{
    float depth_2 = (textureLod((sDepth_0), (uv_3), (0.0))).x;
    if(depth_2 >= 1.0)
    {
        entryPointParam_fsMain_0 = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    SlGBuffer_0 gb_1 = decodeSlGBuffer_0(uView_0.invProjMatrix_0, uv_3, depth_2, (textureLod((sDiffuse_0), (uv_3), (0.0))), (textureLod((sNormal_0), (uv_3), (0.0))), (textureLod((sSpecular_0), (uv_3), (0.0))));
    ClusterCell_0 cell_0 = bClusterGrid_0._data[uint(computeClusterIndex_0(uv_3, gb_1.surface_0.posView_0.z))];
    if((cell_0.count_0) == 0U)
    {
        entryPointParam_fsMain_0 = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    vec3 v_1 = normalize(- gb_1.surface_0.posView_0);
    float _S18 = max(dot(gb_1.surface_0.normalView_0, v_1), 0.00009999999747379);
    vec3 _S19;
    if(gb_1.isPbr_1)
    {
        _S19 = vec3(0.0);
    }
    else
    {
        _S19 = srgbToLinear_0(gb_1.surface_0.albedo_0);
    }
    vec3 _S20;
    if(gb_1.isPbr_1)
    {
        _S20 = vec3(0.0);
    }
    else
    {
        _S20 = srgbToLinear_0(gb_1.specular_0.xyz);
    }
    float _S21 = gb_1.specular_0.w;
    const vec3 _S22 = vec3(0.0);
    uint i_0 = 0U;
    vec3 finalColor_0 = _S22;
    for(;;)
    {
        if(i_0 < (cell_0.count_0))
        {
        }
        else
        {
            break;
        }
        LightSample_0 ls_0 = PointLight_evaluate_0(PointLight_x24init_0(bLights_0._data[uint(bClusterIndices_0._data[uint(cell_0.offset_0 + i_0)])]), gb_1.surface_0);
        vec3 finalColor_1;
        if(!ls_0.valid_0)
        {
            finalColor_1 = finalColor_0;
            i_0 = i_0 + 1U;
            finalColor_0 = finalColor_1;
            continue;
        }
        if(gb_1.isPbr_1)
        {
            LightSample_0 scaled_0 = ls_0;
            vec3 _S23 = ls_0.radiance_0 * 3.25;
            scaled_0.radiance_0 = _S23;
            finalColor_1 = finalColor_0 + clamp(shadeDirect_0(gb_1.surface_0, scaled_0, vec3(1.0)), _S22, vec3(10.0) * _S23);
        }
        else
        {
            float nl_0 = dot(gb_1.surface_0.normalView_0, ls_0.dir_0);
            if(nl_0 <= 0.0)
            {
                finalColor_1 = finalColor_0;
                i_0 = i_0 + 1U;
                finalColor_0 = finalColor_1;
                continue;
            }
            vec3 finalColor_2 = finalColor_0 + ls_0.radiance_0 * nl_0 * _S19;
            if(_S21 > 0.0)
            {
                vec3 h_1 = normalize(ls_0.dir_0 + v_1);
                float nh_0 = dot(gb_1.surface_0.normalView_0, h_1);
                if(nh_0 > 0.0)
                {
                    float _S24 = max(dot(v_1, h_1), 0.00009999999747379);
                    float gtDenom_0 = 2.0 * nh_0;
                    finalColor_1 = finalColor_2 + ls_0.radiance_0 * min(nl_0 * 6.0, 1.0) * ((pow(clamp(1.0 - _S24, 0.0, 1.0), 5.0) * 0.40000000596046448 + 0.5) * (textureLod((sLightFunc_0), (vec2(nh_0, _S21)), (0.0))).x * max(0.0, min(gtDenom_0 * _S18 / _S24, gtDenom_0 * nl_0 / _S24)) / max(nh_0 * nl_0, 0.00009999999747379)) * _S20;
                }
                else
                {
                    finalColor_1 = finalColor_2;
                }
            }
            else
            {
                finalColor_1 = finalColor_2;
            }
        }
        i_0 = i_0 + 1U;
        finalColor_0 = finalColor_1;
    }
    float finalScale_0;
    if(((uView_0.flags_0) & 1U) != 0U)
    {
        finalScale_0 = 0.89999997615814209;
    }
    else
    {
        finalScale_0 = 1.0;
    }
    entryPointParam_fsMain_0 = vec4(max(finalColor_0 * finalScale_0, _S22), 0.0);
    return;
}
