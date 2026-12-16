#version 460
// vkstorm-slang-sha256: 114b1e1d2e61e8e732f97ca6dc1f4fc85f8e323f422214ea6bbd71eef22797af
layout(row_major) uniform;
layout(row_major) buffer;
layout(binding = 8)
uniform sampler2D sDepth_0;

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
layout(binding = 9)
uniform sampler2D sDiffuse_0;

layout(binding = 10)
uniform sampler2D sNormal_0;

layout(binding = 11)
uniform sampler2D sSpecular_0;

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

const vec3  kVsmPenumbraDisc_0[12] = vec3[](vec3(0.16809999942779541, 0.0, 0.11800000071525574), vec3(-0.21940000355243683, 0.19979999959468842, 0.1111999973654747), vec3(0.0364999994635582, -0.39879998564720154, 0.10300000011920929), vec3(0.36529999971389771, 0.3125, 0.09470000118017197), vec3(-0.54320001602172852, -0.05669999867677689, 0.08680000156164169), vec3(0.42269998788833618, -0.46480000019073486, 0.07970000058412552), vec3(-0.06840000301599503, 0.68809998035430908, 0.07339999824762344), vec3(-0.59479999542236328, -0.45329999923706055, 0.06790000200271606), vec3(0.78519999980926514, 0.11540000140666962, 0.06319999694824219), vec3(-0.62900000810623169, 0.57309997081756592, 0.05930000171065331), vec3(0.14560000598430634, -0.89649999141693115, 0.0560000017285347), vec3(0.73979997634887695, -0.61949998140335083, 0.08680000156164169));
const vec2  kSearchOffsets_0[12] = vec2[](vec2(1.35000002384185791, 1.35000002384185791), vec2(-1.35000002384185791, 1.35000002384185791), vec2(1.35000002384185791, -1.35000002384185791), vec2(-1.35000002384185791, -1.35000002384185791), vec2(4.80000019073486328, 0.0), vec2(-4.80000019073486328, 0.0), vec2(0.0, 4.80000019073486328), vec2(0.0, -4.80000019073486328), vec2(3.40000009536743164, 3.40000009536743164), vec2(-3.40000009536743164, 3.40000009536743164), vec2(3.40000009536743164, -3.40000009536743164), vec2(-3.40000009536743164, -3.40000009536743164));
vec3 reconstructViewPos_0(mat4x4 invProj_0, vec2 uv_0, float depth_0)
{
    vec4 pos_0 = (((vec4(uv_0 * 2.0 - 1.0, depth_0 * 2.0 - 1.0, 1.0)) * (invProj_0)));
    return pos_0.xyz / pos_0.w;
}

