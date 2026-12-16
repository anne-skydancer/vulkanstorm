#version 460
// vkstorm-slang-sha256: 18ffcb9e0f4538324cf2f0a8376115066efe2fc8a0100327900e6d167437c54c
layout(row_major) uniform;
layout(row_major) buffer;
layout(binding = 8)
uniform sampler2D sGbufDepth_0;

layout(binding = 9)
uniform sampler2D sGbufAlbedo_0;

layout(binding = 10)
uniform sampler2D sGbufNormal_0;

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

layout(binding = 13)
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
struct ProjectorLight_0
{
    GpuLight_0 data_0;
};

struct SurfaceData_0
{
    vec3 posView_0;
    vec3 normalView_0;
    vec3 albedo_0;
    float roughness_0;
    float metallic_0;
    float isPbr_0;
};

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

float calcSlDistanceAttenuation_0(float distance_0, float falloff_0)
{
    float dist_atten_0 = 1.0 - clamp((distance_0 + falloff_0) / (1.0 + falloff_0), 0.0, 1.0);
    return dist_atten_0 * dist_atten_0 * 2.0;
}

LightSample_0 ProjectorLight_evaluate_0(ProjectorLight_0 this_0, SurfaceData_0 surface_0)
{
    LightSample_0 s_0;
    vec3 lv_0 = this_0.data_0.posViewRadius_0.xyz - surface_0.posView_0;
    float dist_1 = length(lv_0);
    float radius_0 = this_0.data_0.posViewRadius_0.w;
    bool _S1;
    if(dist_1 >= radius_0)
    {
        _S1 = true;
    }
    else
    {
        _S1 = dist_1 <= 0.00009999999747379;
    }
    if(_S1)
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
    if((dot(- dir_1, this_0.data_0.dirCosOuter_0.xyz)) < (this_0.data_0.dirCosOuter_0.w))
    {
        s_0.dir_0 = dir_1;
        s_0.radiance_0 = vec3(0.0);
        s_0.dist_0 = dist_1;
        s_0.shadowViewId_0 = -1;
        s_0.emitterSize_0 = 0.0;
        s_0.ambiance_0 = 0.0;
        s_0.valid_0 = false;
        return s_0;
    }
    float atten_0 = calcSlDistanceAttenuation_0(dist_1 / radius_0, this_0.data_0.colorFalloff_0.w);
    s_0.dir_0 = dir_1;
    s_0.radiance_0 = this_0.data_0.colorFalloff_0.xyz * atten_0;
    s_0.dist_0 = dist_1;
    s_0.shadowViewId_0 = this_0.data_0.shadowViewBase_0;
    s_0.emitterSize_0 = this_0.data_0.spotParams_0.y;
    s_0.ambiance_0 = this_0.data_0.spotParams_0.x;
    if(atten_0 > 0.0)
    {
        if((dot(surface_0.normalView_0, dir_1)) > 0.0)
        {
            _S1 = true;
        }
        else
        {
            _S1 = (s_0.ambiance_0) > 0.0;
        }
    }
    else
    {
        _S1 = false;
    }
    s_0.valid_0 = _S1;
    return s_0;
}

void pbrPunctual_0(vec3 diffuseColor_0, vec3 specularColor_0, float perceptualRoughness_0, float metallic_1, vec3 n_0, vec3 v_0, vec3 l_0, out float nl_0, out vec3 diff_0, out vec3 spec_0)
{
    float _S2 = max(perceptualRoughness_0, 0.0313725508749485);
    float alphaRoughness_0 = _S2 * _S2;
    vec3 h_0 = normalize(l_0 + v_0);
    float NdotL_0 = clamp(dot(n_0, l_0), 0.00100000004749745, 1.0);
    float NdotV_0 = clamp(abs(dot(n_0, v_0)), 0.00100000004749745, 1.0);
    float NdotH_0 = clamp(dot(n_0, h_0), 0.0, 1.0);
    vec3 F_0 = specularColor_0 + (vec3(clamp(max(max(specularColor_0.x, specularColor_0.y), specularColor_0.z) * 25.0, 0.0, 1.0)) - specularColor_0) * pow(clamp(1.0 - clamp(dot(v_0, h_0), 0.0, 1.0), 0.0, 1.0), 5.0);
    float r2_0 = alphaRoughness_0 * alphaRoughness_0;
    float _S3 = 1.0 - r2_0;
    float G_0 = 2.0 * NdotL_0 / (NdotL_0 + sqrt(r2_0 + _S3 * (NdotL_0 * NdotL_0))) * (2.0 * NdotV_0 / (NdotV_0 + sqrt(r2_0 + _S3 * (NdotV_0 * NdotV_0))));
    float f_0 = (NdotH_0 * r2_0 - NdotH_0) * NdotH_0 + 1.0;
    float D_0 = r2_0 / (3.14159274101257324 * f_0 * f_0);
    nl_0 = NdotL_0;
    diff_0 = (vec3(1.0) - F_0) * (diffuseColor_0 / 3.14159274101257324);
    spec_0 = F_0 * G_0 * D_0 / (4.0 * NdotL_0 * NdotV_0);
    return;
}

