// SPDX-License-Identifier: GPL-3.0-or-later
// Only the direct lamp entry points redirect this symbol. Call the original
// receiver once, retaining its visibility, transmission and distance fade.
#undef sampleProjectorShadow
#ifdef PACKET_LAMP
uniform vec4 lampData[352];
flat in int lampOffset;
#define CONTACT_ORIGIN lampData[lampOffset+9].xyz
#define CONTACT_RESULT vec3
#else
uniform vec3 proj_shadow_origin;
#define CONTACT_ORIGIN proj_shadow_origin
#define CONTACT_RESULT float
#endif

uniform mat4 projection_matrix;
uniform float spot_shadow_reach;
vec4 getPosition(vec2);
vec3 shadowReceiverGeometry(vec2, vec3, vec3, vec3, out float);
CONTACT_RESULT sampleProjectorShadow(vec3, vec3, vec2);

CONTACT_RESULT sampleLampWithContact(vec3 pos, vec3 norm, vec2 screen)
{
    CONTACT_RESULT visibility = sampleProjectorShadow(pos, norm, screen);
    float z = -pos.z;
    vec3 rgb = vec3(visibility);
    if (z <= 0.1 || z >= 18.0 || max(max(rgb.r, rgb.g), rgb.b) <= 0.05)
        return visibility;

    vec3 ray = CONTACT_ORIGIN - pos;
    float distanceToLamp = length(ray);
    vec4 window = contactWindow_0(z, distanceToLamp);
    float reach = spot_shadow_reach > 1.0 ? spot_shadow_reach : 128.0;
    float fade = clamp((reach - length(pos)) / (0.2 * reach), 0.0, 1.0);
    if (window.x <= 0.01 || fade <= 0.0)
        return visibility;

    vec3 direction = ray / distanceToLamp;
    float slope;
    vec3 normal = shadowReceiverGeometry(screen, pos, norm, direction, slope);
    float strength = fade * contactStrength_0(z, dot(normal, direction));
    if (strength <= 0.0)
        return visibility;

    vec3 start = pos + normal * window.y;
    vec3 stepVector = direction * (window.x / 8.0);
    float phase = contactPhase_0(gl_FragCoord.xy);
    float occlusion = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        vec3 p = start + stepVector * (float(i) + phase);
        vec4 clip = projection_matrix * vec4(p, 1.0);
        if (clip.w <= 0.0) break;
        vec2 uv = 0.5 * (clip.xy / clip.w) + 0.5;
        if (any(lessThan(uv, vec2(0.002))) || any(greaterThan(uv, vec2(0.998)))) break;
        occlusion = max(occlusion, contactHit_0(getPosition(uv).z - p.z, window));
        if (occlusion > 0.99) break;
    }
    return visibility * (1.0 - strength * occlusion);
}
