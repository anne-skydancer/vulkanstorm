// SPDX-License-Identifier: GPL-3.0-or-later
import position;
import skin;

struct TextureTransform
{
    float4 scaleAngle;
    float4 offset;
};

struct PbrDraw
{
    Columns modelView;
    Columns projection;
    Columns animation;
    float4 normalX, normalY, normalZ;
    TextureTransform base, bump, orm, emission;
};

[[vk::binding(4, 0)]] ConstantBuffer<PbrDraw> draw;

struct Surface
{
    precise float4 clip : SV_Position;
    [[vk::location(0)]] float3 eye : TEXCOORD0;
    [[vk::location(1)]] float4 colour : TEXCOORD1;
    [[vk::location(2)]] float3 normal : TEXCOORD2;
    [[vk::location(3)]] float3 tangent : TEXCOORD3;
    [[vk::location(4)]] nointerpolation float handedness : TEXCOORD4;
    [[vk::location(5)]] float2 baseUV : TEXCOORD5;
    [[vk::location(6)]] float2 normalUV : TEXCOORD6;
    [[vk::location(7)]] float2 ormUV : TEXCOORD7;
    [[vk::location(8)]] float2 emissionUV : TEXCOORD8;
};

#ifdef VIEWER_GL
// The display program links the existing textureUtilV object. Equivalent
// inlined math has different rounding on GL, visible in the filtered MRTs.
float2 mappedUV(float2 uv, float4 scaleAngle, float4 offset, float4x4 animation)
{
    __intrinsic_asm "texture_transform($0, vec4[2]($1, $2), $3)";
}

float4 mappedBasis(float4 tangent, float3 normal, float4 scaleAngle, float4 offset, float4x4 animation)
{
    __intrinsic_asm "tangent_space_transform($0, $1, vec4[2]($2, $3), $4)";
}
#else
// The portable matrices are supplied as columns. Slang row vectors multiply
// their transpose on the right, matching animation followed by the glTF
// scale, rotation and offset in the opposite UV handedness.
float2 mappedUV(float2 uv, float4 scaleAngle, float4 offset, float4x4 animation)
{
    uv = mul(float4(uv, 0, 1), animation).xy;
    uv.y = 1 - uv.y;
    float2 scale = scaleAngle.xy;
    float angle = scaleAngle.z;
    float3x3 stretch = float3x3(scale.x, 0, 0, 0, scale.y, 0, 0, 0, 1);
    float3x3 rotate = float3x3(cos(angle), -sin(angle), 0, sin(angle), cos(angle), 0, 0, 0, 1);
    float3x3 shift = float3x3(1, 0, 0, 0, 1, 0, offset.x, offset.y, 1);
    // Finish the KHR transform before applying it to the UV. Reassociating
    // with the vector changes filtered G-buffer texels on oblique surfaces.
    precise float3x3 transform = mul(stretch, mul(rotate, shift));
    uv = mul(float3(uv, 1), transform).xy;
    uv.y = 1 - uv.y;
    return uv;
}

// Slang's sign returns an integer, while GLSL's sign on floating-point
// arguments returns a float. Keep the portable shader in float throughout.
float signF(float v)
{
    __target_switch
    {
    case glsl:
        __intrinsic_asm "sign($0)";
    default:
        return sign(v);
    }
}

float2 signF(float2 v)
{
    __target_switch
    {
    case glsl:
        __intrinsic_asm "sign($0)";
    default:
        return sign(v);
    }
}

float4 mappedBasis(float4 tangent, float3 normal, float4 scaleAngle, float4 offset, float4x4 animation)
{
    float angle = -scaleAngle.z;
    float2x2 rotate = float2x2(cos(angle), -sin(angle), sin(angle), cos(angle));
    float2 weights = mul(float2(1, 0), rotate);
    float2 direction = signF(scaleAngle.xy);
    weights *= direction;
    weights = mul(weights, float2x2(animation[0].xy, animation[1].xy));
    // A collapsed animation axis must still produce a tangent direction.
    weights.x += 1.0 - abs(signF(signF(weights.x) + 0.5 * signF(weights.y)));
    weights = normalize(weights);
    weights.y = -weights.y;
    float3 binormal = tangent.w * cross(normal, tangent.xyz);
    return float4(weights.x * tangent.xyz + weights.y * binormal,
                  tangent.w * (direction.x * direction.y));
}
#endif