vec3 shadeDirect_0(SurfaceData_0 surface_1, LightSample_0 light_0, vec3 shadowRgb_0)
{
    if(!light_0.valid_0)
    {
        return vec3(0.0);
    }
    vec3 v_1 = normalize(- surface_1.posView_0);
    float _S4 = max(dot(surface_1.normalView_0, light_0.dir_0), 0.0);
    bool _S5;
    if(_S4 <= 0.0)
    {
        _S5 = (light_0.ambiance_0) <= 0.0;
    }
    else
    {
        _S5 = false;
    }
    if(_S5)
    {
        return vec3(0.0);
    }
    vec3 incident_0 = light_0.radiance_0 * shadowRgb_0;
    if((surface_1.isPbr_0) < 0.5)
    {
        return surface_1.albedo_0 * 0.31830987334251404 * incident_0 * max(_S4, light_0.ambiance_0);
    }
    const vec3 f0_0 = vec3(0.03999999910593033);
    float nl_1;
    vec3 diffPunc_0;
    vec3 specPunc_0;
    pbrPunctual_0(surface_1.albedo_0 * (vec3(1.0) - f0_0) * (1.0 - surface_1.metallic_0), mix(f0_0, surface_1.albedo_0, vec3(surface_1.metallic_0)), surface_1.roughness_0, surface_1.metallic_0, surface_1.normalView_0, v_1, light_0.dir_0, nl_1, diffPunc_0, specPunc_0);
    return incident_0 * clamp(nl_1 * (diffPunc_0 + specPunc_0), vec3(0.0), vec3(10.0));
}

vec3 evaluateLight_0(ProjectorLight_0 light_1, SurfaceData_0 surface_2)
{
    return shadeDirect_0(surface_2, ProjectorLight_evaluate_0(light_1, surface_2), vec3(1.0));
}

struct PointLight_0
{
    GpuLight_0 data_1;
};

int pickCubeFace_0(vec3 d_0)
{
    vec3 a_0 = abs(d_0);
    float _S6 = a_0.z;
    float _S7 = a_0.x;
    bool _S8;
    if(_S6 >= _S7)
    {
        _S8 = _S6 >= (a_0.y);
    }
    else
    {
        _S8 = false;
    }
    int _S9;
    if(_S8)
    {
        if((d_0.z) <= 0.0)
        {
            _S9 = 0;
        }
        else
        {
            _S9 = 5;
        }
        return _S9;
    }
    if(_S7 >= (a_0.y))
    {
        if((d_0.x) >= 0.0)
        {
            _S9 = 1;
        }
        else
        {
            _S9 = 2;
        }
        return _S9;
    }
    if((d_0.y) >= 0.0)
    {
        _S9 = 3;
    }
    else
    {
        _S9 = 4;
    }
    return _S9;
}

