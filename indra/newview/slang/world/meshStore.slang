// SPDX-License-Identifier: GPL-3.0-or-later
// Unified single-unit Area 5 MeshStore vertex stages (5B shadows, 5C-1 static world,
// 5C-2 rigged world, 5D highlights & motion). All depth-sharing stages route through
// position.slang and inline skinning in one GL compilation unit (GLSL 4.60 §4.8.1).
import position;

__target_intrinsic(glsl, "calcAtmospherics")
void atmosphere(float3 eye);
__target_intrinsic(glsl, "texture_transform")
float2 textureUV(float2 uv, float4 mapping[2], float4x4 animation);
__target_intrinsic(glsl, "tangent_space_transform")
float4 textureBasis(float4 tangent, float3 normal, float4 mapping[2], float4x4 animation);

struct PlacementRecord
{
    float4 model[4];
    float4 direction[3];
    float4 previous[4];
    float4 scale;
    uint4  meta; // x = movedDisplay, y = continuityEpoch, z = objectSerial, w = flags
};

struct LookRecord
{
    float4 animation[4];
    float4 cosineMask;
    float4 sineBump;
    float4 transform[3];
    uint4  packed; // x = tint, y = glow, z = LookFlags, w = rank|te|shiny|bump
    uint4  extra;  // x = privateBumpUVStart, y = alphaCutoffBits, z = seed, w = face|serial
};

struct ShadingVertex
{
    float4 normal;
    float4 tangent;
    float4 uv;
};

struct OriginalVertex
{
    float4 position;
    float4 normal;
};

struct MeshViewData
{
    float4 projection[4];
    float4 regionModelView[64];
    float4 regionCombined[64];
    float4 regionNormal[48];
    uint4  viewMeta;   // x = currentDisplay, y = motionValid, z = reserved, w = flags
    float4 viewParams; // x = shadowTargetWidth, y = nearClip, z = minimumAlpha, w = highlightChannel
};

[[vk::binding(8, 0)]] ConstantBuffer<MeshViewData> viewData;

[[vk::binding(0, 0)]] StructuredBuffer<PlacementRecord> placements;
#ifndef SOLID_SUN_ONLY
[[vk::binding(1, 0)]] StructuredBuffer<LookRecord> looks;
#endif

#if defined(POST_BUMP_STAGE)
[[vk::binding(2, 0)]] StructuredBuffer<float2> privateUVs;
#elif defined(HAS_SKIN) && !defined(SOLID_SUN_ONLY) && !defined(OCCLUSION_ONLY)
[[vk::binding(2, 0)]] StructuredBuffer<OriginalVertex> origins;
#endif

#ifdef MESH_PULL
[[vk::binding(3, 0)]] StructuredBuffer<float4> pulledPositions;
#if !defined(SOLID_SUN_ONLY) && !defined(OCCLUSION_ONLY)
[[vk::binding(4, 0)]] StructuredBuffer<ShadingVertex> pulledShading;
#endif
#ifdef HAS_SKIN
[[vk::binding(5, 0)]] StructuredBuffer<float4> pulledWeights;
#endif
#endif

#ifdef HAS_SKIN
struct MeshPoseUniforms
{
    float3x4 matrixPalette[110];
    int displayPose;
#ifdef ALPHA_MOTION
    float3x4 motionPalette[110];
#endif
};
[[vk::binding(9, 0)]] ConstantBuffer<MeshPoseUniforms> poseUniforms;
[[vk::binding(7, 0)]] StructuredBuffer<float3x4> posedJoints;
#endif

#ifdef ALPHA_MOTION
struct MeshMotionUniforms
{
    float4x4 motionModelView;
    float4x4 motionProjection;
    int motionValid;
};
[[vk::binding(10, 0)]] ConstantBuffer<MeshMotionUniforms> motionUniforms;
#endif

struct MeshStageUniforms
{
    float shadow_target_width;
    int highlight_channel;
};
[[vk::binding(12, 0)]] ConstantBuffer<MeshStageUniforms> stageUniforms;

struct OrderInput
{
    [[vk::location(0)]] float4 inTint   : COLOR0;
    [[vk::location(1)]] float4 inGlow   : COLOR1;
    [[vk::location(2)]] uint4  inOrderA : TEXCOORD4; // x=placeRow, y=lookRow, z=firstVertex, w=texSlot|region
    [[vk::location(3)]] uint2  inOrderB : TEXCOORD5; // x=firstSourceTriangle, y=firstTriangleInDraw
};

