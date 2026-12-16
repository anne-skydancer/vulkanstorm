#version 460
// vkstorm-slang-sha256: 9502f7dbed2b1012270d8ebe7db220c5dcf5ada3020b84f180a33d21d89e5d53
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
layout(std430, binding = 3) buffer StructuredBuffer_uint_t_0 {
    uint _data[];
} bClusterIndices_0;
struct ClusterCell_0
{
    uint offset_0;
    uint count_0;
};

layout(std430, binding = 2) buffer StructuredBuffer_ClusterCell_t_0 {
    ClusterCell_0 _data[];
} bClusterGrid_0;
vec3 unprojectNdcToView_0(vec2 ndc_0, float zNdc_0)
{
    vec4 p_0 = (((vec4(ndc_0, zNdc_0, 1.0)) * (uView_0.invProjMatrix_0)));
    return p_0.xyz / p_0.w;
}

vec3 rayIntersectZPlane_0(vec3 rayDir_0, float zPlane_0)
{
    return rayDir_0 * (zPlane_0 / rayDir_0.z);
}

bool sphereIntersectsAabb_0(vec3 center_0, float radius_0, vec3 aabbMin_0, vec3 aabbMax_0)
{
    vec3 d_0 = center_0 - clamp(center_0, aabbMin_0, aabbMax_0);
    return (dot(d_0, d_0)) <= (radius_0 * radius_0);
}

layout(local_size_x = 8, local_size_y = 4, local_size_z = 2) in;
void main()
{
    bool _S1;
    if((gl_GlobalInvocationID.x) >= 16U)
    {
        _S1 = true;
    }
    else
    {
        _S1 = (gl_GlobalInvocationID.y) >= 9U;
    }
    if(_S1)
    {
        _S1 = true;
    }
    else
    {
        _S1 = (gl_GlobalInvocationID.z) >= 24U;
    }
    if(_S1)
    {
        return;
    }
    uint clusterIdx_0 = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 16U + gl_GlobalInvocationID.z * 144U;
    uint baseOffset_0 = clusterIdx_0 * 64U;
    float _S2 = max(uView_0.clusterParams_0.x, 0.05000000074505806);
    float _S3 = max(uView_0.clusterParams_0.y, _S2 + 1.0);
    float _S4 = - _S2;
    float zNear_0 = _S4 * pow(_S3 / _S2, float(gl_GlobalInvocationID.z) / 24.0);
    float zFar_0 = _S4 * pow(_S3 / _S2, float(gl_GlobalInvocationID.z + 1U) / 24.0);
    const vec2 _S5 = vec2(16.0, 9.0);
    vec3 minDir_0 = unprojectNdcToView_0(vec2(gl_GlobalInvocationID.xy) / _S5 * 2.0 - 1.0, -1.0);
    vec3 maxDir_0 = unprojectNdcToView_0(vec2(gl_GlobalInvocationID.xy + uvec2(1U, 1U)) / _S5 * 2.0 - 1.0, -1.0);
    vec3 p00_0 = rayIntersectZPlane_0(minDir_0, zNear_0);
    vec3 p01_0 = rayIntersectZPlane_0(minDir_0, zFar_0);
    vec3 p10_0 = rayIntersectZPlane_0(maxDir_0, zNear_0);
    vec3 p11_0 = rayIntersectZPlane_0(maxDir_0, zFar_0);
    vec3 _S6 = min(min(p00_0, p01_0), min(p10_0, p11_0));
    vec3 _S7 = max(max(p00_0, p01_0), max(p10_0, p11_0));
    uint _S8 = uView_0.lightCount_0;
    uint i_0 = 0U;
    uint count_1 = 0U;
    for(;;)
    {
        if(i_0 < _S8)
        {
            _S1 = count_1 < 64U;
        }
        else
        {
            _S1 = false;
        }
        if(_S1)
        {
        }
        else
        {
            break;
        }
        GpuLight_0 l_0 = bLights_0._data[uint(i_0)];
        if(sphereIntersectsAabb_0(l_0.posViewRadius_0.xyz, l_0.posViewRadius_0.w, _S6, _S7))
        {
            bClusterIndices_0._data[uint(baseOffset_0 + count_1)] = i_0;
            count_1 = count_1 + 1U;
        }
        i_0 = i_0 + 1U;
    }
    ClusterCell_0 cell_0;
    cell_0.offset_0 = baseOffset_0;
    cell_0.count_0 = count_1;
    bClusterGrid_0._data[uint(clusterIdx_0)] = cell_0;
    return;
}
