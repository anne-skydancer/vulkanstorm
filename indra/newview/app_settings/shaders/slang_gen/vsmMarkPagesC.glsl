#version 460
// vkstorm-slang-sha256: 28a11f53aa98c1c31e095b5949db4a73e5ff4919175a131a3cf684a86903018e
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

uint computeClusterIndex_0(vec2 uv_1, float viewZ_0, vec4 clusterParams_1)
{
    float _S1 = max(clusterParams_1.x, 0.05000000074505806);
    return min(uint(uv_1.x * 16.0), 15U) + min(uint(uv_1.y * 9.0), 8U) * 16U + min(uint(max(log(max(- viewZ_0, _S1) / _S1) * (24.0 / max(clusterParams_1.z, 0.00009999999747379)), 0.0)), 23U) * 144U;
}

vec3 vsmReceiver_0(vec3 pos_1, vec3 normal_0, vec3 lightDir_0, float scale_0, out float sinTheta_0)
{
    float ndotl_0 = clamp(dot(normal_0, lightDir_0), 0.0, 1.0);
    float _S2 = sqrt(max(0.0, 1.0 - ndotl_0 * ndotl_0));
    sinTheta_0 = _S2;
    return pos_1 + normal_0 * (max(scale_0, 0.00400000018998981) * (0.30000001192092896 + 0.64999997615814209 * _S2));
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

bool vsmProject_0(VsmLightMeta_0 meta_1, vec3 pos_2, out vec2 page_0, out float depth_1, out float w_0)
{
    const vec2 _S7 = vec2(0.0);
    page_0 = _S7;
    depth_1 = 0.0;
    vec4 clip_0 = vsmClipPosition_0(meta_1, pos_2);
    w_0 = clip_0.w;
    bool _S8;
    if((meta_1.pagesPerAxis_0) == 0U)
    {
        _S8 = true;
    }
    else
    {
        _S8 = w_0 <= 0.00000999999974738;
    }
    if(_S8)
    {
        return false;
    }
    vec3 uvw_0 = clip_0.xyz / w_0 * 0.5 + 0.5;
    vec2 _S9 = uvw_0.xy;
    if((any(bvec2((lessThan(_S9,vec2(-0.00000999999974738)))))))
    {
        _S8 = true;
    }
    else
    {
        _S8 = (any(bvec2((greaterThan(_S9,vec2(1.00001001358032227))))));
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
        return false;
    }
    page_0 = clamp(_S9, _S7, vec2(0.99999994039535522)) * float(meta_1.pagesPerAxis_0);
    depth_1 = uvw_0.z;
    return true;
}

uint vsmPageIndex_0(VsmLightMeta_0 meta_2, uvec2 cell_0)
{
    return meta_2.pageTableBase_0 + cell_0.y * meta_2.pagesPerAxis_0 + cell_0.x;
}

void requestPage_0(uint pageIdx_0)
{
    uint _S10 = atomicOr(bVsmPageReq_0._data[uint(pageIdx_0)], 1U);
    return;
}

void markViewPage_0(uint viewIdx_0, vec3 posView_1)
{
    VsmLightMeta_0 meta_3 = bVsmMeta_0._data[uint(viewIdx_0)];
    vec2 page_1;
    float depth_2;
    float w_1;
    bool _S11 = vsmProject_0(meta_3, posView_1, page_1, depth_2, w_1);
    if(!_S11)
    {
        return;
    }
    uvec2 _S12 = uvec2(page_1);
    requestPage_0(vsmPageIndex_0(meta_3, _S12));
    vec2 texel_0 = fract(page_1) * 128.0;
    uvec2 _S13 = uvec2(clamp(ivec2(_S12) + (ivec2(lessThan(texel_0,vec2(6.0))) * -1 + ivec2(greaterThanEqual(texel_0,vec2(122.0)))), ivec2(0), ivec2(int(meta_3.pagesPerAxis_0) - 1)));
    uint _S14 = _S13.x;
    uint _S15 = _S12.x;
    if(_S14 != _S15)
    {
        requestPage_0(vsmPageIndex_0(meta_3, uvec2(_S14, _S12.y)));
    }
    uint _S16 = _S13.y;
    if(_S16 != (_S12.y))
    {
        requestPage_0(vsmPageIndex_0(meta_3, uvec2(_S15, _S16)));
    }
    if((all(bvec2((notEqual(_S13,_S12))))))
    {
        requestPage_0(vsmPageIndex_0(meta_3, _S13));
    }
    return;
}

void markSamplePixel_0(uvec2 pxCoord_0)
{
    vec2 uv_2 = (vec2(pxCoord_0) + 0.5) * uView_0.viewport_0.zw;
    float depth_3 = (textureLod((tGBufDepth_0), (uv_2), (0.0))).x;
    if(depth_3 >= 1.0)
    {
        return;
    }
    vec3 _S17 = decodeSlNormal_0((textureLod((tGBufNormal_0), (uv_2), (0.0))));
    vec3 posView_2 = reconstructViewPos_0(uView_0.invProjMatrix_0, uv_2, depth_3);
    ClusterCell_0 _S18 = bClusterGrid_0._data[uint(computeClusterIndex_0(uv_2, posView_2.z, uView_0.clusterParams_0))];
    uint i_0 = 0U;
    for(;;)
    {
        if(i_0 < (_S18.count_0))
        {
        }
        else
        {
            break;
        }
        GpuLight_0 gpuLight_0 = bLights_0._data[uint(bClusterIndices_0._data[uint(_S18.offset_0 + i_0)])];
        bool _S19;
        if((gpuLight_0.shadowViewBase_0) < 0)
        {
            _S19 = true;
        }
        else
        {
            _S19 = (gpuLight_0.shadowViewCount_0) <= 0;
        }
        if(_S19)
        {
            i_0 = i_0 + 1U;
            continue;
        }
        vec3 _S20 = gpuLight_0.posViewRadius_0.xyz;
        vec3 toLight_0 = _S20 - posView_2;
        float dist_0 = length(toLight_0);
        bool _S21;
        if(dist_0 >= (gpuLight_0.posViewRadius_0.w))
        {
            _S21 = true;
        }
        else
        {
            _S21 = dist_0 <= 0.00009999999747379;
        }
        if(_S21)
        {
            i_0 = i_0 + 1U;
            continue;
        }
        bool _S22;
        if((gpuLight_0.lightType_0) == 0)
        {
            _S22 = (gpuLight_0.shadowViewCount_0) >= 6;
        }
        else
        {
            _S22 = false;
        }
        if(_S22)
        {
            uint _S23 = uint(gpuLight_0.shadowViewBase_0);
            float sinTheta_1;
            vec3 posOff_0 = vsmReceiver_0(posView_2, _S17, toLight_0 / dist_0, bVsmMeta_0._data[uint(_S23)].clipParams_0.w, sinTheta_1);
            markViewPage_0(_S23 + uint(pickCubeFace_0((((vec4(posOff_0 - _S20, 0.0)) * (uView_0.viewToWorld_0))).xyz)), posOff_0);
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

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main()
{
    uvec2 base_0 = gl_GlobalInvocationID.xy * 2U;
    uvec2 _S24 = uvec2(uView_0.viewport_0.xy);
    if((any(bvec2((greaterThanEqual(base_0,_S24))))))
    {
        return;
    }
    uint parity_0 = (uView_0.frameIndex_0) & 1U;
    uvec2 p1_0 = base_0 + uvec2(1U - parity_0, 1U);
    markSamplePixel_0(min(base_0 + uvec2(parity_0, 0U), _S24 - 1U));
    if((all(bvec2((lessThan(p1_0,_S24))))))
    {
        markSamplePixel_0(p1_0);
    }
    return;
}