#ifndef MESH_PULL
struct StreamPosInput
{
    [[vk::location(0)]] float3 inPosition : POSITION;
#ifdef HAS_SKIN
    [[vk::location(4)]] float4 inWeights  : BLENDWEIGHT;
#endif
};

struct StreamFullInput
{
    [[vk::location(0)]] float3 inPosition : POSITION;
    [[vk::location(1)]] float3 inNormal   : NORMAL;
    [[vk::location(2)]] float4 inTangent  : TANGENT;
    [[vk::location(3)]] float2 inUV0      : TEXCOORD0;
#ifdef HAS_SKIN
    [[vk::location(4)]] float4 inWeights  : BLENDWEIGHT;
#endif
};
#endif

struct FetchedVertex
{
    float3 position;
    float3 normal;
    float4 tangent;
    float2 uv0;
    float4 weights;
    uint   localIndex;
    uint   sliceAddress;
};

Columns makeColumns(float4 cols[4])
{
    Columns c;
    c.x = cols[0];
    c.y = cols[1];
    c.z = cols[2];
    c.w = cols[3];
    return c;
}

float4x4 makeMat4(float4 cols[4])
{
    return float4x4(cols[0], cols[1], cols[2], cols[3]);
}

Columns regionMvColumns(uint slot)
{
    uint base = slot * 4u;
    Columns c;
    c.x = viewData.regionModelView[base + 0u];
    c.y = viewData.regionModelView[base + 1u];
    c.z = viewData.regionModelView[base + 2u];
    c.w = viewData.regionModelView[base + 3u];
    return c;
}

Columns regionCombinedColumns(uint slot)
{
    uint base = slot * 4u;
    Columns c;
    c.x = viewData.regionCombined[base + 0u];
    c.y = viewData.regionCombined[base + 1u];
    c.z = viewData.regionCombined[base + 2u];
    c.w = viewData.regionCombined[base + 3u];
    return c;
}

float4x4 regionMvMat4(uint slot)
{
    uint base = slot * 4u;
    return float4x4(viewData.regionModelView[base + 0u],
                    viewData.regionModelView[base + 1u],
                    viewData.regionModelView[base + 2u],
                    viewData.regionModelView[base + 3u]);
}

float3x3 regionNormalMat3(uint slot)
{
    uint base = slot * 3u;
    return float3x3(viewData.regionNormal[base + 0u].xyz,
                    viewData.regionNormal[base + 1u].xyz,
                    viewData.regionNormal[base + 2u].xyz);
}

// Exact SSE LLMatrix4a::affineTransformSSE pairwise operation order (6 NoContraction ops).
float3 affinePlace(float4 m[4], float3 v)
{
    precise float3 x = v.x * m[0].xyz;
    precise float3 y = v.y * m[1].xyz;
    precise float3 z = v.z * m[2].xyz;
    precise float3 xy = x + y;
    precise float3 zw = z + m[3].xyz;
    precise float3 world = xy + zw;
    return world;
}

// Exact SSE LLMatrix4a::rotate sequential sum order.
float3 rotatePlace(float4 m[3], float3 v)
{
    precise float3 x = v.x * m[0].xyz;
    precise float3 y = v.y * m[1].xyz;
    precise float3 z = v.z * m[2].xyz;
    precise float3 xy = x + y;
    precise float3 rotated = xy + z;
    return rotated;
}

float dot3Exact(float3 a, float3 b)
{
    precise float3 product = a * b;
    precise float xy = product.x + product.y;
    precise float result = xy + product.z;
    return result;
}

float2 planarProject(float3 p, float3 n)
{
    float3 b = abs(n.x) >= 0.5 ? float3(0.0, n.x < 0.0 ? -1.0 : 1.0, 0.0)
                               : float3(n.y > 0.0 ? -1.0 : 1.0, 0.0, 0.0);
    precise float3 t = cross(b, n);
    precise float2 projected = float2(1.0 + (dot3Exact(b, p) * 2.0 - 0.5),
                                      -(dot3Exact(t, p) * 2.0 - 0.5));
    return projected;
}

float2 classicChannelUV(LookRecord look, float2 uv, uint ch)
{
    if ((uint(look.cosineMask.w) & (1u << ch)) == 0u) return uv;
    float4 st = look.transform[ch];
    float co = look.cosineMask[ch];
    float si = look.sineBump[ch];
    precise float2 p = uv - 0.5;
    precise float2 r = p.x * float2(co, -si) + p.y * float2(si, co);
    precise float2 result = r * st.xy + (st.zw + 0.5);
    return result;
}

