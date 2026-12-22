// SPDX-License-Identifier: GPL-3.0-or-later
// Separately linked vertex lighting services. Export order and class
// selection are handled by world_helpers.py, the equations live here.
struct VertexLights
{
    float4 light_position[8];
    float3 light_diffuse[8];
    float4 light_attenuation[8];
    float scene_light_strength;
    float3 primary_light_dir;
};
[[vk::binding(5, 0)]] ConstantBuffer<VertexLights> lamps;

static float3 sunlit_color;
static float3 amblit_color;
static float3 vary_AdditiveColor;
static float3 vary_AtmosAttenuation;

void setSunlitColor(float3 value) { sunlit_color = value; }
void setAmblitColor(float3 value) { amblit_color = value; }
void setAdditiveColor(float3 value) { vary_AdditiveColor = value; }
void setAtmosAttenuation(float3 value) { vary_AtmosAttenuation = value; }
float3 getSunlitColor() { return sunlit_color; }
float3 getAmblitColor() { return amblit_color; }
float3 getAdditiveColor() { return vary_AdditiveColor; }
float3 getAtmosAttenuation() { return vary_AtmosAttenuation; }

__target_intrinsic(glsl, "calcAtmosphericVars")
void air(float3 eye, float3 direction, float factor, out float3 sun, out float3 ambient,
         out float3 scatter, out float3 transmission);

void calcAtmospherics(float3 eye)
{
    float3 sun, ambient, scatter, transmission;
    air(eye, lamps.primary_light_dir, 1, sun, ambient, scatter, transmission);
    setSunlitColor(sun);
    setAmblitColor(ambient);
    setAdditiveColor(scatter);
    setAtmosAttenuation(transmission);
}

float3 atmosAmbient() { return getAmblitColor(); }
float3 atmosAffectDirectionalLight(float amount) { return getSunlitColor() * amount; }
float3 atmosGetDiffuseSunlightColor() { return getSunlitColor(); }
float3 scaleDownLight(float3 value) { return value / lamps.scene_light_strength; }

float calcDirectionalLight(float3 n, float3 l)
{
    return max(dot(n, l), 0.0);
}

float calcPointLightOrSpotLight(float3 eye, float3 n, float4 source, float3 axis, float radius,
                                float falloff, float point)
{
    float3 ray = source.xyz - eye;
    float d = length(ray);
    ray *= 1.0 / d;
    float cone = max(dot(-axis, ray), point);
    return clamp(1.0 / (radius * d), 0.0, 1.0) * (cone * cone) * calcDirectionalLight(n, ray);
}

float4 sumLights(float3 eye, float3 n, float4 tint)
{
    float3 key = lamps.light_position[1].xyz;
    float3 power = lamps.light_diffuse[1];
    float3 lit = power * calcDirectionalLight(n, key);
    lit += power * sqrt(calcDirectionalLight(n, -key) * 0.5 + 0.25);
    return float4(min(lit * tint.rgb, 1.0), tint.a);
}

float4 calcLighting(float3 eye, float3 n, float4 tint)
{
    return sumLights(eye, n, tint);
}

float calcDirectionalSpecular(float3 view, float3 n, float3 l)
{
    return pow(max(dot(reflect(view, n), l), 0.0), 8.0);
}

float calcDirectionalLightSpecular(inout float4 highlights, float3 view, float3 n, float3 l,
                                    float3 power, float attenuation)
{
    highlights.rgb += calcDirectionalSpecular(view, n, l) * power * attenuation;
    return max(dot(n, l), 0.0);
}

float3 calcPointLightSpecular(inout float4 highlights, float3 view, float3 eye, float3 n,
                              float3 source, float radius, float exponent, float3 power)
{
    float3 ray = source - eye;
    float d = length(ray);
    ray *= 1.0 / d;
    float amount = clamp(1.0 / (radius * d), 0.0, 1.0);
    amount *= calcDirectionalLightSpecular(highlights, view, n, ray, power, amount);
    return amount * power;
}

float4 sumLightsSpecular(float3 eye, float3 n, float4 tint, inout float4 gloss)
{
    float4 highlights = 0;
    float3 view = normalize(eye);
    float3 key = lamps.light_diffuse[1];
    // Keep an RGBA accumulator starting at zero radiance. Folding the
    // first key multiply into the next light changes the class-three sum.
    float4 lit = float4(highlights.xyz, tint.a);
    lit.rgb += key * calcDirectionalLightSpecular(gloss, view, n, lamps.light_position[1].xyz, key, 1);
#ifdef LOCAL_LIGHTS
    // Same sequence as the viewer's high lighting class. Class one
    // applies only the key and atmospheric illumination.
    [ForceUnroll]
    for (int i = 2; i < 8; ++i)
        lit.rgb += calcPointLightSpecular(highlights, view, eye, n, lamps.light_position[i].xyz,
                                           lamps.light_attenuation[i].x, lamps.light_attenuation[i].y,
                                           lamps.light_diffuse[i]);
#endif
    lit.rgb = scaleDownLight(lit.rgb);
    lit.rgb += atmosAmbient();
    float direct = calcDirectionalLightSpecular(highlights, view, n, lamps.light_position[0].xyz,
                                                atmosGetDiffuseSunlightColor(), 1);
    lit.rgb += atmosAffectDirectionalLight(direct);
    lit.rgb = min(lit.rgb * tint.rgb, 1.0);
    gloss.rgb = min(gloss.rgb * highlights.rgb, 1.0);
    lit.rgb += gloss.rgb;
    return lit;
}

float4 calcLightingSpecular(float3 eye, float3 n, float4 tint, inout float4 gloss)
{
    return sumLightsSpecular(eye, n, tint, gloss);
}

// Keep all external symbols live for the GLSL object emitter. Only the
// extracted service objects are shipped, never this test entry.
[shader("vertex")]
float4 vertexLighting(float3 p : POSITION, float3 n : NORMAL, float4 tint : COLOR) : SV_Position
{
    calcAtmospherics(p);
    float4 gloss = 1;
    float4 diffuse = calcLighting(p, n, tint);
    float4 shaded = calcLightingSpecular(p, n, tint, gloss);
    float scale = calcPointLightOrSpotLight(p, n, tint, p, 1, 0, 0);
    return (diffuse + shaded + gloss) * scale + float4(getAdditiveColor() + getAtmosAttenuation(), 1);
}
