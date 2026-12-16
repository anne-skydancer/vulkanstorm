#version 460
// vkstorm-slang-sha256: 79c5252fb9fc61b685561e383b622206d93c82621c8eb8f4b706e9e5e161e9c1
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

int pickCubeFace_0(vec3 d_0)
{
    vec3 a_0 = abs(d_0);
    float _S2 = a_0.z;
    float _S3 = a_0.x;
    bool _S4;
    if(_S2 >= _S3)
    {
        _S4 = _S2 >= (a_0.y);
    }
    else
    {
        _S4 = false;
    }
    int _S5;
    if(_S4)
    {
        if((d_0.z) <= 0.0)
        {
            _S5 = 0;
        }
        else
        {
            _S5 = 5;
        }
        return _S5;
    }
    if(_S3 >= (a_0.y))
    {
        if((d_0.x) >= 0.0)
        {
            _S5 = 1;
        }
        else
        {
            _S5 = 2;
        }
        return _S5;
    }
    if((d_0.y) >= 0.0)
    {
        _S5 = 3;
    }
    else
    {
        _S5 = 4;
    }
    return _S5;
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
    float _S6 = clip_0.w;
    if(_S6 <= 0.00000999999974738)
    {
        return;
    }
    vec3 uvw_0 = clip_0.xyz / _S6 * 0.5 + 0.5;
    vec2 _S7 = uvw_0.xy;
    bool _S8;
    if((any(bvec2((lessThanEqual(_S7,vec2(0.0)))))))
    {
        _S8 = true;
    }
    else
    {
        _S8 = (any(bvec2((greaterThanEqual(_S7,vec2(1.0))))));
    }
    if(_S8)
    {
        _S8 = true;
    }
    else
    {
        _S8 = (uvw_0.z) <= 0.0;
    }
    if(_S8)
    {
        _S8 = true;
    }
    else
    {
        _S8 = (uvw_0.z) >= 1.0;
    }
    if(_S8)
    {
        return;
    }
    float pagesF_0 = float(meta_1.pagesPerAxis_0);
    uint _S9 = meta_1.pagesPerAxis_0 - 1U;
    uint _S10 = atomicOr(bVsmPageReq_0._data[uint(meta_1.pageTableBase_0 + min(uint(floor(uvw_0.y * pagesF_0)), _S9) * meta_1.pagesPerAxis_0 + min(uint(floor(uvw_0.x * pagesF_0)), _S9))], 1U);
    return;
}

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main()
{
    vec2 px_0 = vec2(gl_GlobalInvocationID.xy * 2U) + vec2(1.0, 1.0);
    bool _S11;
    if((px_0.x) >= (uView_0.viewport_0.x))
    {
        _S11 = true;
    }
    else
    {
        _S11 = (px_0.y) >= (uView_0.viewport_0.y);
    }
    if(_S11)
    {
        return;
    }
    vec2 uv_2 = px_0 * uView_0.viewport_0.zw;
    float depth_1 = (textureLod((tGBufDepth_0), (uv_2), (0.0))).x;
    if(depth_1 >= 0.99999898672103882)
    {
        return;
    }
    vec3 posView_2 = reconstructViewPos_0(uView_0.invProjMatrix_0, uv_2, depth_1);
    ClusterCell_0 _S12 = bClusterGrid_0._data[uint(computeClusterIndex_0(uv_2, posView_2.z))];
    uint i_0 = 0U;
    for(;;)
    {
        if(i_0 < (_S12.count_0))
        {
        }
        else
        {
            break;
        }
        GpuLight_0 gpuLight_0 = bLights_0._data[uint(bClusterIndices_0._data[uint(_S12.offset_0 + i_0)])];
        if((gpuLight_0.shadowViewBase_0) < 0)
        {
            _S11 = true;
        }
        else
        {
            _S11 = (gpuLight_0.shadowViewCount_0) <= 0;
        }
        if(_S11)
        {
            i_0 = i_0 + 1U;
            continue;
        }
        vec3 toLight_0 = gpuLight_0.posViewRadius_0.xyz - posView_2;
        float radius_0 = gpuLight_0.posViewRadius_0.w;
        if((dot(toLight_0, toLight_0)) >= (radius_0 * radius_0))
        {
            i_0 = i_0 + 1U;
            continue;
        }
        bool _S13;
        if((gpuLight_0.lightType_0) == 0)
        {
            _S13 = (gpuLight_0.shadowViewCount_0) >= 6;
        }
        else
        {
            _S13 = false;
        }
        if(_S13)
        {
            markViewPage_0(uint(gpuLight_0.shadowViewBase_0) + uint(pickCubeFace_0((((vec4(- toLight_0, 0.0)) * (uView_0.viewToWorld_0))).xyz)), posView_2);
        }
        else
        {
            int f_0 = 0;
            for(;;)
            {
                if(f_0 < (gpuLight_0.shadowViewCount_0))
                {
                }
                else
                {
                    break;
                }
                markViewPage_0(uint(gpuLight_0.shadowViewBase_0 + f_0), posView_2);
                f_0 = f_0 + 1;
            }
        }
        i_0 = i_0 + 1U;
    }
    return;
}
