#version 460
// vkstorm-slang-sha256: b4a47c35b8023220de3f04abfb114efc84f432aea7392461640c1f25d0db1ce8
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
struct VsmLightMeta_0
{
    vec4 viewProjCol0_0;
    vec4 viewProjCol1_0;
    vec4 viewProjCol2_0;
    vec4 viewProjCol3_0;
    vec4 clipParams_0;
    uint pageTableBase_0;
    uint pagesPerAxis_0;
    uint flags_1;
    uint pad0_1;
};

layout(std430, binding = 4) readonly buffer StructuredBuffer_VsmLightMeta_t_0 {
    VsmLightMeta_0 _data[];
} bVsmMeta_0;
layout(std430, binding = 5) readonly buffer StructuredBuffer_uint_t_1 {
    uint _data[];
} bVsmPageTable_0;
layout(binding = 13)
uniform sampler2D sVsmAtlas_0;

layout(binding = 12)
uniform sampler2D sLightFunc_0;

const vec2  kVsmPcfDisc_0[8] = vec2[](vec2(0.3535534143447876, 0.0), vec2(-0.45154449343681335, 0.41365170478820801), vec2(0.06911610066890717, -0.78754252195358276), vec2(0.56914228200912476, 0.74234551191329956), vec2(-0.92112541198730469, -0.16293460130691528), vec2(0.87256050109863281, -0.55505162477493286), vec2(-0.2918550968170166, 1.0856860876083374), vec2(-0.55660158395767212, -1.07170212268829346));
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

vec3 vsmReceiver_0(vec3 pos_1, vec3 normal_0, vec3 lightDir_0, float scale_0, out float sinTheta_0)
{
    float ndotl_0 = clamp(dot(normal_0, lightDir_0), 0.0, 1.0);
    float _S13 = sqrt(max(0.0, 1.0 - ndotl_0 * ndotl_0));
    sinTheta_0 = _S13;
    return pos_1 + normal_0 * (max(scale_0, 0.00400000018998981) * (0.34999999403953552 + 0.64999997615814209 * _S13));
}

vec4 vsmClipPosition_0(VsmLightMeta_0 meta_0, vec3 posView_1)
{
    return meta_0.viewProjCol0_0 * posView_1.x + meta_0.viewProjCol1_0 * posView_1.y + meta_0.viewProjCol2_0 * posView_1.z + meta_0.viewProjCol3_0;
}

float vsmIGN_0(vec2 p_0)
{
    return fract(52.98291778564453125 * fract(0.06711056083440781 * p_0.x + 0.00583714991807938 * p_0.y));
}

void pbrPunctual_0(vec3 diffuseColor_0, vec3 specularColor_0, float perceptualRoughness_0, float metallic_1, vec3 n_0, vec3 v_0, vec3 l_0, out float nl_0, out vec3 diff_0, out vec3 spec_0)
{
    float _S14 = max(perceptualRoughness_0, 0.0313725508749485);
    float alphaRoughness_0 = _S14 * _S14;
    vec3 h_0 = normalize(l_0 + v_0);
    float NdotL_0 = clamp(dot(n_0, l_0), 0.00100000004749745, 1.0);
    float NdotV_0 = clamp(abs(dot(n_0, v_0)), 0.00100000004749745, 1.0);
    float NdotH_0 = clamp(dot(n_0, h_0), 0.0, 1.0);
    vec3 F_0 = specularColor_0 + (vec3(clamp(max(max(specularColor_0.x, specularColor_0.y), specularColor_0.z) * 25.0, 0.0, 1.0)) - specularColor_0) * pow(clamp(1.0 - clamp(dot(v_0, h_0), 0.0, 1.0), 0.0, 1.0), 5.0);
    float r2_0 = alphaRoughness_0 * alphaRoughness_0;
    float _S15 = 1.0 - r2_0;
    float G_0 = 2.0 * NdotL_0 / (NdotL_0 + sqrt(r2_0 + _S15 * (NdotL_0 * NdotL_0))) * (2.0 * NdotV_0 / (NdotV_0 + sqrt(r2_0 + _S15 * (NdotV_0 * NdotV_0))));
    float f_1 = (NdotH_0 * r2_0 - NdotH_0) * NdotH_0 + 1.0;
    float D_0 = r2_0 / (3.14159274101257324 * f_1 * f_1);
    nl_0 = NdotL_0;
    diff_0 = (vec3(1.0) - F_0) * (diffuseColor_0 / 3.14159274101257324);
    spec_0 = F_0 * G_0 * D_0 / (4.0 * NdotL_0 * NdotV_0);
    return;
}

layout(location = 0)
out vec4 entryPointParam_fsMain_0;

layout(location = 0)
in vec2 uv_3;