bool hasGbufferFlag_0(float flagVal_0, float flagConst_0)
{
    return (abs(flagVal_0 - flagConst_0)) < 0.10000000149011612;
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

SlGBuffer_0 decodeSlGBuffer_0(vec3 posView_1, vec4 diffRaw_0, vec4 normRaw_1, vec4 specRaw_0)
{
    SlGBuffer_0 gb_0;
    bool _S1 = hasGbufferFlag_0(normRaw_1.w, 0.67000001668930054);
    gb_0.isPbr_1 = _S1;
    gb_0.specular_0 = specRaw_0;
    gb_0.surface_0.posView_0 = posView_1;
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

uint computeClusterIndex_0(vec2 uv_1, float viewZ_0, vec4 clusterParams_1)
{
    float _S3 = max(clusterParams_1.x, 0.05000000074505806);
    return min(uint(uv_1.x * 16.0), 15U) + min(uint(uv_1.y * 9.0), 8U) * 16U + min(uint(max(log(max(- viewZ_0, _S3) / _S3) * (24.0 / max(clusterParams_1.z, 0.00009999999747379)), 0.0)), 23U) * 144U;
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
    return pos_1 + normal_0 * (max(scale_0, 0.00400000018998981) * (0.30000001192092896 + 0.64999997615814209 * _S13));
}

vec4 vsmClipPosition_0(VsmLightMeta_0 meta_0, vec3 posView_2)
{
    return meta_0.viewProjCol0_0 * posView_2.x + meta_0.viewProjCol1_0 * posView_2.y + meta_0.viewProjCol2_0 * posView_2.z + meta_0.viewProjCol3_0;
}

bool vsmProject_0(VsmLightMeta_0 meta_1, vec3 pos_2, out vec2 page_0, out float depth_1, out float w_0)
{
    const vec2 _S14 = vec2(0.0);
    page_0 = _S14;
    depth_1 = 0.0;
    vec4 clip_0 = vsmClipPosition_0(meta_1, pos_2);
    w_0 = clip_0.w;
    bool _S15;
    if((meta_1.pagesPerAxis_0) == 0U)
    {
        _S15 = true;
    }
    else
    {
        _S15 = w_0 <= 0.00000999999974738;
    }
    if(_S15)
    {
        return false;
    }
    vec3 uvw_0 = clip_0.xyz / w_0 * 0.5 + 0.5;
    vec2 _S16 = uvw_0.xy;
    if((any(bvec2((lessThan(_S16,vec2(-0.00000999999974738)))))))
    {
        _S15 = true;
    }
    else
    {
        _S15 = (any(bvec2((greaterThan(_S16,vec2(1.00001001358032227))))));
    }
    if(_S15)
    {
        _S15 = true;
    }
    else
    {
        _S15 = (uvw_0.z) <= 0.0;
    }
    if(_S15)
    {
        _S15 = true;
    }
    else
    {
        _S15 = (uvw_0.z) >= 1.0;
    }
    if(_S15)
    {
        return false;
    }
    page_0 = clamp(_S16, _S14, vec2(0.99999994039535522)) * float(meta_1.pagesPerAxis_0);
    depth_1 = uvw_0.z;
    return true;
}

uint vsmPageIndex_0(VsmLightMeta_0 meta_2, uvec2 cell_0)
{
    return meta_2.pageTableBase_0 + cell_0.y * meta_2.pagesPerAxis_0 + cell_0.x;
}

vec2 vsmPageOrigin_0(uint entry_0)
{
    uint phys_0 = entry_0 & 65535U;
    return vec2(float(phys_0 % 64U), float(phys_0 / 64U)) * 128.0;
}

void pbrPunctual_0(vec3 diffuseColor_0, vec3 specularColor_0, float perceptualRoughness_0, float metallic_1, vec3 n_0, vec3 v_0, vec3 l_0, out float nl_0, out vec3 diff_0, out vec3 spec_0)
{
    float _S17 = max(perceptualRoughness_0, 0.0313725508749485);
    float alphaRoughness_0 = _S17 * _S17;
    vec3 h_0 = normalize(l_0 + v_0);
    float NdotL_0 = clamp(dot(n_0, l_0), 0.00100000004749745, 1.0);
    float NdotV_0 = clamp(abs(dot(n_0, v_0)), 0.00100000004749745, 1.0);
    float NdotH_0 = clamp(dot(n_0, h_0), 0.0, 1.0);
    vec3 F_0 = specularColor_0 + (vec3(clamp(max(max(specularColor_0.x, specularColor_0.y), specularColor_0.z) * 25.0, 0.0, 1.0)) - specularColor_0) * pow(clamp(1.0 - clamp(dot(v_0, h_0), 0.0, 1.0), 0.0, 1.0), 5.0);
    float r2_0 = alphaRoughness_0 * alphaRoughness_0;
    float _S18 = 1.0 - r2_0;
    float G_0 = 2.0 * NdotL_0 / (NdotL_0 + sqrt(r2_0 + _S18 * (NdotL_0 * NdotL_0))) * (2.0 * NdotV_0 / (NdotV_0 + sqrt(r2_0 + _S18 * (NdotV_0 * NdotV_0))));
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
in vec2 uv_2;

float vsmFetchVirtualTexel_0(VsmLightMeta_0 _S19, uvec2 _S20, vec2 _S21, vec2 _S22, vec2 _S23, float _S24, float _S25, out vec2 _S26)
{
    vec2 _S27 = _S21 + _S23;
    vec2 _S28 = _S23 - _S22;
    _S26 = _S28;
    bool _S29;
    if((any(bvec2((lessThan(_S23,vec2(0.0)))))))
    {
        _S29 = true;
    }
    else
    {
        _S29 = (any(bvec2((greaterThanEqual(_S23,vec2(_S24))))));
    }
    vec2 sampleTexel_0;
    if(_S29)
    {
        vec2 edge_0 = clamp(_S23, vec2(0.5), vec2(_S24 - 0.5));
        vec2 _S30 = _S21 + edge_0;
        _S26 = edge_0 - _S22;
        ivec2 next_0 = ivec2(_S20) + ivec2(floor(_S23 / _S24));
        if((all(bvec2((greaterThanEqual(next_0,ivec2(0)))))))
        {
            _S29 = (all(bvec2((lessThan(next_0,ivec2(int(_S19.pagesPerAxis_0)))))));
        }
        else
        {
            _S29 = false;
        }
        if(_S29)
        {
            uint entry_1 = bVsmPageTable_0._data[uint(vsmPageIndex_0(_S19, uvec2(next_0)))];
            if((entry_1 & 2147483648U) != 0U)
            {
                vec2 _S31 = vsmPageOrigin_0(entry_1) + fract(_S23 / _S24) * _S24;
                _S26 = _S28;
                sampleTexel_0 = _S31;
            }
            else
            {
                sampleTexel_0 = _S30;
            }
        }
        else
        {
            sampleTexel_0 = _S30;
        }
    }
    else
    {
        sampleTexel_0 = _S27;
    }
    return (textureLod((sVsmAtlas_0), (sampleTexel_0 * _S25), (0.0))).x;
}

float vsmBilinearPcfTap_0(VsmLightMeta_0 _S32, uvec2 _S33, vec2 _S34, vec2 _S35, vec2 _S36, float _S37, vec2 _S38, float _S39, bool _S40, float _S41, float _S42)
{
    vec2 p_0 = _S35 + _S36 - 0.5;
    vec2 baseIdx_0 = floor(p_0);
    vec2 fracUV_0 = p_0 - baseIdx_0;
    vec2 baseTap_0 = baseIdx_0 + 0.5;
    vec4 depths_0;
    vec2 d00_0;
    vec2 d10_0;
    vec2 d01_0;
    vec2 d11_0;
    if(_S40)
    {
        vec4 _S43 = (textureGather((sVsmAtlas_0), ((_S34 + baseTap_0 + 0.5) * _S42), (0)));
        depths_0 = vec4(_S43.w, _S43.z, _S43.x, _S43.y);
        vec2 _S44 = baseTap_0 - _S35;
        d00_0 = _S44;
        d10_0 = _S44 + vec2(1.0, 0.0);
        d01_0 = _S44 + vec2(0.0, 1.0);
        d11_0 = _S44 + vec2(1.0, 1.0);
    }
    else
    {
        float _S45 = vsmFetchVirtualTexel_0(_S32, _S33, _S34, _S35, baseTap_0, _S41, _S42, d00_0);
        depths_0[0] = _S45;
        float _S46 = vsmFetchVirtualTexel_0(_S32, _S33, _S34, _S35, baseTap_0 + vec2(1.0, 0.0), _S41, _S42, d10_0);
        depths_0[1] = _S46;
        float _S47 = vsmFetchVirtualTexel_0(_S32, _S33, _S34, _S35, baseTap_0 + vec2(0.0, 1.0), _S41, _S42, d01_0);
        depths_0[2] = _S47;
        float _S48 = vsmFetchVirtualTexel_0(_S32, _S33, _S34, _S35, baseTap_0 + vec2(1.0, 1.0), _S41, _S42, d11_0);
        depths_0[3] = _S48;
    }
    vec4 vis_0 = step(vec4(_S37 + dot(_S38, d00_0) - _S39 * length(d00_0), _S37 + dot(_S38, d10_0) - _S39 * length(d10_0), _S37 + dot(_S38, d01_0) - _S39 * length(d01_0), _S37 + dot(_S38, d11_0) - _S39 * length(d11_0)), depths_0);
    float _S49 = fracUV_0.x;
    return mix(mix(vis_0.x, vis_0.y, _S49), mix(vis_0.z, vis_0.w, _S49), fracUV_0.y);
}

float sampleVsmView_0(uint _S50, vec3 _S51, float _S52, vec3 _S53)
{
    float ds_0;
    VsmLightMeta_0 meta_3 = bVsmMeta_0._data[uint(_S50)];
    vec2 virtPage_0;
    float depth_2;
    float w_1;
    bool _S54 = vsmProject_0(meta_3, _S51, virtPage_0, depth_2, w_1);
    if(!_S54)
    {
        return 1.0;
    }
    uvec2 _S55 = uvec2(virtPage_0);
    uint pageEntry_0 = bVsmPageTable_0._data[uint(vsmPageIndex_0(meta_3, _S55))];
    if((pageEntry_0 & 2147483648U) == 0U)
    {
        return 1.0;
    }
    vec2 local_0 = fract(virtPage_0) * 128.0;
    vec2 origin_0 = vsmPageOrigin_0(pageEntry_0);
    vec2 center_0 = floor(local_0) + 0.5;
    vec2 centerTexel_0 = origin_0 + center_0;
    float _S56 = max(meta_3.clipParams_0.x, 0.00999999977648258);
    float _S57 = max(meta_3.clipParams_0.y, _S56 + 0.5);
    float _S58 = max(meta_3.clipParams_0.z, 128.0);
    float _S59 = _S56 * _S57;
    float _S60 = _S57 - _S56;
    float c1_0 = _S59 / _S60;
    float zTex_0 = c1_0 / max(w_1 * _S58, 0.00100000004749745);
    vec2 slope_0 = clamp((meta_3.viewProjCol0_0.xy * _S53.x + meta_3.viewProjCol1_0.xy * _S53.y + meta_3.viewProjCol2_0.xy * _S53.z) * (2.0 * c1_0 / _S58), vec2(-32.0 * zTex_0), vec2(32.0 * zTex_0));
    float slopeMag_0 = abs(slope_0.x) + abs(slope_0.y);
    bool hasPlane_0 = (any(bvec3((notEqual(_S53,vec3(0.0))))));
    float grazingFactor_0 = _S52 / max(1.0 - _S52 * _S52 + 0.10000000149011612, 0.10000000149011612);
    float zBias_0;
    if(hasPlane_0)
    {
        zBias_0 = clamp(1.14999997615814209 * zTex_0 + 0.34999999403953552 * slopeMag_0, 3.00000010611256585e-06, 0.01999999955296516);
    }
    else
    {
        zBias_0 = clamp((1.75 + 2.25 * grazingFactor_0) * zTex_0, 0.00000999999974738, 0.01999999955296516);
    }
    float slopePad_0;
    if(hasPlane_0)
    {
        slopePad_0 = 0.15999999642372131 * slopeMag_0;
    }
    else
    {
        slopePad_0 = 1.10000002384185791 * zTex_0 * (1.0 + 0.5 * grazingFactor_0);
    }
    float refBase_0 = depth_2 - zBias_0;
    bool _S61;
    if((all(bvec2((greaterThanEqual(local_0,vec2(6.0)))))))
    {
        _S61 = (all(bvec2((lessThanEqual(local_0,vec2(122.0))))));
    }
    else
    {
        _S61 = false;
    }
    float d0_0 = (textureLod((sVsmAtlas_0), (centerTexel_0 * 0.0001220703125), (0.0))).x;
    vec2 dc_0 = center_0 - local_0;
    bool _S62;
    if(d0_0 < 0.99999898672103882)
    {
        _S62 = (refBase_0 + dot(slope_0, dc_0) - slopePad_0 * length(dc_0)) > d0_0;
    }
    else
    {
        _S62 = false;
    }
    float blockerWSum_0;
    float blockerCount_0;
    if(_S62)
    {
        blockerWSum_0 = _S59 / max(_S57 - d0_0 * _S60, 0.00009999999747379);
        blockerCount_0 = 1.0;
    }
    else
    {
        blockerWSum_0 = 0.0;
        blockerCount_0 = 0.0;
    }
    int s_1 = 0;
    for(;;)
    {
        if(s_1 < 12)
        {
        }
        else
        {
            break;
        }
        vec2 tap_0 = floor(local_0 + kSearchOffsets_0[s_1]) + 0.5;
        vec2 dTap_0;
        if(_S61)
        {
            float _S63 = (textureLod((sVsmAtlas_0), ((origin_0 + tap_0) * 0.0001220703125), (0.0))).x;
            dTap_0 = tap_0 - local_0;
            ds_0 = _S63;
        }
        else
        {
            float _S64 = vsmFetchVirtualTexel_0(meta_3, _S55, origin_0, local_0, tap_0, 128.0, 0.0001220703125, dTap_0);
            ds_0 = _S64;
        }
        if(ds_0 < 0.99999898672103882)
        {
            _S62 = (refBase_0 + dot(slope_0, dTap_0) - slopePad_0 * length(dTap_0)) > ds_0;
        }
        else
        {
            _S62 = false;
        }
        if(_S62)
        {
            float blockerCount_1 = blockerCount_0 + 1.0;
            blockerWSum_0 = blockerWSum_0 + _S59 / max(_S57 - ds_0 * _S60, 0.00009999999747379);
            blockerCount_0 = blockerCount_1;
        }
        s_1 = s_1 + 1;
    }
    if(blockerCount_0 == 0.0)
    {
        return 1.0;
    }
    float avgBlockerW_0 = blockerWSum_0 / blockerCount_0;
    float filterRadius_0 = clamp(1.10000002384185791 + clamp(0.02400000020861626 + 0.00219999998807907 * _S57, 0.02400000020861626, 0.05999999865889549) * max(w_1 - avgBlockerW_0, 0.0) / max(avgBlockerW_0, _S56) / max(2.0 * w_1 / _S58, 0.00009999999747379), 1.10000002384185791, 3.84999990463256836);
    if(blockerCount_0 >= 13.0)
    {
        _S62 = filterRadius_0 <= 3.09999990463256836;
    }
    else
    {
        _S62 = false;
    }
    if(_S62)
    {
        return 0.0;
    }
    int k_0 = 0;
    ds_0 = 0.0;
    for(;;)
    {
        if(k_0 < 12)
        {
        }
        else
        {
            break;
        }
        float _S65 = kVsmPenumbraDisc_0[k_0].z;
        float _S66 = vsmBilinearPcfTap_0(meta_3, _S55, origin_0, local_0, kVsmPenumbraDisc_0[k_0].xy * filterRadius_0, refBase_0, slope_0, slopePad_0, _S61, 128.0, 0.0001220703125);
        float lit_0 = ds_0 + _S65 * _S66;
        k_0 = k_0 + 1;
        ds_0 = lit_0;
    }
    return clamp(ds_0, 0.0, 1.0);
}

float sampleVsmPointShadow_0(GpuLight_0 _S67, vec3 _S68, vec3 _S69, vec3 _S70, vec3 _S71, mat4x4 _S72)
{
    bool _S73;
    if((_S67.shadowViewBase_0) < 0)
    {
        _S73 = true;
    }
    else
    {
        _S73 = (_S67.shadowViewCount_0) < 6;
    }
    if(_S73)
    {
        return 1.0;
    }
    uint _S74 = uint(_S67.shadowViewBase_0);
    float sinTheta_1;
    vec3 posOff_0 = vsmReceiver_0(_S68, _S69, _S70, bVsmMeta_0._data[uint(_S74)].clipParams_0.w, sinTheta_1);
    vec3 deltaView_0 = posOff_0 - _S67.posViewRadius_0.xyz;
    float distanceToPlane_0 = - dot(_S71, deltaView_0);
    vec3 plane_0;
    if(distanceToPlane_0 > 0.00009999999747379)
    {
        plane_0 = _S71 / distanceToPlane_0;
    }
    else
    {
        plane_0 = vec3(0.0);
    }
    float _S75 = sampleVsmView_0(_S74 + uint(pickCubeFace_0((((vec4(deltaView_0, 0.0)) * (_S72))).xyz)), posOff_0, sinTheta_1, plane_0);
    return _S75;
}

void main()
{
    float shadow_0;
    float depth_3 = (textureLod((sDepth_0), (uv_2), (0.0))).x;
    vec3 posView_3 = reconstructViewPos_0(uView_0.invProjMatrix_0, uv_2, depth_3);
    vec3 dxPos_0 = dFdx(posView_3);
    vec3 dyPos_0 = dFdy(posView_3);
    vec3 plane_1 = cross(dxPos_0, dyPos_0);
    if(depth_3 >= 1.0)
    {
        entryPointParam_fsMain_0 = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    SlGBuffer_0 gb_1 = decodeSlGBuffer_0(posView_3, (textureLod((sDiffuse_0), (uv_2), (0.0))), (textureLod((sNormal_0), (uv_2), (0.0))), (textureLod((sSpecular_0), (uv_2), (0.0))));
    ClusterCell_0 cell_1 = bClusterGrid_0._data[uint(computeClusterIndex_0(uv_2, gb_1.surface_0.posView_0.z, uView_0.clusterParams_0))];
    if((cell_1.count_0) == 0U)
    {
        entryPointParam_fsMain_0 = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float planeLenSq_0 = dot(plane_1, plane_1);
    float _S76 = max(dot(dxPos_0, dxPos_0), dot(dyPos_0, dyPos_0));
    float _S77 = max(dot(gb_1.surface_0.posView_0, gb_1.surface_0.posView_0), 0.25);
    bool _S78;
    if(planeLenSq_0 > 9.99999968265522539e-21)
    {
        _S78 = _S76 < (0.05999999865889549 * _S77);
    }
    else
    {
        _S78 = false;
    }
    vec3 plane_2;
    if(_S78)
    {
        vec3 plane_3 = plane_1 * (inversesqrt((planeLenSq_0)));
        if((dot(plane_3, gb_1.surface_0.posView_0)) > 0.0)
        {
            plane_2 = - plane_3;
        }
        else
        {
            plane_2 = plane_3;
        }
        if(!((dot(plane_2, gb_1.surface_0.normalView_0)) > 0.15000000596046448))
        {
            plane_2 = vec3(0.0);
        }
    }
    else
    {
        plane_2 = vec3(0.0);
    }
    vec3 v_1 = normalize(- gb_1.surface_0.posView_0);
    float _S79 = max(dot(gb_1.surface_0.normalView_0, v_1), 0.00009999999747379);
    vec3 _S80;
    if(gb_1.isPbr_1)
    {
        _S80 = vec3(0.0);
    }
    else
    {
        _S80 = srgbToLinear_0(gb_1.surface_0.albedo_0);
    }
    vec3 _S81;
    if(gb_1.isPbr_1)
    {
        _S81 = vec3(0.0);
    }
    else
    {
        _S81 = srgbToLinear_0(gb_1.specular_0.xyz);
    }
    float _S82 = gb_1.specular_0.w;
    const vec3 _S83 = vec3(0.0);
    uint i_0 = 0U;
    vec3 finalColor_0 = _S83;
    for(;;)
    {
        if(i_0 < (cell_1.count_0))
        {
        }
        else
        {
            break;
        }
        GpuLight_0 gpuLight_1 = bLights_0._data[uint(bClusterIndices_0._data[uint(cell_1.offset_0 + i_0)])];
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
            float _S84 = sampleVsmPointShadow_0(gpuLight_1, gb_1.surface_0.posView_0, gb_1.surface_0.normalView_0, ls_0.dir_0, plane_2, uView_0.viewToWorld_0);
            if(_S84 <= 0.00100000004749745)
            {
                finalColor_1 = finalColor_0;
                i_0 = i_0 + 1U;
                finalColor_0 = finalColor_1;
                continue;
            }
            shadow_0 = _S84;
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
            finalColor_1 = finalColor_0 + intensity_0 * clamp(nlPbr_0 * (diffPunc_0 + specPunc_0), _S83, vec3(10.0));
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
            vec3 _S85 = ls_0.radiance_0 * shadow_0;
            vec3 finalColor_2 = finalColor_0 + _S85 * nl_1 * _S80;
            if(_S82 > 0.0)
            {
                vec3 h_1 = normalize(ls_0.dir_0 + v_1);
                float nh_0 = dot(gb_1.surface_0.normalView_0, h_1);
                if(nh_0 > 0.0)
                {
                    float _S86 = max(dot(v_1, h_1), 0.00009999999747379);
                    float gtDenom_0 = 2.0 * nh_0;
                    finalColor_1 = finalColor_2 + _S85 * min(nl_1 * 6.0, 1.0) * ((pow(clamp(1.0 - _S86, 0.0, 1.0), 5.0) * 0.40000000596046448 + 0.5) * (textureLod((sLightFunc_0), (vec2(nh_0, _S82)), (0.0))).x * max(0.0, min(gtDenom_0 * _S79 / _S86, gtDenom_0 * nl_1 / _S86)) / max(nh_0 * nl_1, 0.00009999999747379)) * _S81;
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
    entryPointParam_fsMain_0 = vec4(max(finalColor_0 * shadow_0, _S83), 0.0);
    return;
}