float2 resolveBaseUV(FetchedVertex v, PlacementRecord place, LookRecord look)
{
    float2 uv = v.uv0;
    uint flags = look.packed.z;
    if ((flags & 2u) != 0u)
    {
        float3 p = v.position;
        float3 n = v.normal;
#if defined(HAS_SKIN) && !defined(SOLID_SUN_ONLY) && !defined(OCCLUSION_ONLY) && !defined(POST_BUMP_STAGE)
        OriginalVertex orig = origins[v.sliceAddress];
        p = orig.position.xyz;
        n = orig.normal.xyz;
#endif
        uv = planarProject(p * place.scale.xyz, n);
    }
    return uv;
}

float2 resolveClassicUV(FetchedVertex v, PlacementRecord place, LookRecord look, uint ch)
{
    float2 uv = resolveBaseUV(v, place, look);
    uint flags = look.packed.z;
    if ((flags & 4u) != 0u)
    {
        precise float2 ax = uv.x * look.animation[0].xy;
        precise float2 ay = uv.y * look.animation[1].xy;
        precise float2 axy = ax + ay;
        precise float2 animUv = axy + look.animation[3].xy;
        return animUv;
    }
    return classicChannelUV(look, uv, ch);
}

void unpackPbrChannel(LookRecord look, uint ch, out float4 mapping[2])
{
    if (ch == 0u)
    {
        mapping[0] = float4(look.cosineMask.x, look.cosineMask.y, look.cosineMask.z, 0.0);
        mapping[1] = float4(look.transform[0].x, look.transform[0].y, 0.0, 0.0);
    }
    else if (ch == 1u)
    {
        mapping[0] = float4(look.transform[0].z, look.transform[0].w, look.cosineMask.w, 0.0);
        mapping[1] = float4(look.transform[1].x, look.transform[1].y, 0.0, 0.0);
    }
    else if (ch == 2u)
    {
        mapping[0] = float4(look.transform[1].z, look.transform[1].w, look.sineBump.x, 0.0);
        mapping[1] = float4(look.transform[2].x, look.transform[2].y, 0.0, 0.0);
    }
    else
    {
        mapping[0] = float4(look.transform[2].z, look.transform[2].w, look.sineBump.y, 0.0);
        mapping[1] = float4(look.sineBump.z, look.sineBump.w, 0.0, 0.0);
    }
}

#ifdef HAS_SKIN
float3x4 fetchInlineJoint(int index)
{
    int selection = poseUniforms.displayPose;
    if (selection != 0)
    {
        int first = selection >> 8;
        int last = (selection & 255) - 1;
        return posedJoints[first + min(index, last)];
    }
    return poseUniforms.matrixPalette[index];
}

float4x4 inlineSkinTransform(float4 packedWeights)
{
    float4 w = frac(packedWeights);
    int4 indices = int4(clamp(floor(packedWeights), 0.0, 109.0));
    float4 wn = w * (1.0 / (w.x + w.y + w.z + w.w));
    float3x4 weighted = fetchInlineJoint(indices.x) * wn.x +
                        fetchInlineJoint(indices.y) * wn.y +
                        fetchInlineJoint(indices.z) * wn.z +
                        fetchInlineJoint(indices.w) * wn.w;
    return float4x4(float4(weighted[0].xyz, 0.0),
                    float4(weighted[1].xyz, 0.0),
                    float4(weighted[2].xyz, 0.0),
                    float4(weighted[0].w, weighted[1].w, weighted[2].w, 1.0));
}
#endif

Columns matToColumns(float4x4 m)
{
    Columns c;
    c.x = m[0];
    c.y = m[1];
    c.z = m[2];
    c.w = m[3];
    return c;
}

struct EyePoint : IEyePosition
{
    float4 eye;
    float4 eyePosition(float3 unused) { return eye; }
};

struct WorldEvaluation
{
    float4 clip;
    float3 shadingEye;
    float3 viewNormal;
    float3 viewTangent;
    float3 regionPos;
};

