# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble pinned Firestorm deferred light subjects and inspect their linked GL interfaces.

prepare() is GPU independent. The command-line smoke test links each subject in
a private WGL process. Only hashes, paths and interface data leave the fixture.
"""
import ctypes as C
from contextlib import redirect_stdout
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile
from unittest.mock import patch

from inventory import ORACLE, SHADER, TAG
from vectors import check


REPO = Path(__file__).resolve().parents[3]
SCRATCH = REPO / '.fixture-tmp/m01'
VERTEX = """#version 460 core
uniform vec3 center;
out vec4 vary_fragcoord;
out vec3 trans_center;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2.-1.,0.,1.);
    vary_fragcoord = gl_Position;
    trans_center = center;
}
"""
SUPPORT = ('class1/deferred/globalF.glsl', 'class1/environment/srgbF.glsl',
           'class1/deferred/deferredUtil.glsl', 'class1/deferred/gbufferUtil.glsl')
# Linking support modules as one fragment object requires coalescing shared
# declarations. Check types and constant initializers before dropping a duplicate.
DECL = re.compile(r'^(?:uniform|const)\s+\w+\s+(\w+)\b[^;\n]*;', re.MULTILINE)


def _assemble(main, modules):
    seen = {m[1]: m[0][:-1].split() for m in DECL.finditer(main)}

    def unique(match):
        name, declaration = match[1], match[0][:-1].split()
        if name in seen:
            check(seen[name] == declaration, 'inconsistent shader declaration', name)
            return ''
        seen[name] = declaration
        return match[0]

    return '\n'.join([main, *(DECL.sub(unique, module) for module in modules)])


def prepare(directory: Path, light_count=2, *, all_counts=False):
    """Write the reference subjects, optionally with every batch size."""
    directory = Path(directory).resolve()
    check(directory.is_relative_to(SCRATCH.resolve()), 'use .fixture-tmp/m01 for shader subjects')
    check(type(light_count) is int and 1 <= light_count <= 16, 'unsupported multi-light count')
    directory.mkdir(parents=True, exist_ok=True)
    sources = {}
    mains = {}

    def git(*args):
        return subprocess.check_output(['git', *args], cwd=REPO)

    def load(path):
        raw = git('show', ORACLE+':'+path)
        sources[path] = hashlib.sha256(raw).hexdigest()
        return raw.decode('utf-8')

    def write(name, source):
        data = source.encode('utf-8')
        (directory/name).write_bytes(data)
        return hashlib.sha256(data).hexdigest()

    check(git('rev-parse', TAG+'^{commit}').decode().strip() == ORACLE, 'unexpected reference')
    manager = load('indra/llrender/llshadermgr.cpp')
    # Use the viewer's injected G-buffer definitions directly, including its
    # material flag predicates and struct layout.
    injected = re.findall(r'strdup\(\s*("(?:#define (?:GET_)?GBUFFER_FLAG|struct GBufferInfo)[^"]+")\s*\)', manager)
    check(len(injected) == 6, 'missing pinned G-buffer definitions')
    header = '#version 460 core\n' + ''.join(json.loads(s) for s in injected)
    modules = [load(SHADER+path) for path in SUPPORT]
    # Exclude the unrelated base-light / atmosphere and water tail. All
    # active library functions are retained intact, without substitute bodies.
    before, marker, _ = modules[2].partition('\nvec3 pbrBaseLight(')
    check(marker, 'missing deferred utility boundary')
    modules[2] = before
    result = dict(tag=TAG, oracle=ORACLE, source_sha256=sources, vertex_sha256=write('oracle.vert', VERTEX),
                  scope='Synthetic fullscreen triangle and eye-space centers. Original class3 fragments with '
                        'class1 libraries and default emissive-enabled G-buffer definitions. '
                        'Coalesced shared declarations. Excluded unused atmosphere and water tail.',
                  subjects={})
    batches = [(f'multi{n}', 'multiPointLightF', {'LIGHT_COUNT': n}) for n in range(1,17)] if all_counts else [
        ('multi', 'multiPointLightF', {'LIGHT_COUNT': light_count})]
    for kind, filename, permutation in (
            ('point', 'pointLightF', {}),
            ('spot', 'spotLightF', {}),
            *batches,
            ('multispot', 'spotLightF', {'MULTI_SPOTLIGHT': 1})):
        path = SHADER+'class3/deferred/'+filename+'.glsl'
        if path not in mains:
            mains[path] = load(path)
        main = mains[path]
        # add_common_permutations in the pinned llviewershadermgr.cpp and
        # RenderEnableEmissiveBuffer in the pinned app_settings/settings.xml.
        defines = {'HAS_EMISSIVE': 1, **permutation}
        prefix = header + ''.join(f'#define {k} {v}\n' for k,v in defines.items())
        fragment = prefix + _assemble(main, modules)
        check(fragment.count(main) == 1, 'subject changed', kind)
        digest = write(f'oracle-{kind}.frag', fragment)
        result['subjects'][kind] = dict(path=path, defines=defines, assembled_sha256=digest)
    return result


def verify(directory: Path, light_count=2):
    """Compile and reflect in a standalone process, without launching a viewer."""
    result = prepare(directory, light_count)
    with patch('sys.argv', ['gl_test_context.py']), redirect_stdout(sys.stderr):
        ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    fn,u,i,p = ctx['fn'],C.c_uint,C.c_int,C.c_void_p
    get_uniform = fn('glGetActiveUniform', None, u,u,i,p,p,p,p)
    output = fn('glGetFragDataLocation', i,u,C.c_char_p)
    types = {0x1404:'int', 0x1406:'float', 0x8B50:'vec2', 0x8B51:'vec3',
             0x8B52:'vec4', 0x8B5C:'mat4', 0x8B5E:'sampler2D', 0x8B60:'samplerCube'}
    result.update(device=ctx['get_string'](0x1F01).decode(), gl=ctx['get_string'](0x1F02).decode())
    vertex = (directory/'oracle.vert').read_text(encoding='utf-8')
    for kind, subject in result['subjects'].items():
        fragment = (directory/f'oracle-{kind}.frag').read_text(encoding='utf-8')
        program = ctx['program']([(0x8B31, vertex), (0x8B30, fragment)])
        check(output(program,b'frag_color') == 0, 'unexpected output location', kind)
        count, capacity = i(),i()
        ctx['program_iv'](program,0x8B86,C.byref(count))
        ctx['program_iv'](program,0x8B87,C.byref(capacity))
        uniforms = {}
        for index in range(count.value):
            name, size, gl_type = C.create_string_buffer(capacity.value),i(),u()
            get_uniform(program,index,capacity.value,None,C.byref(size),C.byref(gl_type),name)
            uniforms[name.value.decode()] = dict(type=types[gl_type.value], size=size.value)
        subject['uniforms'] = uniforms
        fn('glDeleteProgram',None,u)(program)
        common = {'diffuseRect', 'specularRect', 'normalMap', 'depthMap', 'inv_proj', 'classic_mode', 'lightFunc'}
        check(ctx['gl'].glGetError() == 0 and common <= uniforms.keys(), 'reflection failed', kind)
        if kind == 'multi':
            for name in ('light[0]', 'light_col[0]'):
                check(uniforms[name] == dict(type='vec4',size=light_count), 'wrong light array', name)
        else:
            check({'center','color','size','falloff'} <= uniforms.keys(), 'missing light inputs', kind)
        if kind.endswith('spot'):
            check({'projectionMap','proj_mat','lightMap','proj_shadow_idx'} <= uniforms.keys(),
                  'missing spotlight inputs', kind)
    check(result['subjects']['spot']['uniforms'] == result['subjects']['multispot']['uniforms'],
          'inconsistent spotlight interfaces')
    return result


if __name__ == '__main__':
    SCRATCH.mkdir(parents=True, exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(SCRATCH)
    with tempfile.TemporaryDirectory(dir=SCRATCH) as tmp:
        print(json.dumps(verify(Path(tmp)), indent=2, sort_keys=True))
