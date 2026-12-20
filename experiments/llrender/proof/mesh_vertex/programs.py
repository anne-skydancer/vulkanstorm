# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a reference with the pinned skin math and validate final Slang GLSL."""
from pathlib import Path
import re
import subprocess

from driver import FIELDS, ROWS, require
import skin

HERE = Path(__file__).resolve().parent


def reference(*, firestorm=False, strict=False, shadow=False):
    # The driver is free to contract the original expressions. Also test
    # a constrained reference to separate arithmetic from input conversion.
    code = '#version 460\n'
    if strict:
        code += 'invariant gl_Position;\nprecise gl_Position;\n'
    code += skin.reference(firestorm)
    for i, name in enumerate(('pos','norm','tan','packedWeights','tex01','tex2','unused','color','emit')):
        code += f'layout(location={i}) in vec4 {name};\n'
    for i, name in enumerate(FIELDS[1:]):
        code += f'layout(location={i}) out vec4 {name};\n'
        if strict and name in ('eye','viewNormal','viewTangent','shadow','combined'):
            code += f'precise {name};\n'
    code += f'const uint stride = {ROWS}u;\n'
    code += """
layout(std430,binding=0) readonly buffer State { vec4 d[]; };
mat4 matrixAt(uint k) { return mat4(d[k],d[k+1],d[k+2],d[k+3]); }

void main() {
    uint k = uint(gl_BaseInstance)*stride;
    world = vec4(pos.xyz,1);
    normal = vec4(norm.xyz,0);
    tangent = tan;
    weights = packedWeights;
    uv01 = tex01;
    uv2 = vec4(tex2.xy,0,0);
    tint = color;
    glow = emit;
    mat4 view = matrixAt(k);
    mat4 proj = matrixAt(k+4);
    if ((uint(d[k+36].w) & 1u) != 0u) {
        vec3 p, n;
        skinVertex(world.xyz,normal.xyz,tangent,weights,view,proj,p,n,viewTangent,gl_Position);
        eye = vec4(p,1);
        viewNormal = vec4(n,0);
        shadow = skinShadow(world.xyz,weights,matrixAt(k+12),matrixAt(k+16));
        combined = gl_Position;
    } else {
        eye = view * world;
        gl_Position = proj * eye;
        combined = matrixAt(k+8)*world;
        shadow = matrixAt(k+20)*world;
        mat3 nm = mat3(d[k+45].xyz,d[k+46].xyz,d[k+47].xyz);
        viewNormal = vec4(nm*normal.xyz,0);
        viewTangent = vec4(nm*tangent.xyz,tangent.w);
    }
"""
    # Route each actual position through gl_Position as well as a varying.
    # Undo the exchange on readback so all runs have the same column order.
    if firestorm or shadow:
        field = 'combined' if firestorm else 'shadow'
        code += f'    vec4 swap = gl_Position; gl_Position = {field}; {field} = swap;\n'
    return code + '}\n'


def precision_contract(code):
    for name in ('world','rotated','eye','clip','shadow','combined','projected','m'):
        require(re.search(rf'\bprecise (?:vec[34]|mat4x4) {name}_\d+ =', code), name)
    require('invariant gl_Position;' in code and 'precise gl_Position;' in code,
            'lost position qualifiers')


def candidate(work, *, combine=False, shadow=False):
    source = (HERE/'vertex.slang').read_text(encoding='utf-8')
    if shadow:
        require(source.count('return o;') == 1, 'shadow entry')
        source = source.replace('return o;', 'float4 mainClip = o.clip; o.clip = o.shadow; '
                                'o.shadow = mainClip; return o;')
    if combine:
        # Fault injection. A second draw using the GPU-composed MVP must
        # differ from the combined matrix supplied by the CPU.
        original = 'mul(world, matrixAt(k+8))'
        require(source.count(original) == 1, 'combined matrix mutation')
        source = source.replace(original, 'mul(world, mul(view, projection))')
    stem = 'composed' if combine else 'shadow' if shadow else 'candidate'
    (work/f'{stem}.slang').write_text(source, encoding='utf-8')
    def run(*cmd):
        try:
            return subprocess.check_output(cmd, cwd=work, text=True, stderr=subprocess.STDOUT)
        except subprocess.CalledProcessError as e:
            raise RuntimeError(e.output) from e
    file = work/f'{stem}.vert'
    run('slangc',f'{stem}.slang','-I',HERE,'-entry','meshVertex','-target','glsl',
        '-profile','glsl_460','-fp-mode','precise','-line-directive-mode','none','-o',file)
    code = file.read_text(encoding='utf-8')
    require(code.startswith('#version 460\n') and 'gl_BaseInstance' in code and
            re.findall(r'binding = (\d+)',code) == ['0','6'], 'GLSL ABI')
    code = code.replace('#version 460\n',
                        '#version 460\ninvariant gl_Position;\nprecise gl_Position;\n')
    precision_contract(code)
    file.write_text(code, encoding='utf-8', newline='\n')
    for target, flags in [('opengl4.5',['-G']),('vulkan1.2',['-V','--target-env','vulkan1.2'])]:
        run('glslangValidator',*flags,'-S','vert',file,'-o',stem+'.spv')
        run('spirv-val','--target-env',target,stem+'.spv')
        ir = run('spirv-dis',stem+'.spv')
        pos, = re.findall(r'Op(?:Member)?Decorate (%\S+(?: \d+)?) BuiltIn Position\b', ir)
        products = re.findall(r'(%\S+) = OpMatrixTimes(?:Vector|Matrix)\b', ir)
        require(f'Decorate {pos} Invariant' in ir and len(products) >= 14 and
                all(f'OpDecorate {p} NoContraction' in ir for p in products),
                f'{target}: precision lost on matrix products {products}')
    return code


def original_arithmetic(code):
    """Diagnostic only. Preserve the CPU emulation, relax the former GLSL steps."""
    split = code.index('precise vec4 c_')  # first arithmetic in blendColumn
    require(code.index('void coordinates_') < split < code.index('void skinVertex_'),
            'unexpected Slang function order')
    prefix = code[:split].replace('precise gl_Position;', '').replace('invariant gl_Position;', '')
    return prefix + code[split:].replace('precise ', '')