WorldEvaluation evaluateWorld(FetchedVertex v, PlacementRecord place, uint regionSlot, bool forceUnitEyeW)
{
    WorldEvaluation outVal;
#ifdef HAS_SKIN
    outVal.regionPos = v.position;
    float4x4 mv = regionMvMat4(0u);
    float4x4 posed = mul(inlineSkinTransform(v.weights), mv);
    float4 eye = matToColumns(posed).apply(float4(v.position, 1.0));
    float4 eyeForProj = forceUnitEyeW ? float4(eye.xyz, 1.0) : eye;
    EyePoint ep = { eyeForProj };
    outVal.clip = projectWorld(makeColumns(viewData.projection), ep, eyeForProj.xyz);
    outVal.shadingEye = eye.xyz;
    outVal.viewNormal = mul(float4(v.normal + v.position, 1.0), posed).xyz - eye.xyz;
    outVal.viewTangent = mul(float4(v.tangent.xyz + v.position, 1.0), posed).xyz - eye.xyz;
#else
    float3 regionPos = affinePlace(place.model, v.position);
    outVal.regionPos = regionPos;
    Columns mvCols = regionMvColumns(regionSlot);
    float4 eye = mvCols.apply(float4(regionPos, 1.0));
    EyePoint ep = { eye };
    outVal.clip = projectWorld(makeColumns(viewData.projection), ep, eye.xyz);
    // Keep the independent ordinary shading multiply for high-altitude mirror clip plane parity.
    outVal.shadingEye = mul(float4(regionPos, 1.0), regionMvMat4(regionSlot)).xyz;
    float3 worldN = rotatePlace(place.direction, v.normal);
    float3 worldT = rotatePlace(place.direction, v.tangent.xyz);
    float3x3 nm = regionNormalMat3(regionSlot);
    outVal.viewNormal = mul(worldN, nm);
    outVal.viewTangent = mul(worldT, nm);
#endif
    return outVal;
}

#ifdef ALPHA_MOTION
float4 evaluatePreviousClip(FetchedVertex v, PlacementRecord place, uint regionSlot)
{
    if (motionUniforms.motionValid == 0)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
#ifdef HAS_SKIN
    float4 w = frac(v.weights);
    float total = w.x + w.y + w.z + w.w;
    if (!(total > 0.0) || !all(v.weights >= 0.0) || !all(v.weights < float(motionUniforms.motionValid)))
    {
        return asfloat(0x7fc00000u);
    }
    w *= 1.0 / total;
    int4 indices = int4(floor(v.weights));
    float3x4 skin = poseUniforms.motionPalette[indices.x] * w.x +
                    poseUniforms.motionPalette[indices.y] * w.y +
                    poseUniforms.motionPalette[indices.z] * w.z +
                    poseUniforms.motionPalette[indices.w] * w.w;
    float4x4 pose = float4x4(float4(skin[0].xyz, 0.0), float4(skin[1].xyz, 0.0), float4(skin[2].xyz, 0.0),
                             float4(skin[0].w, skin[1].w, skin[2].w, 1.0));
    float4x4 posed = mul(pose, motionUniforms.motionModelView);
    float4 prevEye = matToColumns(posed).apply(float4(v.position, 1.0));
    return matToColumns(motionUniforms.motionProjection).apply(prevEye);
#else
    // Zero-write stationary settle: use Placement.previous iff moved on currentDisplay and history flag set.
    bool movedNow = (place.meta.x == viewData.viewMeta.x) && ((place.meta.w & 4u) != 0u);
    float3 prevRegionPos = movedNow ? affinePlace(place.previous, v.position)
                                    : affinePlace(place.model, v.position);
    return mul(mul(float4(prevRegionPos, 1.0), motionUniforms.motionModelView), motionUniforms.motionProjection);
#endif
}
#endif

FetchedVertex fetchPosOnly(
#ifndef MESH_PULL
    StreamPosInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint localVertexId)
{
    FetchedVertex v = {};
    v.localIndex = localVertexId;
    v.sliceAddress = order.inOrderA.z + localVertexId;
#ifdef MESH_PULL
    v.position = pulledPositions[v.sliceAddress].xyz;
#ifdef HAS_SKIN
    v.weights = pulledWeights[v.sliceAddress];
#endif
#else
    v.position = streamIn.inPosition;
#ifdef HAS_SKIN
    v.weights = streamIn.inWeights;
#endif
#endif
    return v;
}

