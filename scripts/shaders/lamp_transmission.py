# SPDX-License-Identifier: GPL-3.0-or-later
"""Adapt the validated Slang ray store to Firestorm's existing material and PCF interfaces."""
from shaders.lamps import COMMON, POINT, LICENSE, NOTICE, replace_one


def body(stage):
    start = stage.index('layout(std430, binding = 6)')
    return stage[start:stage.index('layout(location = 0)', start)]


def caster(writer, pbr):
    # The existing local threshold of .95 remains the solid cutoff. Mask
    # batches, sun and Legacy use their original shaders. Store coloured
    # hits only on the otherwise-discarded branch of this one fixed draw.
    sample = 'texture(diffuseMap, vary_texcoord0)' if pbr else 'diffuseLookup(vary_texcoord0)'
    sampler = 'uniform sampler2D diffuseMap;' if pbr else 'uniform float minimum_alpha;'
    # Classic vertex colours are sRGB. PBR factors are already linear.
    colour = ('    surface.a *= vertex_color.a;' if pbr else
              '    if (surface.a < minimum_alpha) discard;\n    surface *= vertex_color;')
    factor = 'vertex_color.rgb' if pbr else 'vec3(1)'
    return LICENSE + NOTICE + sampler + '''
in vec2 vary_texcoord0;
in vec4 vertex_color;
out vec4 frag_color;
uniform vec3 tintFace;
''' + writer + '''
void main()
{
    vec4 surface = ''' + sample + ''';
''' + colour + '''
    if (surface.a < 0.05) discard;
    if (surface.a < 0.95)
    {
        recordTint_0(uint(tintFace.x), uvec2(gl_FragCoord.xy - tintFace.yz), gl_FragCoord.z, surface, ''' + factor + ''');
        discard;
    }
    frag_color = vec4(1.0);
}
'''


# The quad order and reference depths are those of stSpotQuadTile. Remove
# only light that passes the corresponding solid comparison. Never average
# a dark blocker with unrelated tint from a neighbouring ray.
QUAD = """
vec3 tintLoss(uint slot, vec2 uv, float side, vec4 reference, vec4 visible)
{
    if (slot == 0u) return vec3(0);
    ivec2 basePixel = ivec2(floor(uv * side - 0.5));
    const ivec2 order[4] = ivec2[4](ivec2(0,1), ivec2(1,1), ivec2(1,0), ivec2(0,0));
    vec3 lost = vec3(0);
    for (int i = 0; i < 4; ++i)
    {
        if (visible[i] <= 0.0) continue;
        ivec2 p = clamp(basePixel + order[i], ivec2(0), ivec2(int(side)-1));
        lost += visible[i] * (vec3(1.0) - readTint_0(slot, uvec2(p), reference[i]));
    }
    return lost;
}
"""


def receiver(scalar, reader):
    # Keep search, plane fit, tap locations, solid depth comparisons and
    # proxy reconstruction intact. A clear solid kernel still needs tint.
    cut = scalar.index('float stSpotPCF(')
    prefix, text = scalar[:cut], scalar[cut:]
    text = replace_one(text, 'float stSpotPCF(', 'vec3 stSpotPCF(uint tintSlot, ')
    text = replace_one(text, '    float lit = 0.0;', '    float lit = 0.0;\n    vec3 lost = vec3(0);')
    accumulate = '        lit += w * dot(vec4(greaterThanEqual(z, ref)), bw);'
    text = replace_one(text, accumulate, accumulate + '''
        if (tintSlot != 0u)
            lost += w * tintLoss(tintSlot, c.xy + ofs * rf / res, tile.z, ref, vec4(greaterThanEqual(z, ref)) * bw);''')
    text = replace_one(text, 'return lit / w_sum;', 'return max(vec3(lit / w_sum) - lost / w_sum, vec3(0));')
    text = replace_one(text, 'float stSpotFilterTile(', 'vec3 stSpotFilterTile(uint tintSlot, ')
    text = replace_one(text, 'return 1.0; // nothing between the receiver and the light', '''if (tintSlot == 0u) return vec3(1.0);
        // Keep the solid early acceptance. Use its centre ray reference
        // and a bilinear footprint even without a single solid blocker.
        vec4 reference;
        vec2 f;
        vec4 z = stSpotQuadTile(tile, c.xy, c, g, z_bias, rp_max, edge, reference, f);
        vec2 s = f * f * (3.0 - 2.0 * f);
        vec4 bw = vec4((1.0-s.x)*s.y,s.x*s.y,s.x*(1.0-s.y),(1.0-s.x)*(1.0-s.y));
        return max(vec3(0), vec3(1) - tintLoss(tintSlot, c.xy, tile.z, reference, bw * vec4(greaterThanEqual(z,reference))));''')
    text = replace_one(text, 'return stSpotPCF(tile,', 'return stSpotPCF(tintSlot, tile,')
    text = replace_one(text, 'float sampleLampCube(', 'vec3 sampleLampCube(')
    text = replace_one(text, 'float sampleProjectorShadow(', 'vec3 sampleProjectorShadow(')
    text = replace_one(text, 'float sh = stSpotFilterTile(tile,',
                       'vec3 sh = stSpotFilterTile(uint(lampTintAt(face)), tile,')
    text = replace_one(text, 'float shadow = stSpotFilterTile(tile,', '''int tintCell = 0;
    if (cells)
    {
        ivec2 cell = ivec2(clamp(floor(c.xy * proj_shadow_grid.xy), vec2(0), proj_shadow_grid.xy - 1.0));
        tintCell = cell.y * 4 + cell.x;
    }
    vec3 shadow = stSpotFilterTile(uint(lampTintAt(tintCell)), tile,''')
    text = text.replace('return 0.0;', 'return vec3(0);').replace('return 1.0;', 'return vec3(1);')
    text = text.replace('return mix(1.0, sh', 'return mix(vec3(1.0), sh')
    return prefix + reader + QUAD + text


def stages_for_packets(scalar, stages):
    reader, writer = (body(stages['checkTint' + name]) for name in ('Read', 'Write'))
    if 'readTint_0(' not in reader or 'recordTint_0(' not in writer or 'atomicCompSwap' not in writer:
        raise ValueError('tint program binding or entry changed')
    point = scalar[POINT / 'proxyPointF.glsl']
    spot = (POINT / 'spotLightF.glsl').read_text(encoding='utf-8')
    spot = spot.replace('    float shadow = 1.0;', '    vec3 shadow = vec3(1.0);', 1)
    return {
        'receiver': receiver(scalar[COMMON / 'proxyLampF.glsl'], reader),
        'point': replace_one(point, 'float sampleProjectorShadow(', 'vec3 sampleProjectorShadow('),
        'spot': replace_one(spot, 'float sampleProjectorShadow(', 'vec3 sampleProjectorShadow(')
    }, {COMMON / 'tintMaskF.glsl': caster(writer, False), COMMON / 'tintPBRF.glsl': caster(writer, True)}