LightSample_0 PointLight_evaluate_0(PointLight_0 this_1, SurfaceData_0 surface_3)
{
    LightSample_0 s_1;
    vec3 lv_1 = this_1.data_1.posViewRadius_0.xyz - surface_3.posView_0;
    float dist_2 = length(lv_1);
    float radius_1 = this_1.data_1.posViewRadius_0.w;
    bool _S10;
    if(dist_2 >= radius_1)
    {
        _S10 = true;
    }
    else
    {
        _S10 = dist_2 <= 0.00009999999747379;
    }
    if(_S10)
    {
        s_1.dir_0 = vec3(0.0, 0.0, 1.0);
        s_1.radiance_0 = vec3(0.0);
        s_1.dist_0 = dist_2;
        s_1.shadowViewId_0 = -1;
        s_1.emitterSize_0 = 0.0;
        s_1.ambiance_0 = 0.0;
        s_1.valid_0 = false;
        return s_1;
    }
    vec3 dir_2 = lv_1 / dist_2;
    float atten_1 = calcSlDistanceAttenuation_0(dist_2 / radius_1, this_1.data_1.colorFalloff_0.w);
    if((this_1.data_1.shadowViewBase_0) >= 0)
    {
        _S10 = (this_1.data_1.shadowViewCount_0) >= 6;
    }
    else
    {
        _S10 = false;
    }
    int face_0;
    if(_S10)
    {
        face_0 = pickCubeFace_0(- dir_2);
    }
    else
    {
        face_0 = -1;
    }
    s_1.dir_0 = dir_2;
    s_1.radiance_0 = this_1.data_1.colorFalloff_0.xyz * atten_1;
    s_1.dist_0 = dist_2;
    if(face_0 >= 0)
    {
        face_0 = this_1.data_1.shadowViewBase_0 + face_0;
    }
    else
    {
        face_0 = -1;
    }
    s_1.shadowViewId_0 = face_0;
    s_1.emitterSize_0 = this_1.data_1.spotParams_0.y;
    s_1.ambiance_0 = 0.0;
    if((dot(surface_3.normalView_0, dir_2)) > 0.0)
    {
        _S10 = atten_1 > 0.0;
    }
    else
    {
        _S10 = false;
    }
    s_1.valid_0 = _S10;
    return s_1;
}

vec3 evaluateLight_1(PointLight_0 light_2, SurfaceData_0 surface_4)
{
    return shadeDirect_0(surface_4, PointLight_evaluate_0(light_2, surface_4), vec3(1.0));
}

struct MoonLight_0
{
    vec3 dirView_0;
    vec3 radiance_1;
    float angularRadius_0;
    int shadowViewBase_1;
};

LightSample_0 MoonLight_evaluate_0(MoonLight_0 this_2, SurfaceData_0 surface_5)
{
    LightSample_0 s_2;
    s_2.dir_0 = this_2.dirView_0;
    s_2.radiance_0 = this_2.radiance_1;
    s_2.dist_0 = 1.0e+06;
    s_2.shadowViewId_0 = this_2.shadowViewBase_1;
    s_2.emitterSize_0 = this_2.angularRadius_0;
    s_2.ambiance_0 = 0.0;
    bool _S11;
    if((dot(surface_5.normalView_0, this_2.dirView_0)) > 0.0)
    {
        _S11 = (max(this_2.radiance_1.x, max(this_2.radiance_1.y, this_2.radiance_1.z))) > 0.00000999999974738;
    }
    else
    {
        _S11 = false;
    }
    s_2.valid_0 = _S11;
    return s_2;
}

vec3 evaluateLight_2(MoonLight_0 light_3, SurfaceData_0 surface_6)
{
    return shadeDirect_0(surface_6, MoonLight_evaluate_0(light_3, surface_6), vec3(1.0));
}

struct SunLight_0
{
    vec3 dirView_1;
    vec3 radiance_2;
    float angularRadius_1;
    int shadowViewBase_2;
};

LightSample_0 SunLight_evaluate_0(SunLight_0 this_3, SurfaceData_0 surface_7)
{
    LightSample_0 s_3;
    s_3.dir_0 = this_3.dirView_1;
    s_3.radiance_0 = this_3.radiance_2;
    s_3.dist_0 = 1.0e+06;
    s_3.shadowViewId_0 = this_3.shadowViewBase_2;
    s_3.emitterSize_0 = this_3.angularRadius_1;
    s_3.ambiance_0 = 0.0;
    bool _S12;
    if((dot(surface_7.normalView_0, this_3.dirView_1)) > 0.0)
    {
        _S12 = (max(this_3.radiance_2.x, max(this_3.radiance_2.y, this_3.radiance_2.z))) > 0.00000999999974738;
    }
    else
    {
        _S12 = false;
    }
    s_3.valid_0 = _S12;
    return s_3;
}

vec3 evaluateLight_3(SunLight_0 light_4, SurfaceData_0 surface_8)
{
    return shadeDirect_0(surface_8, SunLight_evaluate_0(light_4, surface_8), vec3(1.0));
}