#if !defined(SOLID_SUN_ONLY) && !defined(OCCLUSION_ONLY)
FetchedVertex fetchFull(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint localVertexId)
{
    FetchedVertex v = {};
    v.localIndex = localVertexId;
    v.sliceAddress = order.inOrderA.z + localVertexId;
#ifdef MESH_PULL
    v.position = pulledPositions[v.sliceAddress].xyz;
    ShadingVertex sh = pulledShading[v.sliceAddress];
    v.normal = sh.normal.xyz;
    v.tangent = sh.tangent;
    v.uv0 = sh.uv.xy;
#ifdef HAS_SKIN
    v.weights = pulledWeights[v.sliceAddress];
#endif
#else
    v.position = streamIn.inPosition;
    v.normal = streamIn.inNormal;
    v.tangent = streamIn.inTangent;
    v.uv0 = streamIn.inUV0;
#ifdef HAS_SKIN
    v.weights = streamIn.inWeights;
#endif
#endif
    return v;
}
#endif

// ---------------------------------------------------------------------------
// 5B: Shadow Caster Vertex Entries
// ---------------------------------------------------------------------------

#ifdef SOLID_SUN_ONLY
[shader("vertex")]
float4 meshSunShadowV(
#ifndef MESH_PULL
    StreamPosInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID) : SV_Position
{
    FetchedVertex v = fetchPosOnly(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
#ifdef HAS_SKIN
    float4x4 mv = regionMvMat4(0u);
    float4x4 posed = mul(inlineSkinTransform(v.weights), mv);
    float4 eye = matToColumns(posed).apply(float4(v.position, 1.0));
    float4 clip = makeColumns(viewData.projection).apply(eye);
    return clip;
#else
    // 49-sun-parity.md: Unrigged directional shadow omits invariant gl_Position and uses
    // the exact 7-op NoContraction affine + precomposed MVP product.
    float3 regionPos = affinePlace(place.model, v.position);
    float4 clip = regionCombinedColumns(regionSlot).apply(float4(regionPos, 1.0));
    return clip;
#endif
}
#endif

#if !defined(SOLID_SUN_ONLY) && !defined(OCCLUSION_ONLY) && !defined(POST_BUMP_STAGE)
[shader("vertex")]
float4 meshSunShadowMaskV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float4 post_pos : TEXCOORD0,
    out float target_pos_x : TEXCOORD1,
    out float4 vertex_color : COLOR,
    out float2 vary_texcoord0 : TEXCOORD2,
    out nointerpolation int vary_texture_index : TEXCOORD3) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint texSlot = order.inOrderA.w & 255u;
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;

#ifdef HAS_SKIN
    float4x4 mv = regionMvMat4(0u);
    float4x4 posed = mul(inlineSkinTransform(v.weights), mv);
    float4 eye = matToColumns(posed).apply(float4(v.position, 1.0));
    float4 clip = makeColumns(viewData.projection).apply(eye);
#else
    float3 regionPos = affinePlace(place.model, v.position);
    float4 clip = regionCombinedColumns(regionSlot).apply(float4(regionPos, 1.0));
#endif

    post_pos = clip;
    target_pos_x = 0.5 * (stageUniforms.shadow_target_width - 1.0) * clip.x;
    vertex_color = order.inTint;
    vary_texture_index = int(texSlot);
#ifdef GLTF_MASK
    float4 baseMap[2];
    unpackPbrChannel(look, 0u, baseMap);
    vary_texcoord0 = textureUV(resolveBaseUV(v, place, look), baseMap, makeMat4(look.animation));
#else
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
#endif
    return clip;
}

[shader("vertex")]
float4 meshLocalShadowV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID
#if defined(TEXTURED) || defined(MASKED) || defined(GLTF_MASK)
    , out float2 vary_texcoord0 : TEXCOORD0
#endif
#ifdef MASKED
    , out float4 post_pos : TEXCOORD1
    , out float target_pos_x : TEXCOORD2
    , out float4 vertex_color : COLOR
    , out nointerpolation int vary_texture_index : TEXCOORD3
#endif
) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint texSlot = order.inOrderA.w & 255u;
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

#ifdef MASKED
    post_pos = w.clip;
    target_pos_x = 0.5 * (stageUniforms.shadow_target_width - 1.0) * w.clip.x;
    vertex_color = order.inTint;
    vary_texture_index = int(texSlot);
#endif
#ifdef GLTF_MASK
    float4 baseMap[2];
    unpackPbrChannel(look, 0u, baseMap);
    vary_texcoord0 = textureUV(resolveBaseUV(v, place, look), baseMap, makeMat4(look.animation));
