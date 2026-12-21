# SPDX-License-Identifier: GPL-3.0-or-later
"""Specialize the existing lamp shaders for ordered, instanced packet draws.

Keep the scalar programs as the independent fallback. Only uniform access,
the box fan and physical scratch-layer selection differ in the packet path.
"""
import re

from shaders.lamps import COMMON, POINT, LICENSE, NOTICE, replace_one


ARRAY = 'uniform vec4 lampData[352];\n'  # 8 * lllamp::stride
FRAGMENT = ARRAY + 'flat in int lampOffset;\n'
LIGHT = {
    'size': 'abs(lampData[lampOffset].w)',
    'color': 'lampData[lampOffset+1].rgb',
    'falloff': 'lampData[lampOffset+1].w',
    'proj_shadow_idx': '(int(lampData[lampOffset+2].y)-1)',
}


def matrix(first):
    return 'mat4(' + ', '.join(f'lampData[lampOffset+{i}]' for i in range(first, first+4)) + ')'


SHADOW = {
    'proxyFar': 'lampData[lampOffset+2].w',
    'proj_shadow_matrix': matrix(3),
    'proj_shadow_tile': 'lampData[lampOffset+7]',
    'proj_shadow_light_size': 'lampData[lampOffset+2].zz',
    'proj_shadow_origin': 'lampData[lampOffset+9].xyz',
    'proj_shadow_grid': 'lampData[lampOffset+8]',
}

PROJECTOR = {
    'proj_mat': matrix(32),
    'proj_near': 'lampData[lampOffset+36].w',
    'proj_p': 'lampData[lampOffset+36].xyz',
    'proj_n': 'lampData[lampOffset+37].xyz',
    'proj_focus': 'lampData[lampOffset+37].w',
    'proj_origin': 'lampData[lampOffset+38].xyz',
    'proj_range': 'lampData[lampOffset+38].w',
    'proj_lod': 'lampData[lampOffset+39].x',
    'proj_ambiance': 'lampData[lampOffset+39].y',
    'proj_ambient_lod': 'lampData[lampOffset+39].z',
}


def remove_uniforms(text, names):
    for name in names:
        text, changes = re.subn(r'^uniform \w+ ' + name + r'(?:\[\d+\])?\s*;.*\n', '', text, flags=re.M)
        if changes != 1:
            raise ValueError(f'packet shader needs one uniform named {name}')
    return text


def defines(fields):
    return ''.join(f'#define {k} {v}\n' for k, v in fields.items())


def receiver(text, helpers):
    src = remove_uniforms(text, [*SHADOW, 'proxyBounds', 'proj_shadow_cells'])
    access = FRAGMENT + defines(SHADOW) + helpers + '''
float lampTintAt(int cell)
{
    return lampData[lampOffset+40+cell/4][cell%4];
}
'''
    src = replace_one(src, NOTICE, NOTICE + access)
    src = replace_one(src, 'ivec4 bounds = proxyBounds[face];',
                      'ivec4 bounds = ivec4(lampData[lampOffset+26+face]);')
    src = replace_one(src, 'return proxyVisibility_0(pixel, face, axial, proxyFar);',
                      'int layer = int(lampIndex_0(lampData[lampOffset+9].w, uint(face)));\n'
                      '    return proxyVisibility_0(pixel, layer, axial, proxyFar);')
    src, changed = re.subn(r'\bproj_shadow_cells\[([^]\n]+)\]', r'lampData[lampOffset+10+(\1)]', src)
    if changed < 3 or 'proj_shadow_cells[' in src:
        raise ValueError('missing projector or point cell lookup')
    return src


def vertex(text, helpers):
    src = remove_uniforms(text, ['size', 'center'])
    src = replace_one(src, 'out vec3 trans_center;', 'out vec3 trans_center;\n'
                      'flat out int lampOffset;\n' + ARRAY + helpers)
    src = replace_one(src, 'void main()\n{', '''void main()
{
    lampOffset = gl_InstanceID * 44;
    vec3 center = lampData[lampOffset].xyz;
    float size = lampData[lampOffset].w;''')
    return replace_one(src, 'vec3 p = position*size+center;',
                       'vec3 p = lampCorner_0(lampData[lampOffset+2].x, uint(gl_VertexID))*size+center;')


def point(text):
    src = remove_uniforms(text, LIGHT)
    return replace_one(src, 'void main()', FRAGMENT + defines(LIGHT) + '\nvoid main()')


def spot(text):
    # The common deferred object reads scalar uniforms. Specialize its
    # projector functions with unique names in this program only, leaving
    # all unrelated consumers and the original equations untouched.
    common = (COMMON / 'deferredUtil.glsl').read_text(encoding='utf-8')
    fields = LIGHT | PROJECTOR
    src = remove_uniforms(text, [*fields, 'center'])
    src = replace_one(src, '    c = center;', '    c = lampData[lampOffset].xyz;')
    helpers = ['clipProjectedLightVars', 'getTexture2DLodAmbient', 'getTexture2DLodDiffuse',
               'getProjectedLightAmbiance', 'getProjectedLightDiffuseColor', 'texture2DLodSpecular']
    sections = []
    for name in helpers:
        body = re.findall(r'^(?:bool|vec[34]) ' + name + r'\([^\n]*\n\{.*?^\}', common, flags=re.M | re.S)
        if len(body) != 1:
            raise ValueError(f'check projector function {name}')
        sections.append(body[0])
    # Carry the upstream notice alongside the functions it covers.
    code = (common[:common.index('uniform sampler2D normalMap;')] + 'uniform sampler2D projectionMap;\n'
            + FRAGMENT + defines(fields) + '\n' + '\n\n'.join(sections) + '\n\n')
    src = replace_one(src, 'void main()', code + 'void main()')
    for name in helpers:
        src = re.sub(r'\b' + name + r'\b', 'packet_' + name, src)
    return NOTICE + LICENSE + src


def outputs(scalar, stages, tint):
    check = stages['checkLampPacket']
    index = check.index('uint lampIndex_0(')
    corner = check.index('vec3 lampCorner_0(')
    end = check.index('layout(location = 0)')
    return scalar | {
        COMMON / 'packetLampF.glsl': receiver(tint['receiver'], check[index:corner]),
        POINT / 'packetLightV.glsl': vertex(scalar[POINT / 'proxyPointV.glsl'], check[index:end]),
        POINT / 'packetPointF.glsl': point(tint['point']),
        POINT / 'packetSpotF.glsl': spot(tint['spot']),
    }