float sampleVsmView_0(uint _S16, vec3 _S17, float _S18, vec2 _S19)
{
    VsmLightMeta_0 meta_1 = bVsmMeta_0._data[uint(_S16)];
    if((meta_1.pagesPerAxis_0) == 0U)
    {
        return 1.0;
    }
    vec4 clip_0 = vsmClipPosition_0(meta_1, _S17);
    float _S20 = clip_0.w;
    if(_S20 <= 0.00000999999974738)
    {
        return 1.0;
    }
    vec3 uvw_0 = clip_0.xyz / _S20 * 0.5 + 0.5;
    vec2 _S21 = uvw_0.xy;
    bool _S22;
    if((any(bvec2((lessThan(_S21,vec2(-0.00000999999974738)))))))
    {
        _S22 = true;
    }
    else
    {
        _S22 = (any(bvec2((greaterThan(_S21,vec2(1.00001001358032227))))));
    }
    if(_S22)
    {
        _S22 = true;
    }
    else
    {
        _S22 = (uvw_0.z) <= 0.0;
    }
    if(_S22)
    {
        _S22 = true;
    }
    else
    {
        _S22 = (uvw_0.z) >= 1.0;
    }
    if(_S22)
    {
        return 1.0;
    }
    vec2 virtPage_0 = clamp(_S21, vec2(0.0), vec2(0.99999994039535522)) * float(meta_1.pagesPerAxis_0);
    uint _S23 = meta_1.pagesPerAxis_0 - 1U;
    uint pageEntry_0 = bVsmPageTable_0._data[uint(meta_1.pageTableBase_0 + min(uint(floor(virtPage_0.y)), _S23) * meta_1.pagesPerAxis_0 + min(uint(floor(virtPage_0.x)), _S23))];
    if((pageEntry_0 & 2147483648U) == 0U)
    {
        return 1.0;
    }
    uint physIdx_0 = pageEntry_0 & 65535U;
    vec2 pageOrigin_0 = vec2(float((physIdx_0 & 31U) * 128U), float(physIdx_0 / 32U * 128U));
    vec2 pageMin_0 = pageOrigin_0 + vec2(0.5, 0.5);
    vec2 pageMax_0 = pageOrigin_0 + vec2(127.5, 127.5);
    vec2 centerTexel_0 = clamp(pageOrigin_0 + fract(virtPage_0) * 128.0, pageMin_0, pageMax_0);
    float _S24 = max(meta_1.clipParams_0.x, 0.00999999977648258);
    float _S25 = max(meta_1.clipParams_0.y, _S24 + 0.5);
    float refZ_0 = uvw_0.z - clamp((1.20000004768371582 + 1.5 * _S18) * (_S24 * _S25 / (_S25 - _S24) / max(_S20 * max(meta_1.clipParams_0.z, 128.0), 0.00100000004749745)), 0.00000999999974738, 0.00249999994412065);
    float lit_0;
    if(refZ_0 <= ((textureLod((sVsmAtlas_0), (centerTexel_0 * 0.000244140625), (0.0))).x))
    {
        lit_0 = 1.0;
    }
    else
    {
        lit_0 = 0.0;
    }
    float ang_0 = vsmIGN_0(_S19) * 6.28318548202514648;
    float _S26 = cos(ang_0);
    float _S27 = sin(ang_0);
    int k_0 = 0;
    for(;;)
    {
        if(k_0 < 8)
        {
        }
        else
        {
            break;
        }
        float _S28 = kVsmPcfDisc_0[k_0].x;
        float _S29 = kVsmPcfDisc_0[k_0].y;
        float _S30;
        if(refZ_0 <= ((textureLod((sVsmAtlas_0), (clamp(centerTexel_0 + vec2(_S26 * _S28 - _S27 * _S29, _S27 * _S28 + _S26 * _S29) * 1.35000002384185791, pageMin_0, pageMax_0) * 0.000244140625), (0.0))).x))
        {
            _S30 = 1.0;
        }
        else
        {
            _S30 = 0.0;
        }
        float lit_1 = lit_0 + _S30;
        k_0 = k_0 + 1;
        lit_0 = lit_1;
    }
    return lit_0 * 0.1111111119389534;
}

float sampleVsmPointShadow_0(GpuLight_0 _S31, vec3 _S32, vec3 _S33, vec3 _S34, vec2 _S35, mat4x4 _S36)
{
    bool _S37;
    if((_S31.shadowViewBase_0) < 0)
    {
        _S37 = true;
    }
    else
    {
        _S37 = (_S31.shadowViewCount_0) < 6;
    }
    if(_S37)
    {
        return 1.0;
    }
    uint _S38 = uint(_S31.shadowViewBase_0);
    float sinTheta_1;
    vec3 posOff_0 = vsmReceiver_0(_S32, _S33, _S34, bVsmMeta_0._data[uint(_S38)].clipParams_0.w, sinTheta_1);
    return sampleVsmView_0(_S38 + uint(pickCubeFace_0((((vec4(posOff_0 - _S31.posViewRadius_0.xyz, 0.0)) * (_S36))).xyz)), posOff_0, sinTheta_1, _S35);
}