#elif defined(TEXTURED) || defined(MASKED)
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
#endif
    return w.clip;
}
#endif

// ---------------------------------------------------------------------------
// 5C & 5D: World Depth, Highlight, G-Buffer, Post-Deferred & Alpha Stages
// ---------------------------------------------------------------------------

#ifdef OCCLUSION_ONLY
[shader("vertex")]
float4 meshOcclusionV(
#ifndef MESH_PULL
    StreamPosInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID) : SV_Position
{
    FetchedVertex v = fetchPosOnly(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    return evaluateWorld(v, place, regionSlot, true).clip;
}
#endif

#if !defined(SOLID_SUN_ONLY) && !defined(OCCLUSION_ONLY) && !defined(POST_BUMP_STAGE)
[shader("vertex")]
float4 meshHighlightV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

    if ((look.packed.z & 16u) != 0u)
    {
        int ch = stageUniforms.highlight_channel;
        uint selected = (ch >= 0 && ch < 4) ? uint(ch) : 0u;
        float4 mapping[2];
        unpackPbrChannel(look, selected, mapping);
        vary_texcoord0 = textureUV(resolveBaseUV(v, place, look), mapping, makeMat4(look.animation));
    }
    else
    {
        vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
    }
    return w.clip;
}

[shader("vertex")]
float4 meshPbrV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float3 vary_position : TEXCOORD0,
    out float4 vertex_color : COLOR,
    out float3 vary_normal : TEXCOORD1,
    out float3 vary_tangent : TEXCOORD2,
    out nointerpolation float vary_sign : TEXCOORD3,
    out float2 base_color_texcoord : TEXCOORD4,
    out float2 normal_texcoord : TEXCOORD5,
    out float2 metallic_roughness_texcoord : TEXCOORD6,
    out float2 emissive_texcoord : TEXCOORD7) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, true);

    vary_position = w.shadingEye;
    vertex_color = order.inTint;
    float3 n = normalize(w.viewNormal);
    vary_normal = n;

    float2 rawUv = resolveBaseUV(v, place, look);
    float4x4 anim = makeMat4(look.animation);
    float4 mBase[2], mNorm[2], mOrm[2], mEmis[2];
    unpackPbrChannel(look, 0u, mBase);
    unpackPbrChannel(look, 1u, mNorm);
    unpackPbrChannel(look, 2u, mOrm);
    unpackPbrChannel(look, 3u, mEmis);

    float4 basis = textureBasis(float4(w.viewTangent, v.tangent.w), n, mNorm, anim);
    vary_tangent = normalize(basis.xyz);
    vary_sign = basis.w;
    base_color_texcoord = textureUV(rawUv, mBase, anim);
    normal_texcoord = textureUV(rawUv, mNorm, anim);
    metallic_roughness_texcoord = textureUV(rawUv, mOrm, anim);
    emissive_texcoord = textureUV(rawUv, mEmis, anim);
    return w.clip;
}

[shader("vertex")]
float4 meshDiffuseV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float3 vary_normal : TEXCOORD0,
    out float4 vertex_color : COLOR,
    out float2 vary_texcoord0 : TEXCOORD1,
    out float3 vary_position : TEXCOORD2,
    out nointerpolation int vary_texture_index : TEXCOORD3) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint texSlot = order.inOrderA.w & 255u;
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

    vary_normal = normalize(w.viewNormal);
    vary_position = w.shadingEye;
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
    vertex_color = order.inTint;
    vary_texture_index = int(texSlot);
    return w.clip;
}

[shader("vertex")]
float4 meshBumpV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float3 vary_mat0 : TEXCOORD0,
    out float3 vary_mat1 : TEXCOORD1,
    out float3 vary_mat2 : TEXCOORD2,
    out float4 vertex_color : COLOR,
    out float2 vary_texcoord0 : TEXCOORD3,
    out float3 vary_position : TEXCOORD4) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, true);

    float3 n = normalize(w.viewNormal);
    float3 t = normalize(w.viewTangent);
    float3 b = cross(n, t) * v.tangent.w;
    vary_mat0 = float3(t.x, b.x, n.x);
    vary_mat1 = float3(t.y, b.y, n.y);
    vary_mat2 = float3(t.z, b.z, n.z);
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
    vertex_color = order.inTint;
    vary_position = w.shadingEye;
    return w.clip;
}