// Static geometry retains its homogeneous w. Posed geometry is projected
// as a point after the skin and model-view product.
struct Eye : IEyePosition
{
    float w;
    float4 eyePosition(float3 point) { return float4(point, w); }
};

Surface surface(float4 eye, float3 normal, float3 tangent, float signW, float4 colour, float2 uv)
{
    Surface s;
    Eye source = { eye.w };
    s.clip = projectWorld(draw.projection, source, eye.xyz);
    s.eye = eye.xyz;
    s.colour = colour;
    s.normal = normalize(normal);
#ifdef VIEWER_GL
    __requirePrelude("vec2 texture_transform(vec2, vec4[2], mat4);");
    __requirePrelude("vec4 tangent_space_transform(vec4, vec3, vec4[2], mat4);");
#endif
    Columns anim = draw.animation;
    float4x4 m = float4x4(anim.x, anim.y, anim.z, anim.w);
    float4 basis = mappedBasis(float4(tangent, signW), s.normal, draw.bump.scaleAngle, draw.bump.offset, m);
    s.tangent = normalize(basis.xyz);
    s.handedness = basis.w;
    s.baseUV = mappedUV(uv, draw.base.scaleAngle, draw.base.offset, m);
    s.normalUV = mappedUV(uv, draw.bump.scaleAngle, draw.bump.offset, m);
    s.ormUV = mappedUV(uv, draw.orm.scaleAngle, draw.orm.offset, m);
    s.emissionUV = mappedUV(uv, draw.emission.scaleAngle, draw.emission.offset, m);
    return s;
}

[shader("vertex")]
Surface pbrStatic([[vk::location(0)]] float3 point : POSITION,
                  [[vk::location(1)]] float4 colour : COLOR,
                  [[vk::location(2)]] float3 normal : NORMAL,
                  [[vk::location(3)]] float4 tangent : TANGENT,
                  [[vk::location(4)]] float2 uv : TEXCOORD0)
{
    precise float4 eye = draw.modelView.apply(float4(point, 1));
    float3x3 basis = float3x3(draw.normalX.xyz, draw.normalY.xyz, draw.normalZ.xyz);
    Surface s = surface(eye, mul(normal, basis), mul(tangent.xyz, basis), tangent.w, colour, uv);
    // The accepted world shader has an independent, ordinary shading
    // multiply. Sharing the strict clip result moves the mirror plane at
    // high altitudes on drivers that contract the shading expression.
    Columns v = draw.modelView;
    s.eye = mul(float4(point, 1), float4x4(v.x, v.y, v.z, v.w)).xyz;
    return s;
}

[shader("vertex")]
Surface pbrRigged([[vk::location(0)]] float3 point : POSITION,
                  [[vk::location(1)]] float4 colour : COLOR,
                  [[vk::location(2)]] float3 normal : NORMAL,
                  [[vk::location(3)]] float4 tangent : TANGENT,
                  [[vk::location(4)]] float2 uv : TEXCOORD0,
                  [[vk::location(5)]] float4 weights : BLENDWEIGHT)
{
#ifdef VIEWER_GL
    __requirePrelude("mat4 getObjectSkinnedTransform();");
#endif
    Columns v = draw.modelView;
    float4x4 posed = mul(skinTransform(weights), float4x4(v.x, v.y, v.z, v.w));
    precise float4 eye = mul(float4(point, 1), posed);
    // Preserve endpoint subtraction, including at high world coordinates.
    float3 n = mul(float4(normal + point, 1), posed).xyz - eye.xyz;
    float3 t = mul(float4(tangent.xyz + point, 1), posed).xyz - eye.xyz;
    return surface(float4(eye.xyz, 1), n, t, tangent.w, colour, uv);
}
