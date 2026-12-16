#version 460
// vkstorm-slang-sha256: dd76e64e89a5825e1943479557119d9d23edaa84c424679e3be39ed44ad831d1
layout(row_major) uniform;
layout(row_major) buffer;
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
layout(binding = 8)
uniform sampler2D tGBufDepth_0;

layout(binding = 10)
uniform sampler2D tGBufNormal_0;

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
layout(std430, binding = 6) buffer StructuredBuffer_uint_t_1 {
    uint _data[];
} bVsmPageReq_0;
vec3 decodeSlNormal_0(vec4 normRaw_0)
{
    vec2 fenc_0 = normRaw_0.xy * 4.0 - 2.0;
    float f_0 = dot(fenc_0, fenc_0);
    return normalize(vec3(fenc_0 * sqrt(max(1.0 - f_0 * 0.25, 0.0)), 1.0 - f_0 * 0.5));
}

vec3 reconstructViewPos_0(mat4x4 invProj_0, vec2 uv_0, float depth_0)
{
    vec4 pos_0 = (((vec4(uv_0 * 2.0 - 1.0, depth_0 * 2.0 - 1.0, 1.0)) * (invProj_0)));
    return pos_0.xyz / pos_0.w;
}

uint computeClusterIndex_0(vec2 uv_1, float viewZ_0)
{
    float _S1 = max(uView_0.clusterParams_0.x, 0.05000000074505806);
    return (min(uint(max(log(max(- viewZ_0, _S1) / _S1) * (1.0 / max(uView_0.clusterParams_0.z, 0.00009999999747379)) * uView_0.clusterParams_0.w, 0.0)), 23U) * 9U + min(uint(uv_1.y * 9.0), 8U)) * 16U + min(uint(uv_1.x * 16.0), 15U);
}

vec3 vsmReceiver_0(vec3 pos_1, vec3 normal_0, vec3 lightDir_0, float scale_0, out float sinTheta_0)
{
    float ndotl_0 = clamp(dot(normal_0, lightDir_0), 0.0, 1.0);
    float _S2 = sqrt(max(0.0, 1.0 - ndotl_0 * ndotl_0));
    sinTheta_0 = _S2;
    return pos_1 + normal_0 * (max(scale_0, 0.00400000018998981) * (0.34999999403953552 + 0.64999997615814209 * _S2));
}

int pickCubeFace_0(vec3 d_0)
{
    vec3 a_0 = abs(d_0);
    float _S3 = a_0.z;
    float _S4 = a_0.x;
    bool _S5;
    if(_S3 >= _S4)
    {
        _S5 = _S3 >= (a_0.y);
    }
    else
    {
        _S5 = false;
    }
    int _S6;
    if(_S5)
    {
        if((d_0.z) <= 0.0)
        {
            _S6 = 0;
        }
        else
        {
            _S6 = 5;
        }
        return _S6;
    }
    if(_S4 >= (a_0.y))
    {
        if((d_0.x) >= 0.0)
        {
            _S6 = 1;
        }
        else
        {
            _S6 = 2;
        }
        return _S6;
    }
    if((d_0.y) >= 0.0)
    {
        _S6 = 3;
    }
    else
    {
        _S6 = 4;
    }
    return _S6;
}

vec4 vsmClipPosition_0(VsmLightMeta_0 meta_0, vec3 posView_0)
{
    return meta_0.viewProjCol0_0 * posView_0.x + meta_0.viewProjCol1_0 * posView_0.y + meta_0.viewProjCol2_0 * posView_0.z + meta_0.viewProjCol3_0;
}