[shader("vertex")]
float4 meshMaterialV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out nointerpolation uint2 meshTriangleOrigin : TEXCOORD10,
#ifdef HAS_NORMAL_MAP
    out centroid float3 vary_tangent : TEXCOORD1,
    out nointerpolation float vary_sign : TEXCOORD2,
    out centroid float2 vary_texcoord1 : TEXCOORD3,
#endif
#ifdef HAS_SPECULAR_MAP
    out centroid float2 vary_texcoord2 : TEXCOORD4,
#endif
#ifdef ALPHA_MOTION
    out float4 motionPrevious : TEXCOORD7,
#endif
    out centroid float3 vary_position : TEXCOORD0,
    out centroid float3 vary_normal : TEXCOORD5,
    out centroid float4 vertex_color : COLOR,
    out centroid float2 vary_texcoord0 : TEXCOORD6) : SV_Position
{
    meshTriangleOrigin = order.inOrderB;
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, true);

    vary_position = w.shadingEye;
    vary_normal = normalize(w.viewNormal);
    vertex_color = order.inTint;
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
#ifdef HAS_NORMAL_MAP
    vary_tangent = normalize(w.viewTangent);
    vary_sign = v.tangent.w;
    vary_texcoord1 = resolveClassicUV(v, place, look, 1u);
#endif
#ifdef HAS_SPECULAR_MAP
    vary_texcoord2 = resolveClassicUV(v, place, look, 2u);
#endif
#ifdef ALPHA_MOTION
    motionPrevious = evaluatePreviousClip(v, place, regionSlot);
#endif
    return w.clip;
}

[shader("vertex")]
float4 meshFullbrightV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out nointerpolation uint2 meshTriangleOrigin : TEXCOORD10,
#ifndef EMISSIVE
    out centroid float3 vary_position : TEXCOORD1,
#endif
#ifdef ALPHA_MOTION
    out float4 motionPrevious : TEXCOORD4,
#endif
    out centroid float4 vertex_color : COLOR,
    out centroid float2 vary_texcoord0 : TEXCOORD0,
    out nointerpolation int vary_texture_index : TEXCOORD2) : SV_Position
{
    meshTriangleOrigin = order.inOrderB;
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint texSlot = order.inOrderA.w & 255u;
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

    atmosphere(w.shadingEye);
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
    vary_texture_index = int(texSlot);
#ifdef EMISSIVE
    vertex_color = order.inGlow;
#else
    vertex_color = order.inTint;
    vary_position = w.shadingEye;
#endif
#ifdef ALPHA_MOTION
    motionPrevious = evaluatePreviousClip(v, place, regionSlot);
#endif
    return w.clip;
}

[shader("vertex")]
float4 meshFullbrightShinyV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float4 vertex_color : COLOR,
    out float2 vary_texcoord0 : TEXCOORD0,
    out float3 vary_texcoord1 : TEXCOORD1,
    out float3 vary_position : TEXCOORD2,
    out nointerpolation int vary_texture_index : TEXCOORD3) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint texSlot = order.inOrderA.w & 255u;
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

    atmosphere(w.shadingEye);
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
    vary_texcoord1 = normalize(w.viewNormal);
    vary_position = w.shadingEye;
    vertex_color = order.inTint;
    vary_texture_index = int(texSlot);
    return w.clip;
}

[shader("vertex")]
float4 meshPbrGlowV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out centroid float4 vertex_emissive : COLOR,
    out centroid float2 base_color_texcoord : TEXCOORD0,
    out centroid float2 emissive_texcoord : TEXCOORD1) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, true);

    float2 rawUv = resolveBaseUV(v, place, look);
    float4x4 anim = makeMat4(look.animation);
    float4 mBase[2], mEmis[2];
    unpackPbrChannel(look, 0u, mBase);
    unpackPbrChannel(look, 3u, mEmis);
    base_color_texcoord = textureUV(rawUv, mBase, anim);
    emissive_texcoord = textureUV(rawUv, mEmis, anim);
    vertex_emissive = order.inGlow;
    return w.clip;
}

[shader("vertex")]
float4 meshAlphaV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out nointerpolation uint2 meshTriangleOrigin : TEXCOORD10,
    out centroid float4 vertex_color : COLOR,
    out centroid float3 vary_fragcoord : TEXCOORD0,
    out centroid float3 vary_position : TEXCOORD1,
    out centroid float3 vary_norm : TEXCOORD2,
    out centroid float2 vary_texcoord0 : TEXCOORD3,
    out nointerpolation int vary_texture_index : TEXCOORD4