vec3 reconstructViewPos_0(vec2 uv_0, float depth_0)
{
    vec4 view_0 = (((vec4(uv_0 * 2.0 - 1.0, depth_0 * 2.0 - 1.0, 1.0)) * (uView_0.invProjMatrix_0)));
    return view_0.xyz / view_0.w;
}

uint computeClusterIndex_0(vec2 uv_1, float viewZ_0)
{
    float _S13 = max(uView_0.clusterParams_0.x, 0.05000000074505806);
    return min(uint(uv_1.x * 16.0), 15U) + min(uint(uv_1.y * 9.0), 8U) * 16U + min(uint(max(log(max(- viewZ_0, _S13) / _S13) * (24.0 / max(uView_0.clusterParams_0.z, 0.00009999999747379)), 0.0)), 23U) * 144U;
}

PointLight_0 PointLight_x24init_0(GpuLight_0 gpuLight_0)
{
    PointLight_0 _S14;
    _S14.data_1 = gpuLight_0;
    return _S14;
}

ProjectorLight_0 ProjectorLight_x24init_0(GpuLight_0 gpuLight_1)
{
    ProjectorLight_0 _S15;
    _S15.data_0 = gpuLight_1;
    return _S15;
}

layout(location = 0)
out vec4 entryPointParam_fsMain_0;

layout(location = 0)
in vec2 uv_2;

SunLight_0 SunLight_x24init_0()
{
    SunLight_0 _S16;
    _S16.dirView_1 = normalize(uView_0.sunDir_0.xyz);
    _S16.angularRadius_1 = uView_0.sunDir_0.w;
    _S16.radiance_2 = uView_0.sunRadiance_0.xyz;
    _S16.shadowViewBase_2 = int(uView_0.sunRadiance_0.w);
    return _S16;
}

MoonLight_0 MoonLight_x24init_0()
{
    MoonLight_0 _S17;
    _S17.dirView_0 = normalize(uView_0.moonDir_0.xyz);
    _S17.angularRadius_0 = uView_0.moonDir_0.w;
    _S17.radiance_1 = uView_0.moonRadiance_0.xyz;
    _S17.shadowViewBase_1 = int(uView_0.moonRadiance_0.w);
    return _S17;
}

void main()
{
    float depth_1 = (textureLod((sGbufDepth_0), (uv_2), (0.0))).x;
    if(depth_1 >= 1.0)
    {
        entryPointParam_fsMain_0 = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec4 albedoRough_0 = (textureLod((sGbufAlbedo_0), (uv_2), (0.0)));
    vec4 normMetal_0 = (textureLod((sGbufNormal_0), (uv_2), (0.0)));
    SurfaceData_0 surface_9;
    vec3 _S18 = reconstructViewPos_0(uv_2, depth_1);
    surface_9.posView_0 = _S18;
    surface_9.normalView_0 = normalize(normMetal_0.xyz * 2.0 - 1.0);
    surface_9.albedo_0 = albedoRough_0.xyz;
    surface_9.roughness_0 = clamp(albedoRough_0.w, 0.03999999910593033, 1.0);
    surface_9.metallic_0 = clamp(normMetal_0.w, 0.0, 1.0);
    surface_9.isPbr_0 = 1.0;
    vec3 total_0 = evaluateLight_3(SunLight_x24init_0(), surface_9) + evaluateLight_2(MoonLight_x24init_0(), surface_9);
    ClusterCell_0 _S19 = bClusterGrid_0._data[uint(computeClusterIndex_0(uv_2, _S18.z))];
    uint i_0 = 0U;
    vec3 total_1 = total_0;
    for(;;)
    {
        if(i_0 < (_S19.count_0))
        {
        }
        else
        {
            break;
        }
        GpuLight_0 gpuLight_2 = bLights_0._data[uint(bClusterIndices_0._data[uint(_S19.offset_0 + i_0)])];
        if((gpuLight_2.lightType_0) == 0)
        {
            total_1 = total_1 + evaluateLight_1(PointLight_x24init_0(gpuLight_2), surface_9);
        }
        else
        {
            total_1 = total_1 + evaluateLight_0(ProjectorLight_x24init_0(gpuLight_2), surface_9);
        }
        i_0 = i_0 + 1U;
    }
    entryPointParam_fsMain_0 = vec4(total_1, 1.0);
    return;
}