void markViewPage_0(uint viewIdx_0, vec3 posView_1)
{
    VsmLightMeta_0 meta_1 = bVsmMeta_0._data[uint(viewIdx_0)];
    if((meta_1.pagesPerAxis_0) == 0U)
    {
        return;
    }
    vec4 clip_0 = vsmClipPosition_0(meta_1, posView_1);
    float _S7 = clip_0.w;
    if(_S7 <= 0.00000999999974738)
    {
        return;
    }
    vec3 _S8 = clip_0.xyz / _S7 * 0.5 + 0.5;
    vec3 uvw_0 = _S8;
    bool _S9;
    if((any(bvec2((lessThan(_S8.xy,vec2(-0.00000999999974738)))))))
    {
        _S9 = true;
    }
    else
    {
        _S9 = (any(bvec2((greaterThan(uvw_0.xy,vec2(1.00001001358032227))))));
    }
    if(_S9)
    {
        _S9 = true;
    }
    else
    {
        _S9 = (uvw_0.z) <= 0.0;
    }
    if(_S9)
    {
        _S9 = true;
    }
    else
    {
        _S9 = (uvw_0.z) >= 1.0;
    }
    if(_S9)
    {
        return;
    }
    uvw_0.xy = clamp(uvw_0.xy, vec2(0.0), vec2(0.99999994039535522));
    float pagesF_0 = float(meta_1.pagesPerAxis_0);
    uint _S10 = meta_1.pagesPerAxis_0 - 1U;
    uint _S11 = atomicOr(bVsmPageReq_0._data[uint(meta_1.pageTableBase_0 + min(uint(floor(uvw_0.y * pagesF_0)), _S10) * meta_1.pagesPerAxis_0 + min(uint(floor(uvw_0.x * pagesF_0)), _S10))], 1U);
    return;
}

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main()
{
    vec2 px_0 = vec2(gl_GlobalInvocationID.xy * 2U) + vec2(0.5, 0.5);
    bool _S12;
    if((px_0.x) >= (uView_0.viewport_0.x))
    {
        _S12 = true;
    }
    else
    {
        _S12 = (px_0.y) >= (uView_0.viewport_0.y);
    }
    if(_S12)
    {
        return;
    }
    vec2 uv_2 = px_0 * uView_0.viewport_0.zw;
    float depth_1 = (textureLod((tGBufDepth_0), (uv_2), (0.0))).x;
    if(depth_1 >= 0.99999898672103882)
    {
        return;
    }
    vec3 _S13 = decodeSlNormal_0((textureLod((tGBufNormal_0), (uv_2), (0.0))));
    vec3 posView_2 = reconstructViewPos_0(uView_0.invProjMatrix_0, uv_2, depth_1);
    ClusterCell_0 _S14 = bClusterGrid_0._data[uint(computeClusterIndex_0(uv_2, posView_2.z))];
    uint i_0 = 0U;
    for(;;)
    {
        if(i_0 < (_S14.count_0))
        {
        }
        else
        {
            break;
        }
        GpuLight_0 gpuLight_0 = bLights_0._data[uint(bClusterIndices_0._data[uint(_S14.offset_0 + i_0)])];
        if((gpuLight_0.shadowViewBase_0) < 0)
        {
            _S12 = true;
        }
        else
        {
            _S12 = (gpuLight_0.shadowViewCount_0) <= 0;
        }
        if(_S12)
        {
            i_0 = i_0 + 1U;
            continue;
        }
        vec3 _S15 = gpuLight_0.posViewRadius_0.xyz;
        vec3 toLight_0 = _S15 - posView_2;
        float radius_0 = gpuLight_0.posViewRadius_0.w;
        float _S16 = dot(toLight_0, toLight_0);
        if(_S16 >= (radius_0 * radius_0))
        {
            i_0 = i_0 + 1U;
            continue;
        }
        bool _S17;
        if((gpuLight_0.lightType_0) == 0)
        {
            _S17 = (gpuLight_0.shadowViewCount_0) >= 6;
        }
        else
        {
            _S17 = false;
        }
        if(_S17)
        {
            uint _S18 = uint(gpuLight_0.shadowViewBase_0);
            float sinTheta_1;
            vec3 posOff_0 = vsmReceiver_0(posView_2, _S13, toLight_0 * (inversesqrt((max(_S16, 9.99999993922529029e-09)))), bVsmMeta_0._data[uint(_S18)].clipParams_0.w, sinTheta_1);
            markViewPage_0(_S18 + uint(pickCubeFace_0((((vec4(posOff_0 - _S15, 0.0)) * (uView_0.viewToWorld_0))).xyz)), posOff_0);
        }
        else
        {
            int f_1 = 0;
            for(;;)
            {
                if(f_1 < (gpuLight_0.shadowViewCount_0))
                {
                }
                else
                {
                    break;
                }
                markViewPage_0(uint(gpuLight_0.shadowViewBase_0 + f_1), posView_2);
                f_1 = f_1 + 1;
            }
        }
        i_0 = i_0 + 1U;
    }
    return;
}