#ifdef ALPHA_MOTION
    , out float4 motionPrevious : TEXCOORD5
#endif
) : SV_Position
{
    meshTriangleOrigin = order.inOrderB;
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint texSlot = order.inOrderA.w & 255u;
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

    vertex_color = order.inTint;
    vary_texcoord0 = resolveClassicUV(v, place, look, 0u);
    vary_position = w.shadingEye;
    vary_norm = normalize(w.viewNormal);
    vary_fragcoord = w.clip.xyz + float3(0.0, 0.0, viewData.viewParams.y);
    vary_texture_index = int(texSlot);
#ifdef ALPHA_MOTION
    motionPrevious = evaluatePreviousClip(v, place, regionSlot);
#endif
    return w.clip;
}

[shader("vertex")]
float4 meshPbrAlphaV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out nointerpolation uint2 meshTriangleOrigin : TEXCOORD10,
    out centroid float3 vary_tangent : TEXCOORD1,
    out nointerpolation float vary_sign : TEXCOORD2,
    out centroid float3 vary_normal : TEXCOORD3,
    out centroid float3 vary_fragcoord : TEXCOORD4,
    out centroid float2 normal_texcoord : TEXCOORD5,
    out centroid float2 metallic_roughness_texcoord : TEXCOORD6,
    out centroid float3 vary_position : TEXCOORD0,
    out centroid float4 vertex_color : COLOR,
    out centroid float2 base_color_texcoord : TEXCOORD7,
    out centroid float2 emissive_texcoord : TEXCOORD8
#ifdef ALPHA_MOTION
    , out float4 motionPrevious : TEXCOORD9
#endif
) : SV_Position
{
    meshTriangleOrigin = order.inOrderB;
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, true);

    vary_position = w.shadingEye;
    vary_fragcoord = w.clip.xyz;
    vertex_color = order.inTint;
    float3 n = normalize(w.viewNormal);
    vary_normal = n;

    float2 rawUv = resolveBaseUV(v, place, look);
    float4x4 anim = makeMat4(look.animation);
    float4 mBase[2], mNorm[2], mOrm[2], mEmis[2];
    unpackPbrChannel(look, 0u, mBase);
    unpackPbrChannel(look, 1u, mNorm);
    unpackPbrChannel(look, 2u, mOrm);
    unpackPbrChannel(look, 3u, mEmis);

    float4 basis = textureBasis(float4(w.viewTangent, v.tangent.w), n, mNorm, anim);
    vary_tangent = normalize(basis.xyz);
    vary_sign = basis.w;
    base_color_texcoord = textureUV(rawUv, mBase, anim);
    normal_texcoord = textureUV(rawUv, mNorm, anim);
    metallic_roughness_texcoord = textureUV(rawUv, mOrm, anim);
    emissive_texcoord = textureUV(rawUv, mEmis, anim);
#ifdef ALPHA_MOTION
    motionPrevious = evaluatePreviousClip(v, place, regionSlot);
#endif
    return w.clip;
}
#endif

#ifdef POST_BUMP_STAGE
[shader("vertex")]
float4 meshPostBumpV(
#ifndef MESH_PULL
    StreamFullInput streamIn,
#endif
    [[vk::location(5)]] OrderInput order,
    uint vertexId : SV_VertexID,
    out float2 vary_texcoord0 : TEXCOORD0,
    out float2 vary_texcoord1 : TEXCOORD1,
    out float3 vary_position : TEXCOORD2) : SV_Position
{
    FetchedVertex v = fetchFull(
#ifndef MESH_PULL
        streamIn,
#endif
        order, vertexId);
    PlacementRecord place = placements[order.inOrderA.x];
    LookRecord look = looks[order.inOrderA.y];
    uint regionSlot = (order.inOrderA.w >> 8u) & 15u;
    WorldEvaluation w = evaluateWorld(v, place, regionSlot, false);

    vary_position = w.shadingEye;
    float2 uv0 = resolveClassicUV(v, place, look, 0u);
    vary_texcoord0 = uv0;
    if ((look.packed.z & 256u) != 0u)
    {
        vary_texcoord1 = privateUVs[look.extra.x + v.localIndex];
    }
    else
    {
        vary_texcoord1 = uv0;
    }
    return w.clip;
}
#endif