void main()
{
    float shadow_0;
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
    float _S39 = max(dot(gb_1.surface_0.normalView_0, v_1), 0.00009999999747379);
    vec3 _S40;
    if(gb_1.isPbr_1)
    {
        _S40 = vec3(0.0);
    }
    else
    {
        _S40 = srgbToLinear_0(gb_1.surface_0.albedo_0);
    }
    vec3 _S41;
    if(gb_1.isPbr_1)
    {
        _S41 = vec3(0.0);
    }
    else
    {
        _S41 = srgbToLinear_0(gb_1.specular_0.xyz);
    }
    float _S42 = gb_1.specular_0.w;
    const vec3 _S43 = vec3(0.0);
    uint i_0 = 0U;
    vec3 finalColor_0 = _S43;
    for(;;)
    {
        if(i_0 < (cell_0.count_0))
        {
        }
        else
        {
            break;
        }
        GpuLight_0 gpuLight_1 = bLights_0._data[uint(bClusterIndices_0._data[uint(cell_0.offset_0 + i_0)])];
        LightSample_0 ls_0 = PointLight_evaluate_0(PointLight_x24init_0(gpuLight_1), gb_1.surface_0);
        vec3 finalColor_1;
        if(!ls_0.valid_0)
        {
            finalColor_1 = finalColor_0;
            i_0 = i_0 + 1U;
            finalColor_0 = finalColor_1;
            continue;
        }
        if((gpuLight_1.shadowViewBase_0) >= 0)
        {
            float _S44 = sampleVsmPointShadow_0(gpuLight_1, gb_1.surface_0.posView_0, gb_1.surface_0.normalView_0, ls_0.dir_0, gl_FragCoord.xy, uView_0.viewToWorld_0);
            if(_S44 <= 0.00100000004749745)
            {
                finalColor_1 = finalColor_0;
                i_0 = i_0 + 1U;
                finalColor_0 = finalColor_1;
                continue;
            }
            shadow_0 = _S44;
        }
        else
        {
            shadow_0 = 1.0;
        }
        if(gb_1.isPbr_1)
        {
            const vec3 f0_0 = vec3(0.03999999910593033);
            vec3 intensity_0 = ls_0.radiance_0 * 3.25 * shadow_0;
            float nlPbr_0;
            vec3 diffPunc_0;
            vec3 specPunc_0;
            pbrPunctual_0(gb_1.surface_0.albedo_0 * (vec3(1.0) - f0_0) * (1.0 - gb_1.surface_0.metallic_0), mix(f0_0, gb_1.surface_0.albedo_0, vec3(gb_1.surface_0.metallic_0)), gb_1.surface_0.roughness_0, gb_1.surface_0.metallic_0, gb_1.surface_0.normalView_0, v_1, ls_0.dir_0, nlPbr_0, diffPunc_0, specPunc_0);
            finalColor_1 = finalColor_0 + intensity_0 * clamp(nlPbr_0 * (diffPunc_0 + specPunc_0), _S43, vec3(10.0));
        }
        else
        {
            float nl_1 = dot(gb_1.surface_0.normalView_0, ls_0.dir_0);
            if(nl_1 <= 0.0)
            {
                finalColor_1 = finalColor_0;
                i_0 = i_0 + 1U;
                finalColor_0 = finalColor_1;
                continue;
            }
            vec3 _S45 = ls_0.radiance_0 * shadow_0;
            vec3 finalColor_2 = finalColor_0 + _S45 * nl_1 * _S40;
            if(_S42 > 0.0)
            {
                vec3 h_1 = normalize(ls_0.dir_0 + v_1);
                float nh_0 = dot(gb_1.surface_0.normalView_0, h_1);
                if(nh_0 > 0.0)
                {
                    float _S46 = max(dot(v_1, h_1), 0.00009999999747379);
                    float gtDenom_0 = 2.0 * nh_0;
                    finalColor_1 = finalColor_2 + _S45 * min(nl_1 * 6.0, 1.0) * ((pow(clamp(1.0 - _S46, 0.0, 1.0), 5.0) * 0.40000000596046448 + 0.5) * (textureLod((sLightFunc_0), (vec2(nh_0, _S42)), (0.0))).x * max(0.0, min(gtDenom_0 * _S39 / _S46, gtDenom_0 * nl_1 / _S46)) / max(nh_0 * nl_1, 0.00009999999747379)) * _S41;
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
    if(((uView_0.flags_0) & 1U) != 0U)
    {
        shadow_0 = 0.89999997615814209;
    }
    else
    {
        shadow_0 = 1.0;
    }
    entryPointParam_fsMain_0 = vec4(max(finalColor_0 * shadow_0, _S43), 0.0);
    return;
}
