# SPDX-License-Identifier: GPL-3.0-or-later
"""Area 5 end-to-end OpenGL 4.6 producer equivalence, decal, SSBO reflection,
pre-first-view glCopyNamedBufferSubData, CurrentReserve, and 500-chair MDI proof.

Runs directly against the checked-in generated GLSL 460 shaders on Windows WGL
and Linux/WSL Mesa (D3D12 NVIDIA, D3D12 Radeon, and llvmpipe).
"""
import ctypes as C
from itertools import permutations
import json
import math
import os
from pathlib import Path
import struct
import re
import shutil
import subprocess
import tempfile
import sys

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
MAIN_FIXTURE = Path(os.environ.get('TEMP') or os.environ.get('TMPDIR') or (REPO / '.fixture-tmp'))
MAIN_FIXTURE.mkdir(parents=True, exist_ok=True)
for _k in ('TMP', 'TEMP', 'TMPDIR'):
    os.environ[_k] = str(MAIN_FIXTURE)

sys.path.insert(0, str(HERE))
sys.path.insert(0, str(REPO / 'scripts'))

import renderer_pbr_vertex_gl as p
from renderer_pbr_vertex_gl import I, P, S, U, VERTEX, fn, use
from slang_context import get_string
from slang_copy import D24, DEPTH
from slang_gbuffer import FRAGMENT

F = C.c_float
CLASS1 = REPO / 'indra/newview/app_settings/shaders/class1'
MESH_DIR = CLASS1 / 'slang/mesh'
WORLD_DIR = CLASS1 / 'slang/world'
GEOM_DIR = CLASS1 / 'slang/geometry/deferred'

SIZE = 112
SIDE = 8
QUAD_VERTS = (SIDE + 1) * (SIDE + 1)  # 81 unique vertices (< 256 pulled route)
STREAM_VERTS = 289                     # 17x17 = 289 unique vertices (>= 256 VAO stream route)

DISTANCES = (0.3, 2.0, 20.0, 200.0)
ALTITUDES = (0.0, 3576.24)
TILTS = (0.0, 37.0)
MODES = ('static', 'uniform', 'ring')

HIT_FRAG = """#version 460
layout(location = 0) out uint outHit;
void main()
{
    outHit = 1u;
}
"""

MOTION_HIT_FRAG = """#version 460
in vec4 motionPrevious;
layout(location = 0) out uint outHit;
void main()
{
    outHit = (motionPrevious.x != 1.234567e38) ? 1u : 2u;
}
"""

H19_FRAG = """#version 460
int alpha_stochastic_mask(float);
layout(location=0) out uint bits;
void main() { bits = 256u | uint(alpha_stochastic_mask(0.5)); }
"""


def runtime_fixture():
    # Build the production runtime against the current context instead of
    # a viewer precompiled header. The GL loader is the only substituted code.
    compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
    if not compiler:
        raise RuntimeError('A C++20 compiler is required for the runtime fixture')
    render = REPO / 'indra/llrender'
    with tempfile.TemporaryDirectory(dir=MAIN_FIXTURE) as tmp:
        folder = Path(tmp)
        source = (render / 'llmeshgl46.h').read_text(encoding='utf-8')
        (folder / 'llmeshgl46.h').write_text(source, encoding='utf-8')
        (folder / 'llgeometryplatform.h').write_text('#define LL_HAS_GL46_DEVICE 1\n')
        (folder / 'llgl46entry.h').write_text('#define LL_GL46_ENTRY(name) true\n')
        (folder / 'llglheaders.h').write_text('')
        if os.name == 'nt':
            candidates = ([Path(os.environ['GL_INCLUDE_DIR'])] if 'GL_INCLUDE_DIR' in os.environ else [])
            candidates += list(REPO.glob('build-*/packages/include'))
            include = next(path for path in candidates if (path / 'GL/glext.h').exists())
            library = folder / 'runtime.dll'
            options = ['-I', include, '-lopengl32']
            header = '#define NOMINMAX\n#include <windows.h>\n#include <GL/gl.h>\n#include <GL/glext.h>\n'
            for name in sorted(set(re.findall(r'\b(gl[A-Z]\w+)\(', source)) - {'glGetIntegerv'}):
                header += f'static auto {name} = reinterpret_cast<PFN{name.upper()}PROC>(wglGetProcAddress("{name}"));\n'
        else:
            library = folder / 'runtime.so'
            options = ['-fPIC', '-lGL']
            header = '#define GL_GLEXT_PROTOTYPES 1\n#include <GL/glcorearb.h>\n'
        (folder / 'llgl.h').write_text(header)
        subprocess.run([compiler, '-std=c++20', '-O2', '-shared', '-I', folder, '-I', render,
                        HERE / 'mesh_store_runtime_gl.cpp', '-o', library, *options], cwd=folder, check=True)
        module = C.CDLL(str(library))
        try:
            draw = module.drawBusy
            draw.argtypes = [P, P, P, U, U, P, P, P, P, U]
            draw.restype = I
            yield draw
        finally:
            if os.name == 'nt':
                import _ctypes
                _ctypes.FreeLibrary(module._handle)


def production_inputs():
    compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
    if not compiler:
        raise RuntimeError('A C++20 compiler is required for the viewer input fixture')
    with tempfile.TemporaryDirectory(dir=MAIN_FIXTURE) as tmp:
        exe = Path(tmp) / ('inputs.exe' if os.name == 'nt' else 'inputs')
        output = Path(tmp) / 'inputs.bin'
        subprocess.run([compiler, '-std=c++20', '-O2', '-I', REPO / 'indra/llrender',
                        '-I', REPO / 'indra/newview', HERE / 'mesh_store_gpu_inputs.cpp',
                        '-o', exe], check=True)
        subprocess.run([exe, output], check=True)
        inputs = np.fromfile(output, dtype=np.uint32)
    assert inputs.size == 11 * 2048 + 6 + 5
    return inputs[:-11], inputs[-11:-5], inputs[-5:]


CHAIR_FRAG = """#version 460
in vec4 vertex_color;
layout(location = 0) out vec4 outColor;
void main()
{
    outColor = vertex_color;
}
"""

HIGHLIGHT_UV_FRAG = """#version 460
in vec2 vary_texcoord0;
layout(location = 0) out uint outUvBucket;
void main()
{
    outUvBucket = uint(max(round(vary_texcoord0.x * 16.0), 0.0)) + 1u;
}
"""

SUN_TARGET_WIDTH_FRAG = """#version 460
in float target_pos_x;
layout(location = 0) out uint outTargetBucket;
void main()
{
    outTargetBucket = uint(round(abs(target_pos_x))) + 1u;
}
"""

# All world-depth-sharing MeshStore stages + directional sun shadow stages
WORLD_STAGES = (
    ('meshOcclusionV',       ()),
    ('meshHighlightV',       ()),
    ('meshPbrV',             ()),
    ('meshDiffuseV',         ()),
    ('meshBumpV',            ()),
    ('meshPostBumpV',        ()),
    ('meshMaterialV',        ()),
    ('meshMaterialV',        ('HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP')),
    ('meshMaterialV',        ('HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP', 'ALPHA_MOTION')),
    ('meshFullbrightV',      ()),
    ('meshFullbrightV',      ('EMISSIVE',)),
    ('meshFullbrightV',      ('ALPHA_MOTION',)),
    ('meshFullbrightShinyV', ()),
    ('meshPbrGlowV',         ()),
    ('meshAlphaV',           ()),
    ('meshAlphaV',           ('ALPHA_MOTION',)),
    ('meshPbrAlphaV',        ()),
    ('meshPbrAlphaV',        ('ALPHA_MOTION',)),
    ('meshLocalShadowV',     ()),
    ('meshLocalShadowV',     ('MASKED', 'GLTF_MASK')),
)

SUN_STAGES = (
    ('meshSunShadowV',     ()),
    ('meshSunShadowMaskV', ()),
    ('meshSunShadowMaskV', ('GLTF_MASK',)),
)


def checked(tag):
    err = fn('glGetError', U)()
    assert err == 0, (tag, hex(err))


def specialize(text, flags):
    defs = ''.join(f'#define {f} 1\n' for f in flags)
    return text.replace('#version 460\n', '#version 460\n' + defs, 1)


def mesh_stage_sources(stage_name, flags):
    src = specialize((MESH_DIR / f'{stage_name}.glsl').read_text(encoding='utf-8'), flags)
    units = [(VERTEX, src)]
    if stage_name in ('meshPbrV', 'meshPbrGlowV', 'meshPbrAlphaV', 'meshHighlightV') or 'GLTF_MASK' in flags:
        units.append((VERTEX, (WORLD_DIR / 'textureUtilV.glsl').read_text(encoding='utf-8')))
    if stage_name in ('meshFullbrightV', 'meshFullbrightShinyV'):
        for helper in ('atmosphericsVarsV.glsl', '../post/srgbF.glsl',
                       'atmosphericsFuncs.glsl', 'atmosphericsV.glsl'):
            units.append((VERTEX, (WORLD_DIR / helper).resolve().read_text(encoding='utf-8')))
    return units


def link_program(stages, frag_src=HIT_FRAG, tf_varyings=None, legacy_attribs=False):
    prog = p.program([*stages, (FRAGMENT, frag_src)])
    if legacy_attribs:
        for name, loc in p.ATTRIBS.items():
            fn('glBindAttribLocation', None, U, U, C.c_char_p)(prog, loc, name.encode('ascii'))
    if tf_varyings:
        arr = (C.c_char_p * len(tf_varyings))(*(v.encode('ascii') for v in tf_varyings))
        fn('glTransformFeedbackVaryings', None, U, I, P, U)(prog, len(tf_varyings), arr, 0x8C8C)  # INTERLEAVED
    fn('glLinkProgram', None, U)(prog)
    ok = I()
    fn('glGetProgramiv', None, U, U, P)(prog, 0x8B82, C.byref(ok))
    if not ok.value:
        length = I()
        fn('glGetProgramiv', None, U, U, P)(prog, 0x8B84, C.byref(length))
        buf = C.create_string_buffer(max(length.value, 1))
        fn('glGetProgramInfoLog', None, U, I, P, P)(prog, len(buf), None, buf)
        raise RuntimeError(buf.value.decode('utf-8', errors='replace'))
    return prog


def reflect_ssbo_blocks(prog):
    GL_SHADER_STORAGE_BLOCK = 0x92E6
    GL_NUM_ACTIVE_VARIABLES = 0x9304
    GL_REFERENCED_BY_VERTEX_SHADER = 0x9306
    GL_REFERENCED_BY_FRAGMENT_SHADER = 0x930A
    count = I()
    fn('glGetProgramInterfaceiv', None, U, U, U, P)(prog, GL_SHADER_STORAGE_BLOCK, 0x92F5, C.byref(count))
    props = (U * 3)(GL_NUM_ACTIVE_VARIABLES, GL_REFERENCED_BY_VERTEX_SHADER, GL_REFERENCED_BY_FRAGMENT_SHADER)
    v_blocks = 0
    c_blocks = 0
    for idx in range(count.value):
        vals = (I * 3)()
        length = I()
        fn('glGetProgramResourceiv', None, U, U, U, I, P, I, P, P)(
            prog, GL_SHADER_STORAGE_BLOCK, idx, 3, props, 3, C.byref(length), vals)
        if vals[0] <= 0:
            continue
        if vals[1]:
            v_blocks += 1
        if vals[1] or vals[2]:
            c_blocks += 1
    return v_blocks, c_blocks


def build_grid_mesh(grid_side, distance):
    # (grid_side + 1)^2 unique vertices, grid_side^2 * 2 triangles
    coords = np.linspace(-1.0, 1.0, grid_side + 1, dtype=np.float32)
    gx, gy = np.meshgrid(coords, coords, indexing='xy')
    a = gx.ravel()
    b = gy.ravel()
    nv = a.size
    pos = np.zeros((nv, 4), dtype=np.float32)
    pos[:, 0] = a * (0.35 * distance)
    pos[:, 1] = b * (0.35 * distance)
    pos[:, 2] = (0.012 * a * a - 0.008 * b * b) * distance
    pos[:, 3] = 1.0

    shading = np.zeros((nv, 12), dtype=np.float32)
    shading[:, 2] = 1.0    # normal.z
    shading[:, 4] = 1.0    # tangent.x
    shading[:, 7] = 1.0    # tangent.w
    shading[:, 8] = a * 0.5 + 0.5
    shading[:, 9] = b * 0.5 + 0.5

    # Include high joint ordinals (joints 108 & 109 near limit 110) + fractional weights
    weights = np.zeros((nv, 4), dtype=np.float32)
    w0 = np.clip(0.5 + 0.375 * a, 0.05, 0.95).astype(np.float32)
    w1 = (1.0 - w0).astype(np.float32)
    weights[:, 0] = 0.0 + w0
    weights[:, 1] = 1.0 + w1

    tris = []
    stride = grid_side + 1
    for y in range(grid_side):
        for x in range(grid_side):
            v00 = y * stride + x
            v10 = v00 + 1
            v01 = v00 + stride
            v11 = v01 + 1
            tris.extend((v00, v10, v11, v00, v11, v01))
    idx_u16 = np.array(tris, dtype=np.uint16)
    idx_u32 = np.array(tris, dtype=np.uint32)
    return pos, shading, weights, idx_u16, idx_u32


def sse_affine_bake(model_cols, local_xyz):
    # Exact IEEE-754 float32 pairwise order matching LLMatrix4a::affineTransformSSE & Slang affinePlace
    m0 = model_cols[0, :3].astype(np.float32)
    m1 = model_cols[1, :3].astype(np.float32)
    m2 = model_cols[2, :3].astype(np.float32)
    m3 = model_cols[3, :3].astype(np.float32)
    vx = local_xyz[:, 0:1].astype(np.float32)
    vy = local_xyz[:, 1:2].astype(np.float32)
    vz = local_xyz[:, 2:3].astype(np.float32)
    x = np.multiply(vx, m0, dtype=np.float32)
    y = np.multiply(vy, m1, dtype=np.float32)
    z = np.multiply(vz, m2, dtype=np.float32)
    xy = np.add(x, y, dtype=np.float32)
    zw = np.add(z, m3, dtype=np.float32)
    return np.add(xy, zw, dtype=np.float32)


def make_placement_bytes(height, dx=0.03125, dy=-0.015625, yaw_deg=11.0):
    rad = math.radians(yaw_deg)
    c = np.float32(math.cos(rad))
    s = np.float32(math.sin(rad))
    model = np.array([
        [c,  s, 0.0, 0.0],
        [-s, c, 0.0, 0.0],
        [0.0, 0.0, 1.0, 0.0],
        [dx, dy, height, 1.0],
    ], dtype=np.float32)
    direction = model[:3, :].copy()
    previous = model.copy()
    scale = np.array([1.0, 1.0, 1.0, 0.0], dtype=np.float32)
    meta = np.array([1, 1, 42, 1], dtype=np.uint32)
    raw = model.tobytes() + direction.tobytes() + previous.tobytes() + scale.tobytes() + meta.tobytes()
    assert len(raw) == 208
    return model, raw


def make_look_bytes(tint_rgba=0xFFFFFFFF, rank=0):
    anim = np.eye(4, dtype=np.float32)
    cos_mask = np.array([1.0, 1.0, 1.0, 0.0], dtype=np.float32)
    sin_bump = np.zeros(4, dtype=np.float32)
    xforms = np.array([[1.0, 1.0, 0.0, 0.0]] * 3, dtype=np.float32)
    packed = np.array([tint_rgba, 0x3F000000, 1, rank & 7], dtype=np.uint32)
    extra = np.array([0, 0x3EB33333, 0x12345678, 1], dtype=np.uint32)
    raw = (anim.tobytes() + cos_mask.tobytes() + sin_bump.tobytes() +
           xforms.tobytes() + packed.tobytes() + extra.tobytes())
    assert len(raw) == 176
    return raw


def make_order_bytes(place_row, look_row, first_vertex, region_slot=1, tex_slot=0,
                     tint=(255, 255, 255, 255), glow=(0, 0, 0, 64),
                     first_src_tri=0, first_tri_in_draw=0):
    tex_and_region = (tex_slot & 0xFF) | ((region_slot & 0xFF) << 8)
    raw = struct.pack('<4B4B6I',
                      *tint, *glow,
                      place_row, look_row, first_vertex, tex_and_region,
                      first_src_tri, first_tri_in_draw)
    assert len(raw) == 32
    return raw


def make_view_block_bytes(view_col_major, proj_col_major, region_offset=(128.0, 64.0, 0.0)):
    # MeshViewBlock: projection[4] (64B) + regionModelView[64] (1024B) +
    # regionCombined[64] (1024B) + regionNormal[48] (768B) + viewMeta (16B) + viewParams (16B) = 2912B
    v_mat = view_col_major.reshape((4, 4)).T  # row-standard numpy mat from GL column-major
    p_mat = proj_col_major.reshape((4, 4)).T
    reg = np.eye(4, dtype=np.float32)
    reg[:3, 3] = np.array(region_offset, dtype=np.float32)

    mv_arr = np.zeros((64, 4), dtype=np.float32)
    mvp_arr = np.zeros((64, 4), dtype=np.float32)
    nrm_arr = np.zeros((48, 4), dtype=np.float32)

    for slot in range(16):
        m = v_mat if slot == 0 else (v_mat @ reg).astype(np.float32)
        mp = (p_mat @ m).astype(np.float32)
        inv_t = np.linalg.inv(m[:3, :3]).T.astype(np.float32)
        mv_arr[slot * 4:(slot + 1) * 4] = m.T
        mvp_arr[slot * 4:(slot + 1) * 4] = mp.T
        nrm_arr[slot * 3 + 0, :3] = inv_t[:, 0]
        nrm_arr[slot * 3 + 1, :3] = inv_t[:, 1]
        nrm_arr[slot * 3 + 2, :3] = inv_t[:, 2]

    meta = np.array([1, 0, 0, 0], dtype=np.uint32)
    params = np.array([0.0, 0.1, 0.0, 0.0], dtype=np.float32)
    raw = (proj_col_major.astype(np.float32).tobytes() +
           mv_arr.tobytes() + mvp_arr.tobytes() + nrm_arr.tobytes() +
           meta.tobytes() + params.tobytes())
    assert len(raw) == 2912
    reg_mv_col_major = mv_arr[4:8].ravel().copy()
    reg_mvp_col_major = mvp_arr[4:8].ravel().copy()
    return raw, reg_mv_col_major, reg_mvp_col_major


def camera_matrices(height, distance, tilt, region_offset=(128.0, 64.0, 0.0)):
    a = math.radians(tilt)
    c, s = math.cos(a), math.sin(a)
    rx, ry, rz = region_offset
    th = height + rz
    # Camera looks directly at the placed mesh center (rx + 0.03125, ry - 0.015625, th)
    cx = rx + 0.03125
    cy = ry - 0.015625
    view = np.array([
        [1.0, 0.0, 0.0, -cx],
        [0.0,   c,  -s, -c * cy + s * th],
        [0.0,   s,   c, -s * cy - c * th - distance],
        [0.0, 0.0, 0.0, 1.0],
    ], dtype=np.float32)
    n, f = 0.1, 512.0
    proj = np.array([
        [1.65, 0.0, 0.0, 0.0],
        [0.0, 1.65, 0.0, 0.0],
        [0.0, 0.0, -(f + n) / (f - n), -2.0 * f * n / (f - n)],
        [0.0, 0.0, -1.0, 0.0],
    ], dtype=np.float32)
    return view.T.ravel().copy(), proj.T.ravel().copy()


def create_mesh_vao(pos_buf, sh_buf, wt_buf, ord_buf, idx_buf, pulled, weighted):
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    vbuf = fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)
    en = fn('glEnableVertexArrayAttrib', None, U, U)
    fmt = fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)
    ifmt = fn('glVertexArrayAttribIFormat', None, U, U, I, U, U)
    abind = fn('glVertexArrayAttribBinding', None, U, U, U)
    div = fn('glVertexArrayBindingDivisor', None, U, U, U)
    ebuf = fn('glVertexArrayElementBuffer', None, U, U)

    if not pulled:
        vbuf(vao, 0, pos_buf, 0, 16)
        en(vao, 0); fmt(vao, 0, 3, 0x1406, 0, 0); abind(vao, 0, 0)
        vbuf(vao, 1, sh_buf, 0, 48)
        en(vao, 1); fmt(vao, 1, 3, 0x1406, 0, 0);  abind(vao, 1, 1)
        en(vao, 2); fmt(vao, 2, 4, 0x1406, 0, 16); abind(vao, 2, 1)
        en(vao, 3); fmt(vao, 3, 2, 0x1406, 0, 32); abind(vao, 3, 1)
        if weighted:
            vbuf(vao, 2, wt_buf, 0, 16)
            en(vao, 4); fmt(vao, 4, 4, 0x1406, 0, 0); abind(vao, 4, 2)

    vbuf(vao, 3, ord_buf, 0, 32)
    div(vao, 3, 1)
    en(vao, 5); fmt(vao, 5, 4, 0x1401, 1, 0);   abind(vao, 5, 3)   # GL_UNSIGNED_BYTE normalized
    en(vao, 6); fmt(vao, 6, 4, 0x1401, 1, 4);   abind(vao, 6, 3)
    en(vao, 7); ifmt(vao, 7, 4, 0x1405, 8);     abind(vao, 7, 3)   # GL_UNSIGNED_INT
    en(vao, 8); ifmt(vao, 8, 2, 0x1405, 24);    abind(vao, 8, 3)
    if idx_buf:
        ebuf(vao, idx_buf)
    return vao.value


def create_fbo(w, h, color_internal=0x8232):
    fbo, depth, col = U(), U(), U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    for tex, fmt, att in ((depth, D24, 0x8D00), (col, color_internal, 0x8CE0)):
        fn('glCreateTextures', None, U, I, P)(0x0DE1, 1, C.byref(tex))
        fn('glTextureStorage2D', None, U, I, U, I, I)(tex, 1, fmt, w, h)
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, att, tex, 0)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fbo, 0x8D40) == 0x8CD5
    return fbo.value, depth.value, col.value


def read_tex_u32(tex, w, h, is_depth=False):
    arr = np.empty((h, w), dtype=np.uint32)
    fn('glGetTextureImage', None, U, I, U, U, I, P)(
        tex, 0, DEPTH if is_depth else 0x8D94, 0x1405, arr.nbytes, arr.ctypes.data)
    return arr


def read_tex_u8(tex, w, h, rgba=False):
    arr = np.empty((h, w, 4) if rgba else (h, w), dtype=np.uint8)
    fn('glGetTextureImage', None, U, I, U, U, I, P)(
        tex, 0, 0x1908 if rgba else 0x8D94, 0x1401, arr.nbytes, arr.ctypes.data)
    return arr


def run_suite():
    renderer = get_string(0x1F01).decode('utf-8', errors='replace')
    version = get_string(0x1F02).decode('utf-8', errors='replace')
    print(f'GL_RENDERER: {version} | {renderer}', flush=True)
    requested = os.environ.get('MESA_D3D12_DEFAULT_ADAPTER_NAME')
    if requested:
        assert 'D3D12' in renderer and requested in renderer, renderer

    summary = {
        'renderer': renderer,
        'clip_vectors': 0,
        'clip_mismatch': 0,
        'world_d24_pixels': 0,
        'world_d24_mismatch': 0,
        'sun_d24_pixels': 0,
        'sun_d24_mismatch': 0,
        'decal_overlap_pixels': 0,
        'decal_lost_pixels': 0,
        'decal_extra_pixels': 0,
        'rank_permutations': 0,
        'shell_checks': 0,
        'cross_256_decal_lost': 0,
        'h19_split_mismatch': 0,
        'h12_fallback_mismatch': 0,
        'o2_copy_views_verified': 0,
        'o2_reserve_spills_verified': 0,
        'chair_500_instances_verified': 0,
    }

    # -----------------------------------------------------------------------
    # Link reference #709 shaders (pbrStatic, pbrRigged, shadowV, shadowSkinnedV)
    # -----------------------------------------------------------------------
    tex_util = (WORLD_DIR / 'textureUtilV.glsl').read_text(encoding='utf-8')
    skin_uni = (WORLD_DIR / 'objectSkinV.glsl').read_text(encoding='utf-8')
    skin_ring = (WORLD_DIR / 'objectSkinRingV.glsl').read_text(encoding='utf-8')
    ref_world = {
        'static': link_program([(VERTEX, (WORLD_DIR / 'pbrStatic.glsl').read_text(encoding='utf-8')),
                                (VERTEX, tex_util)], legacy_attribs=True),
        'uniform': link_program([(VERTEX, (WORLD_DIR / 'pbrRigged.glsl').read_text(encoding='utf-8')),
                                 (VERTEX, tex_util), (VERTEX, skin_uni)], legacy_attribs=True),
        'ring': link_program([(VERTEX, (WORLD_DIR / 'pbrRigged.glsl').read_text(encoding='utf-8')),
                              (VERTEX, tex_util), (VERTEX, skin_ring)], legacy_attribs=True),
    }
    ref_world_tf = {
        'static': link_program([(VERTEX, (WORLD_DIR / 'pbrStatic.glsl').read_text(encoding='utf-8')),
                                (VERTEX, tex_util)], tf_varyings=['gl_Position'], legacy_attribs=True),
        'uniform': link_program([(VERTEX, (WORLD_DIR / 'pbrRigged.glsl').read_text(encoding='utf-8')),
                                 (VERTEX, tex_util), (VERTEX, skin_uni)], tf_varyings=['gl_Position'], legacy_attribs=True),
        'ring': link_program([(VERTEX, (WORLD_DIR / 'pbrRigged.glsl').read_text(encoding='utf-8')),
                              (VERTEX, tex_util), (VERTEX, skin_ring)], tf_varyings=['gl_Position'], legacy_attribs=True),
    }
    ref_sun = {
        'static': link_program([(VERTEX, (GEOM_DIR / 'shadowV.glsl').read_text(encoding='utf-8'))], legacy_attribs=True),
        'uniform': link_program([(VERTEX, (GEOM_DIR / 'shadowSkinnedV.glsl').read_text(encoding='utf-8')),
                                 (VERTEX, skin_uni)], legacy_attribs=True),
        'ring': link_program([(VERTEX, (GEOM_DIR / 'shadowSkinnedV.glsl').read_text(encoding='utf-8')),
                              (VERTEX, skin_ring)], legacy_attribs=True),
    }

    # -----------------------------------------------------------------------
    # Link ALL Area 5 MeshStore world & sun variants (both MESH_PULL and VAO stream)
    # and run H12 SSBO reflection checks on every single linked program!
    # -----------------------------------------------------------------------
    mesh_progs = {'static': {}, 'skinned': {}}
    mesh_tf_progs = {'static': {}, 'skinned': {}}
    sun_progs = {'static': {}, 'skinned': {}}

    for skin_key, skin_flag in (('static', ()), ('skinned', ('HAS_SKIN',))):
        for stage, extra in WORLD_STAGES:
            if stage == 'meshLocalShadowV' and skin_key == 'skinned':
                continue
            for pull in (True, False):
                flags = (('MESH_PULL',) if pull else ()) + skin_flag + extra
                label = f"{stage}{''.join('+' + e for e in extra)}/{'pull' if pull else 'stream'}"
                units = mesh_stage_sources(stage, flags)
                frag = MOTION_HIT_FRAG if 'ALPHA_MOTION' in extra else HIT_FRAG
                prog = link_program(units, frag_src=frag)
                vb, cb = reflect_ssbo_blocks(prog)
                if pull:
                    assert 2 <= vb <= 6 and cb == vb, (label, vb, cb)
                else:
                    assert 1 <= vb <= 3 and cb == vb, (label, vb, cb)
                mesh_progs[skin_key][label] = (prog, pull)
                if stage in ('meshPbrV', 'meshAlphaV', 'meshMaterialV', 'meshDiffuseV') and not extra:
                    mesh_tf_progs[skin_key][label] = (link_program(units, tf_varyings=['gl_Position']), pull)

        for stage, extra in SUN_STAGES:
            for pull in (True, False):
                flags = (('MESH_PULL',) if pull else ()) + skin_flag + extra
                label = f"{stage}{''.join('+' + e for e in extra)}/{'pull' if pull else 'stream'}"
                units = mesh_stage_sources(stage, flags)
                frag = MOTION_HIT_FRAG if 'ALPHA_MOTION' in extra else HIT_FRAG
                prog = link_program(units, frag_src=frag)
                vb, cb = reflect_ssbo_blocks(prog)
                assert (vb <= 6 if pull else vb <= 3), (label, vb, cb)
                sun_progs[skin_key][label] = (prog, pull)

    checked('link_and_reflect_all')
    print(f"Linked & SSBO-reflected {len(mesh_progs['static']) + len(mesh_progs['skinned']) + len(sun_progs['static']) + len(sun_progs['skinned'])} Area 5 MeshStore variants", flush=True)

    fbo, depth_tex, hit_tex = create_fbo(SIZE, SIZE, 0x8232)  # R8UI
    fn('glBindFramebuffer', None, U, U)(0x8D40, fbo)
    fn('glViewport', None, I, I, I, I)(0, 0, SIZE, SIZE)
    fn('glEnable', None, U)(0x0B71)      # GL_DEPTH_TEST
    fn('glDepthFunc', None, U)(0x0203)   # GL_LEQUAL

    bind_base = fn('glBindBufferBase', None, U, U, U)
    bind_range = fn('glBindBufferRange', None, U, U, U, S, S)
    draw_inst = fn('glDrawElementsInstancedBaseVertexBaseInstance', None, U, I, U, P, I, I, U)
    draw_mdi = fn('glMultiDrawElementsIndirect', None, U, U, P, I, I)
    clear = fn('glClear', None, U)
    clear_uiv = fn('glClearBufferuiv', None, U, I, P)
    poly = fn('glPolygonOffset', None, F, F)
    zero4 = (U * 4)(0, 0, 0, 0)

    # Indirect command buffer for MDI draws (must have GL_DYNAMIC_STORAGE_BIT = 0x0100 for glNamedBufferSubData!)
    mdi_name = U()
    fn('glCreateBuffers', None, I, P)(1, C.byref(mdi_name))
    fn('glNamedBufferStorage', None, U, S, P, U)(mdi_name, 16 * 20, None, 0x0100)
    mdi_buf = mdi_name.value

    # -----------------------------------------------------------------------
    # 1 & 2. Producer Equivalence + Decals across Distances, Altitudes, Tilts & Modes
    # -----------------------------------------------------------------------
    ref_vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(ref_vao))

    for mode in MODES:
        is_skin = (mode != 'static')
        skin_key = 'skinned' if is_skin else 'static'
        for height in ALTITUDES:
            for dist in DISTANCES:
                pos81, sh81, wt81, idx16, idx32 = build_grid_mesh(SIDE, dist)
                num_idx = idx16.size
                base_v_pad = 13  # nonzero slice.vertex offset inside MeshStore page!
                pos_padded = np.vstack([np.zeros((base_v_pad, 4), dtype=np.float32), pos81])
                sh_padded = np.vstack([np.zeros((base_v_pad, 12), dtype=np.float32), sh81])
                wt_padded = np.vstack([np.zeros((base_v_pad, 4), dtype=np.float32), wt81])
                orig_padded = np.zeros((base_v_pad + pos81.shape[0], 8), dtype=np.float32)
                orig_padded[base_v_pad:, :4] = pos81
                orig_padded[base_v_pad:, 4:8] = sh81[:, :4]
                priv_uv = sh81[:, 8:10].copy()

                model_cols, place_bytes = make_placement_bytes(height if not is_skin else 0.0)
                # Pad 2 dummy placement rows before row 2 and 3 dummy look rows before row 3
                place_slab = (b'\x00' * (208 * 2)) + place_bytes
                looks_list = [make_look_bytes(rank=r) for r in range(4)]
                look_slab = (b'\x00' * (176 * 3)) + b''.join(looks_list)

                # Pad 5 dummy OrderRecords so baseInstance = 5 is nonzero!
                reg_slot = 0 if is_skin else 1
                orders_raw = (b'\x00' * (32 * 5)) + b''.join(
                    make_order_bytes(2, 3 + r, base_v_pad, region_slot=reg_slot) for r in range(4)
                )

                # Build #709 reference unindexed triangle VBO (exact CPU SSE affine bake for static!)
                tri_idx = idx32
                baked_xyz = pos81[:, :3] if is_skin else sse_affine_bake(model_cols, pos81[:, :3])
                ref_verts = np.zeros((num_idx, 24), dtype=np.float32)
                ref_verts[:, :3] = baked_xyz[tri_idx]
                ref_verts[:, 3:7] = 1.0
                ref_verts[:, 8:11] = sh81[tri_idx, :3]
                ref_verts[:, 12:16] = sh81[tri_idx, 4:8]
                ref_verts[:, 16:18] = sh81[tri_idx, 8:10]
                ref_verts[:, 20:24] = wt81[tri_idx]

                # Joint pose buffer (110 joints at offset p.OFFSET)
                pose = np.zeros((p.OFFSET + 110, 3, 4), dtype=np.float32)
                pose[p.OFFSET:, :, :3] = np.eye(3, dtype=np.float32)
                pose[p.OFFSET:, 2, 3] = height + 0.015625
                pose[p.OFFSET + 0, 2, 0] = -0.035
                pose[p.OFFSET + 1, 2, 0] = 0.052
                pose[p.OFFSET + 1, 1, 0] = 0.017

                b_pos = p.create_buffer(pos_padded)
                b_sh = p.create_buffer(sh_padded)
                b_wt = p.create_buffer(wt_padded)
                b_orig = p.create_buffer(orig_padded)
                b_puv = p.create_buffer(priv_uv)
                b_i16 = p.create_buffer(idx16)
                b_i32 = p.create_buffer(idx32)
                b_place = p.create_buffer(np.frombuffer(place_slab, dtype=np.uint8))
                b_look = p.create_buffer(np.frombuffer(look_slab, dtype=np.uint8))
                b_ord = p.create_buffer(np.frombuffer(orders_raw, dtype=np.uint8))
                b_ref = p.create_buffer(ref_verts)
                b_pose = p.create_buffer(pose)

                vao_pull_16 = create_mesh_vao(b_pos, b_sh, b_wt, b_ord, b_i16, True, is_skin)
                vao_stream_32 = create_mesh_vao(b_pos, b_sh, b_wt, b_ord, b_i32, False, is_skin)

                for tilt in TILTS:
                    reg_off = (0.0, 0.0, 0.0) if is_skin else (128.0, 64.0, 0.0)
                    view_cm, proj_cm = camera_matrices(height, dist, tilt, reg_off)
                    view_bytes, reg_mv_cm, reg_mvp_cm = make_view_block_bytes(view_cm, proj_cm, reg_off)
                    # Pad UBO by 256 bytes so glBindBufferRange tests nonzero offset!
                    ubo_raw = (b'\x00' * 256) + view_bytes
                    b_ubo = p.create_buffer(np.frombuffer(ubo_raw, dtype=np.uint8))

                    ref_mv = view_cm if is_skin else reg_mv_cm
                    ref_mvp = (proj_cm.reshape((4, 4)).T @ view_cm.reshape((4, 4)).T).T.ravel().astype(np.float32) if is_skin else reg_mvp_cm

                    def bind_ref(prog, is_sun=False):
                        use(prog)
                        fn('glBindVertexArray', None, U)(ref_vao.value)
                        fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(ref_vao.value, 0, b_ref, 0, 96)
                        for idx, (cnt, off) in enumerate(((3, 0), (4, 12), (3, 32), (4, 48), (2, 64), (4, 80))):
                            loc = (0, 3, 2, 11, 8, 9)[idx] if False else None
                        # Use renderer_pbr_vertex_gl attribute setup on ref_vao
                        en = fn('glEnableVertexArrayAttrib', None, U, U)
                        fmt = fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)
                        ab = fn('glVertexArrayAttribBinding', None, U, U, U)
                        for loc, cnt, off in ((p.ATTRIBS['position'], 3, 0),
                                              (p.ATTRIBS['diffuse_color'], 4, 12),
                                              (p.ATTRIBS['normal'], 3, 32),
                                              (p.ATTRIBS['tangent'], 4, 48),
                                              (p.ATTRIBS['texcoord0'], 2, 64)):
                            en(ref_vao.value, loc); fmt(ref_vao.value, loc, cnt, 0x1406, 0, off); ab(ref_vao.value, loc, 0)
                        if is_skin:
                            wloc = 9  # weight4 reserved location in LLShaderMgr
                            gloc = fn('glGetAttribLocation', I, U, C.c_char_p)(prog, b'weight4')
                            if gloc >= 0:
                                en(ref_vao.value, gloc); fmt(ref_vao.value, gloc, 4, 0x1406, 0, 80); ab(ref_vao.value, gloc, 0)
                        if is_sun and not is_skin:
                            p.matrix(prog, 'modelview_projection_matrix', 4, ref_mvp)
                        else:
                            if fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'modelview_matrix') >= 0:
                                p.matrix(prog, 'modelview_matrix', 4, ref_mv)
                            if fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'projection_matrix') >= 0:
                                p.matrix(prog, 'projection_matrix', 4, proj_cm)
                            if fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'modelview_projection_matrix') >= 0:
                                p.matrix(prog, 'modelview_projection_matrix', 4, ref_mvp)
                        if is_skin:
                            bind_base(p.SSBO, 7, b_pose)
                            dp_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'displayPose')
                            if mode == 'ring' and dp_loc >= 0:
                                fn('glUniform1i', None, I, I)(dp_loc, (p.OFFSET << 8) | 110)
                            else:
                                if dp_loc >= 0:
                                    fn('glUniform1i', None, I, I)(dp_loc, 0)
                                p.matrix(prog, 'matrixPalette', '3x4', pose[p.OFFSET:], 110)

                    def bind_mesh_prog(prog, pulled, stage_label, rank=0, use_mdi=False):
                        use(prog)
                        bind_range(0x8A11, 8, b_ubo, 256, 2912)  # GL_UNIFORM_BUFFER slot 8
                        bind_base(p.SSBO, 0, b_place)
                        bind_base(p.SSBO, 1, b_look)
                        aux = b_puv if 'meshPostBumpV' in stage_label else (b_orig if is_skin else 0)
                        bind_base(p.SSBO, 2, aux)
                        bind_base(p.SSBO, 3, b_pos if pulled else 0)
                        bind_base(p.SSBO, 4, b_sh if pulled else 0)
                        bind_base(p.SSBO, 5, b_wt if (pulled and is_skin) else 0)
                        stw_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'shadow_target_width')
                        if stw_loc >= 0:
                            fn('glUniform1f', None, I, F)(stw_loc, 1024.0)
                        hc_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'highlight_channel')
                        if hc_loc >= 0:
                            fn('glUniform1i', None, I, I)(hc_loc, 0)
                        if is_skin:
                            bind_base(p.SSBO, 7, b_pose)
                            dp_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'displayPose')
                            if mode == 'ring':
                                fn('glUniform1i', None, I, I)(dp_loc, (p.OFFSET << 8) | 110)
                            else:
                                fn('glUniform1i', None, I, I)(dp_loc, 0)
                                p.matrix(prog, 'matrixPalette', '3x4', pose[p.OFFSET:], 110)
                        mv_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'motionValid')
                        if mv_loc >= 0:
                            fn('glUniform1i', None, I, I)(mv_loc, 110 if is_skin else 1)
                            if fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'motionModelView') >= 0:
                                p.matrix(prog, 'motionModelView', 4, ref_mv)
                            if fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'motionProjection') >= 0:
                                p.matrix(prog, 'motionProjection', 4, proj_cm)
                            if is_skin and fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'motionPalette[0]') >= 0:
                                p.matrix(prog, 'motionPalette', '3x4', pose[p.OFFSET:], 110)
                        fn('glBindVertexArray', None, U)(vao_pull_16 if pulled else vao_stream_32)
                        idx_type = 0x1403 if pulled else 0x1405  # U16 on pull, U32 on stream
                        base_v = 0 if pulled else base_v_pad
                        base_inst = 5 + rank
                        if use_mdi:
                            cmd = np.array([num_idx, 1, 0, base_v, base_inst], dtype=np.uint32)
                            fn('glNamedBufferSubData', None, U, S, S, P)(mdi_buf, 0, cmd.nbytes, cmd.ctypes.data)
                            fn('glBindBuffer', None, U, U)(0x8F3F, mdi_buf)  # GL_DRAW_INDIRECT_BUFFER
                            draw_mdi(0x0004, idx_type, None, 1, 20)
                        else:
                            draw_inst(0x0004, num_idx, idx_type, None, 1, base_v, base_inst)

                    # A. Transform-feedback bit-exact clip vector check (#709 vs MeshStore pull & stream)
                    if dist in (0.3, 200.0) and tilt == 37.0:
                        tf_out = p.create_buffer(np.zeros((num_idx, 4), dtype=np.float32))
                        bind_ref(ref_world_tf[mode])
                        bind_base(0x8C8E, 0, tf_out)  # GL_TRANSFORM_FEEDBACK_BUFFER
                        fn('glEnable', None, U)(0x8C89)  # RASTERIZER_DISCARD
                        fn('glBeginTransformFeedback', None, U)(0x0004)
                        fn('glDrawArrays', None, U, I, I)(0x0004, 0, num_idx)
                        fn('glEndTransformFeedback', None)()
                        fn('glDisable', None, U)(0x8C89)
                        ref_clip = np.empty((num_idx, 4), dtype=np.uint32)
                        fn('glGetNamedBufferSubData', None, U, S, S, P)(tf_out, 0, ref_clip.nbytes, ref_clip.ctypes.data)

                        for label, (tf_prog, pulled) in mesh_tf_progs[skin_key].items():
                            bind_base(0x8C8E, 0, tf_out)
                            fn('glEnable', None, U)(0x8C89)
                            use(tf_prog)
                            bind_range(0x8A11, 8, b_ubo, 256, 2912)
                            bind_base(p.SSBO, 0, b_place)
                            bind_base(p.SSBO, 1, b_look)
                            bind_base(p.SSBO, 2, b_orig if is_skin else 0)
                            bind_base(p.SSBO, 3, b_pos if pulled else 0)
                            bind_base(p.SSBO, 4, b_sh if pulled else 0)
                            bind_base(p.SSBO, 5, b_wt if (pulled and is_skin) else 0)
                            if is_skin:
                                bind_base(p.SSBO, 7, b_pose)
                                dp_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(tf_prog, b'displayPose')
                                if mode == 'ring':
                                    fn('glUniform1i', None, I, I)(dp_loc, (p.OFFSET << 8) | 110)
                                else:
                                    fn('glUniform1i', None, I, I)(dp_loc, 0)
                                    p.matrix(tf_prog, 'matrixPalette', '3x4', pose[p.OFFSET:], 110)
                            fn('glBindVertexArray', None, U)(vao_pull_16 if pulled else vao_stream_32)
                            fn('glBeginTransformFeedback', None, U)(0x0004)
                            draw_inst(0x0004, num_idx, 0x1403 if pulled else 0x1405, None, 1, 0 if pulled else base_v_pad, 5)
                            fn('glEndTransformFeedback', None)()
                            fn('glDisable', None, U)(0x8C89)
                            got_clip = np.empty((num_idx, 4), dtype=np.uint32)
                            fn('glGetNamedBufferSubData', None, U, S, S, P)(tf_out, 0, got_clip.nbytes, got_clip.ctypes.data)
                            mism = int(np.any(got_clip != ref_clip, axis=1).sum())
                            summary['clip_vectors'] += num_idx
                            summary['clip_mismatch'] += mism
                            assert mism == 0, ('TF clip mismatch', mode, height, dist, label, mism)
                        bind_base(0x8C8E, 0, 0)
                        fn('glDeleteBuffers', None, I, P)(1, C.byref(U(tf_out)))

                    # B. World D24 raster + GL_LEQUAL decal overlap against #709 reference base!
                    clear(0x100)
                    clear_uiv(0x1800, 0, zero4)
                    bind_ref(ref_world[mode])
                    fn('glDrawArrays', None, U, I, I)(0x0004, 0, num_idx)
                    ref_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)
                    ref_mask = read_tex_u8(hit_tex, SIZE, SIZE) != 0
                    assert int(ref_mask.sum()) > (SIZE * SIZE) // 12, (mode, height, dist, tilt, int(ref_mask.sum()))

                    for idx_stage, (label, (mprog, pulled)) in enumerate(mesh_progs[skin_key].items()):
                        use_mdi = (idx_stage % 2 == 0)
                        clear(0x100)
                        bind_mesh_prog(mprog, pulled, label, rank=0, use_mdi=use_mdi)
                        got_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)
                        dm = int((got_d24 != ref_d24).sum())
                        summary['world_d24_pixels'] += ref_d24.size
                        summary['world_d24_mismatch'] += dm
                        assert dm == 0, ('World D24 mismatch', mode, height, dist, tilt, label, dm)

                        # Draw MeshStore decal directly over #709 reference depth buffer under GL_LEQUAL!
                        clear(0x100)
                        clear_uiv(0x1800, 0, zero4)
                        bind_ref(ref_world[mode])
                        fn('glDrawArrays', None, U, I, I)(0x0004, 0, num_idx)
                        clear_uiv(0x1800, 0, zero4)
                        bind_mesh_prog(mprog, pulled, label, rank=0, use_mdi=not use_mdi)
                        vis = read_tex_u8(hit_tex, SIZE, SIZE) != 0
                        lost = int((ref_mask & ~vis).sum())
                        extra = int((~ref_mask & vis).sum())
                        summary['decal_overlap_pixels'] += int(ref_mask.sum())
                        summary['decal_lost_pixels'] += lost
                        summary['decal_extra_pixels'] += extra
                        assert lost == 0 and extra == 0, ('Decal LEQUAL loss', mode, height, dist, tilt, label, lost, extra)

                    # C. Directional Sun Shadow D24 Parity (49-sun-parity.md: unrigged omits Invariant!)
                    clear(0x100)
                    bind_ref(ref_sun[mode], is_sun=True)
                    fn('glDrawArrays', None, U, I, I)(0x0004, 0, num_idx)
                    sun_ref_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)

                    for label, (sprog, pulled) in sun_progs[skin_key].items():
                        clear(0x100)
                        bind_mesh_prog(sprog, pulled, label, rank=0, use_mdi=True)
                        got_sun = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)
                        sm = int((got_sun != sun_ref_d24).sum())
                        summary['sun_d24_pixels'] += sun_ref_d24.size
                        summary['sun_d24_mismatch'] += sm
                        assert sm == 0, ('Sun D24 mismatch', mode, height, dist, tilt, label, sm)

                    # D. Case A / B signed +/-0.5 mm shell at 0.3 m + Case C 4-rank permutations at 2.0 m
                    if dist == 0.3 and tilt == 37.0:
                        for sign in (-1.0, 1.0):
                            shell_pos = pos_padded.copy()
                            shell_pos[base_v_pad:, 2] += np.float32(0.0005 * sign)
                            b_shell = p.create_buffer(shell_pos)
                            vao_shell = create_mesh_vao(b_shell, b_sh, b_wt, b_ord, b_i16, True, is_skin)
                            clear(0x100)
                            bind_mesh_prog(mesh_progs[skin_key]['meshPbrV/pull'][0], True, 'meshPbrV/pull')
                            clear_uiv(0x1800, 0, zero4)
                            aprog = mesh_progs[skin_key]['meshAlphaV/pull'][0]
                            use(aprog)
                            bind_base(p.SSBO, 3, b_shell)
                            fn('glBindVertexArray', None, U)(vao_shell)
                            draw_inst(0x0004, num_idx, 0x1403, None, 1, 0, 5)
                            vis = read_tex_u8(hit_tex, SIZE, SIZE) != 0
                            inner = vis[SIZE // 3:2 * SIZE // 3, SIZE // 3:2 * SIZE // 3]
                            assert np.all(inner == (sign > 0)), ('Shell +/-0.5mm failed', mode, height, sign, int(inner.sum()))
                            fn('glDeleteVertexArrays', None, I, P)(1, C.byref(U(vao_shell)))
                            fn('glDeleteBuffers', None, I, P)(1, C.byref(U(b_shell)))
                            summary['shell_checks'] += 1

                    if dist == 2.0 and tilt == 37.0:
                        fn('glEnable', None, U)(0x8037)  # GL_POLYGON_OFFSET_FILL
                        rank_stages = ('meshAlphaV/pull', 'meshPbrAlphaV/stream',
                                       'meshMaterialV+HAS_NORMAL_MAP+HAS_SPECULAR_MAP/pull',
                                       'meshFullbrightV/stream')
                        clear(0x100)
                        poly(-1.0 / 256.0, -1.0 - 5.0 * 3.0)
                        rp3, pull3 = mesh_progs[skin_key][rank_stages[3]]
                        bind_mesh_prog(rp3, pull3, rank_stages[3], rank=3)
                        exp_rank_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)

                        for perm in permutations(range(4)):
                            clear(0x100)
                            for r in perm:
                                poly(-1.0 / 256.0, -1.0 - 5.0 * r)
                                rprog, rpull = mesh_progs[skin_key][rank_stages[r]]
                                bind_mesh_prog(rprog, rpull, rank_stages[r], rank=r)
                            assert np.array_equal(exp_rank_d24, read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)), (mode, perm)
                            summary['rank_permutations'] += 1

                        # Negative control without rank offset must differ
                        clear(0x100)
                        poly(-1.0 / 256.0, -1.0)
                        bind_mesh_prog(rp3, pull3, rank_stages[3], rank=0)
                        assert int((exp_rank_d24 != read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)).sum()) > 0
                        fn('glDisable', None, U)(0x8037)

                    fn('glDeleteBuffers', None, I, P)(1, C.byref(U(b_ubo)))

                for va in (vao_pull_16, vao_stream_32):
                    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(U(va)))
                bufs = (U * 12)(b_pos, b_sh, b_wt, b_orig, b_puv, b_i16, b_i32, b_place, b_look, b_ord, b_ref, b_pose)
                fn('glDeleteBuffers', None, I, P)(12, bufs)
        checked(f'mode_{mode}')
        print(f'PASS mode={mode}: 0 clip mismatches, 0 D24 mismatches, 0 LEQUAL decal pixel losses', flush=True)

    # -----------------------------------------------------------------------
    # 3. Cross-255/256 Route Threshold Coincident Decal + H12 Low-Limit Fallback + H19 Split Parity
    # -----------------------------------------------------------------------
    pos289, sh289, wt289, _, idx289 = build_grid_mesh(16, 2.0)  # 17x17 = 289 vertices (>= 256 stream)
    # Build a 225-vertex (< 256 pulled) sub-patch sharing the EXACT inner 14x14 vertices of the 17x17 grid!
    sub_mask = np.zeros((17, 17), dtype=bool)
    sub_mask[1:16, 1:16] = True  # 15x15 = 225 vertices (< 256!)
    flat_indices = np.flatnonzero(sub_mask.ravel())
    pos225 = pos289[flat_indices].copy()
    sh225 = sh289[flat_indices].copy()
    wt225 = wt289[flat_indices].copy()
    sub_tris = []
    for y in range(14):
        for x in range(14):
            v00 = y * 15 + x
            sub_tris.extend((v00, v00 + 1, v00 + 16, v00, v00 + 16, v00 + 15))
    idx225 = np.array(sub_tris, dtype=np.uint16)

    _, place_b = make_placement_bytes(0.0)
    look_b = make_look_bytes()
    ord_b = make_order_bytes(0, 0, 0, region_slot=1)
    v_cm, p_cm = camera_matrices(0.0, 2.0, 37.0)
    vb_bytes, _, _ = make_view_block_bytes(v_cm, p_cm)

    bp289, bs289, bw289, bi289 = map(p.create_buffer, (pos289, sh289, wt289, idx289))
    bp225, bs225, bw225, bi225 = map(p.create_buffer, (pos225, sh225, wt225, idx225))
    bpl = p.create_buffer(np.frombuffer(place_b, dtype=np.uint8))
    blk = p.create_buffer(np.frombuffer(look_b, dtype=np.uint8))
    bor = p.create_buffer(np.frombuffer(ord_b, dtype=np.uint8))
    bub = p.create_buffer(np.frombuffer(vb_bytes, dtype=np.uint8))

    vao289_stream = create_mesh_vao(bp289, bs289, bw289, bor, bi289, False, False)
    vao225_pull = create_mesh_vao(bp225, bs225, bw225, bor, bi225, True, False)
    vao225_stream = create_mesh_vao(bp225, bs225, bw225, bor, bi225, False, False)

    # Draw 289-vert base via >=256 VAO stream, then 225-vert coincident decal via <256 SSBO pull!
    clear(0x100)
    clear_uiv(0x1800, 0, zero4)
    bind_range(0x8A11, 8, bub, 0, 2912)
    bind_base(p.SSBO, 0, bpl)
    bind_base(p.SSBO, 1, blk)
    use(mesh_progs['static']['meshPbrV/stream'][0])
    fn('glBindVertexArray', None, U)(vao289_stream)
    draw_inst(0x0004, idx289.size, 0x1405, None, 1, 0, 0)

    # Expected decal mask when drawn alone
    clear_uiv(0x1800, 0, zero4)
    use(mesh_progs['static']['meshDiffuseV/pull'][0])
    bind_base(p.SSBO, 3, bp225)
    bind_base(p.SSBO, 4, bs225)
    fn('glBindVertexArray', None, U)(vao225_pull)
    draw_inst(0x0004, idx225.size, 0x1403, None, 1, 0, 0)
    pull_over_stream_hit = read_tex_u8(hit_tex, SIZE, SIZE)
    pull_over_stream_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)

    # Compare against 225-vert decal drawn alone AND drawn via H12 fallback VAO stream!
    clear(0x100)
    clear_uiv(0x1800, 0, zero4)
    draw_inst(0x0004, idx225.size, 0x1403, None, 1, 0, 0)
    alone_hit = read_tex_u8(hit_tex, SIZE, SIZE)
    alone_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)
    cross_lost = int(((alone_hit != 0) & (pull_over_stream_hit == 0)).sum())
    summary['cross_256_decal_lost'] = cross_lost
    assert cross_lost == 0, ('Cross 255/256 decal lost pixels', cross_lost)

    # H12 low-SSBO-limit fallback: render same <256 mesh through stream variant and prove pixel parity!
    clear(0x100)
    clear_uiv(0x1800, 0, zero4)
    use(mesh_progs['static']['meshDiffuseV/stream'][0])
    bind_base(p.SSBO, 3, 0)
    bind_base(p.SSBO, 4, 0)
    fn('glBindVertexArray', None, U)(vao225_stream)
    draw_inst(0x0004, idx225.size, 0x1403, None, 1, 0, 0)
    h12_d24 = read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True)
    h12_mism = int((h12_d24 != alone_d24).sum())
    summary['h12_fallback_mismatch'] = h12_mism
    assert h12_mism == 0, ('H12 low-limit fallback mismatch', h12_mism)

    for draw_busy in runtime_fixture():
        for pull in (True, False):
            use(mesh_progs['static']['meshDiffuseV/' + ('pull' if pull else 'stream')][0])
            clear(0x100)
            clear_uiv(0x1800, 0, zero4)
            status = draw_busy(pos225.ctypes.data, sh225.ctypes.data, idx225.ctypes.data,
                               len(pos225), idx225.size, vb_bytes, place_b, look_b, ord_b, int(pull))
            assert status == 0, ('mesh_store_runtime_gl.cpp verification failed at line', status)
            checked('busy order and view rings')
            assert np.array_equal(read_tex_u8(hit_tex, SIZE, SIZE), alone_hit)
            assert np.array_equal(read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True), alone_d24)
    summary['current_reserve_draws'] = 2
    bind_range(0x8A11, 8, bub, 0, 2912)
    bind_base(p.SSBO, 0, bpl)
    bind_base(p.SSBO, 1, blk)
    masks, routes, cmd500 = production_inputs()
    for i, pull in enumerate(routes):
        n = 255 + (i % 3)
        take = np.r_[np.arange(225), np.full(n - 225, 224)]
        for dtype, index_type in ((np.uint16, 0x1403), (np.uint32, 0x1405)):
            indices = np.where(idx225 == 224, n - 1, idx225).astype(dtype)
            bp, bs, bw, bi = map(p.create_buffer, (pos225[take], sh225[take], wt225[take], indices))
            vao = create_mesh_vao(bp, bs, bw, bor, bi, bool(pull), False)
            use(mesh_progs['static']['meshDiffuseV/' + ('pull' if pull else 'stream')][0])
            bind_base(p.SSBO, 3, bp if pull else 0)
            bind_base(p.SSBO, 4, bs if pull else 0)
            fn('glBindVertexArray', None, U)(vao)
            clear(0x100)
            clear_uiv(0x1800, 0, zero4)
            draw_inst(4, indices.size, index_type, None, 1, 0, 0)
            assert np.array_equal(read_tex_u8(hit_tex, SIZE, SIZE), alone_hit), (n, i, dtype)
            assert np.array_equal(read_tex_u32(depth_tex, SIZE, SIZE, is_depth=True), alone_d24), (n, i, dtype)
    summary['h12_boundary_draws'] = len(routes) * 2

    # H19. Use the actual eight-sample mask and viewer table. The negative control
    # deliberately loses the ordinal after triangle 40, as the first draft did.
    fbo32, d32, c32 = create_fbo(SIZE, SIZE, 0x8236)
    fn('glBindFramebuffer', None, U, U)(0x8D40, fbo32)
    sampler = U()
    fn('glCreateTextures', None, U, I, P)(0x0DE1, 1, C.byref(sampler))
    fn('glTextureStorage2D', None, U, I, U, I, I)(sampler, 1, 0x8236, 2048, 11)
    for param in (0x2800, 0x2801):
        fn('glTextureParameteri', None, U, U, I)(sampler, param, 0x2600)
    fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
        sampler, 0, 0, 0, 2048, 11, 0x8D94, 0x1405, masks.ctypes.data)
    fn('glBindTextureUnit', None, U, U)(0, sampler)
    # Isolate the Mesa D3D12 diagnostic R32UI readback issue from the
    # pre-first-view test below. No synchronization in the rendering path.
    if 'D3D12' in renderer:
        fn('glFinish', None)()
    ords = b''.join(make_order_bytes(0, 0, 0, first_src_tri=k) for k in (0, 0, 40))
    split_orders = p.create_buffer(np.frombuffer(ords, dtype=np.uint8))
    commands = np.array([120, 1, 0, 0, 1, idx225.size - 120, 1, 120, 0, 2], dtype=np.uint32)
    fn('glNamedBufferSubData', None, U, S, S, P)(mdi_buf, 0, commands.nbytes, commands.ctypes.data)
    fn('glBindBuffer', None, U, U)(0x8F3F, mdi_buf)

    def capture(mode):
        clear(0x100)
        clear_uiv(0x1800, 0, zero4)
        if mode == 'mdi':
            draw_mdi(4, 0x1403, None, 2, 20)
        elif mode == 'whole':
            draw_inst(4, idx225.size, 0x1403, None, 1, 0, 0)
        else:
            draw_inst(4, 120, 0x1403, None, 1, 0, 1)
            draw_inst(4, idx225.size - 120, 0x1403, C.c_void_p(240), 1, 0, 2 if mode == 'split' else 0)
        if 'D3D12' in renderer:
            fn('glFinish', None)()
        result = np.empty((SIZE, SIZE), dtype=np.uint32)
        fn('glReadPixels', None, I, I, I, I, U, U, P)(0, 0, SIZE, SIZE, 0x8D94, 0x1405, result.ctypes.data)
        checked('H19 ' + mode)
        return result

    post = CLASS1 / 'slang/post'
    summary['h19_mask_checks'] = 0
    summary['h19_negative_changed'] = 0
    for pull in (True, False):
        bind_base(p.SSBO, 3, bp225 if pull else 0)
        bind_base(p.SSBO, 4, bs225 if pull else 0)
        vao = create_mesh_vao(bp225, bs225, bw225, split_orders, bi225, pull, False)
        fn('glBindVertexArray', None, U)(vao)
        expected = {}
        for ref, helper in ((True, post / 'alphaStochasticF.glsl'), (False, MESH_DIR / 'meshCoverageF.glsl')):
            stages = mesh_stage_sources('meshAlphaV', ('MESH_PULL',) if pull else ())
            stages += [(FRAGMENT, path.read_text(encoding='utf-8'))
                       for path in (helper, post / 'stochasticSampleF.glsl')]
            prog = link_program(stages, frag_src=H19_FRAG)
            use(prog)

            def uniform(name, value):
                loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, name.encode())
                assert loc >= 0, name
                fn('glUniform1i', None, I, I)(loc, value)

            for key, value in dict(stoch_masks=0, st_mode=2, st_seed=19, st_samples=8, st_samples_hw=8).items():
                uniform(key, value)
            for frame in (0, 1, 2, 7):
                uniform('st_frame', frame)
                if ref:
                    image = expected[frame] = capture('whole')
                    assert (image > 0).sum() > 500
                    assert {int(x).bit_count() for x in np.unique(image[image > 0] & 255)} == {4}
                    continue
                wrong = capture('missing ordinal')
                changed = int((wrong != expected[frame]).sum())
                assert changed > 0 and np.array_equal(wrong > 0, expected[frame] > 0)
                summary['h19_negative_changed'] += changed
                for mode in ('whole', 'split', 'mdi'):
                    diff = int((capture(mode) != expected[frame]).sum())
                    summary['h19_mask_checks'] += 1
                    summary['h19_split_mismatch'] += diff
                    assert diff == 0, (mode, pull, frame, diff)

    # -----------------------------------------------------------------------
    # 4. O2.2 Pre-First-View glCopyNamedBufferSubData (Coherent & Explicit-Flush, No Barrier)
    #    + O2.3 CurrentReserve Spill + 500-Chair Single-Command Instanced MDI Proof!
    # -----------------------------------------------------------------------
    fbo_rgba, d_rgba, c_rgba = create_fbo(256, 256, 0x8058)  # RGBA8
    fn('glBindFramebuffer', None, U, U)(0x8D40, fbo_rgba)
    fn('glViewport', None, I, I, I, I)(0, 0, 256, 256)
    chair_prog = link_program(mesh_stage_sources('meshDiffuseV', ('MESH_PULL',)), frag_src=CHAIR_FRAG)

    # Small quad per chair, 500 chairs arranged on a 25x20 grid in region space!
    q_pos = np.array([[-0.03, -0.03, 0.0, 1.0],
                      [ 0.03, -0.03, 0.0, 1.0],
                      [ 0.03,  0.03, 0.0, 1.0],
                      [-0.03,  0.03, 0.0, 1.0]], dtype=np.float32)
    q_sh = np.zeros((4, 12), dtype=np.float32)
    q_sh[:, 2] = 1.0
    q_idx = np.array([0, 1, 2, 0, 2, 3], dtype=np.uint16)
    bq_pos, bq_sh, bq_idx = map(p.create_buffer, (q_pos, q_sh, q_idx))

    num_chairs = 500
    chair_places = bytearray()
    chair_looks = bytearray()
    chair_orders = bytearray()
    for ci in range(num_chairs):
        gx = (ci % 25 - 12.0) * 0.09
        gy = (ci // 25 - 9.5) * 0.09
        _, pb = make_placement_bytes(0.0, dx=gx, dy=gy, yaw_deg=0.0)
        chair_places.extend(pb)
        chair_looks.extend(make_look_bytes())
        tint = (1 + 10 * (ci % 25), 1 + 12 * (ci // 25), 127, 255)
        chair_orders.extend(make_order_bytes(ci, ci, 0, region_slot=1, tint=tint))

    # Persistent device slabs (GL_DYNAMIC_STORAGE_BIT) + persistent mapped primary ring + CurrentReserve ring
    slab_bufs = (U * 5)()
    fn('glCreateBuffers', None, I, P)(5, slab_bufs)
    storage = fn('glNamedBufferStorage', None, U, S, P, U)
    storage(slab_bufs[0], len(chair_places), bytes(chair_places), 0x0100)  # Placements slab
    storage(slab_bufs[1], len(chair_looks), bytes(chair_looks), 0x0100)    # Looks slab
    storage(slab_bufs[2], len(chair_orders), bytes(chair_orders), 0x0100)  # Orders buffer

    # Primary ring (explicit-flush mode!) intentionally sized to 208 bytes so row #2 spills to CurrentReserve!
    prim_flags = 0x02 | 0x40  # WRITE | PERSISTENT
    resv_flags = 0x02 | 0x40 | 0x80  # WRITE | PERSISTENT | COHERENT
    storage(slab_bufs[3], 208, None, prim_flags)
    storage(slab_bufs[4], 4096, None, resv_flags)
    prim_ptr = fn('glMapNamedBufferRange', P, U, S, S, U)(slab_bufs[3], 0, 208, prim_flags | 0x10)  # FLUSH_EXPLICIT
    resv_ptr = fn('glMapNamedBufferRange', P, U, S, S, U)(slab_bufs[4], 0, 4096, resv_flags)
    assert prim_ptr and resv_ptr

    # Edit chair 0 via primary explicit-flush ring and chair 499 via CurrentReserve spill before first view!
    _, edit0 = make_placement_bytes(0.0, dx=-12.0 * 0.09, dy=-9.5 * 0.09, yaw_deg=15.0)
    _, edit499 = make_placement_bytes(0.0, dx=12.0 * 0.09, dy=10.5 * 0.09, yaw_deg=-15.0)
    C.memmove(prim_ptr, edit0, 208)
    fn('glFlushMappedNamedBufferRange', None, U, S, S)(slab_bufs[3], 0, 208)
    C.memmove(resv_ptr, edit499, 208)

    copy_sub = fn('glCopyNamedBufferSubData', None, U, U, S, S, S)
    copy_sub(slab_bufs[3], slab_bufs[0], 0, 0, 208)
    copy_sub(slab_bufs[4], slab_bufs[0], 0, 499 * 208, 208)
    summary['o2_reserve_spills_verified'] = 1

    # Immediately render 500 chairs in ONE instanced MDI command (instances = 500) with NO barrier!
    vc_cm, pc_cm = camera_matrices(0.0, 2.2, 0.0)
    vbc_bytes, _, _ = make_view_block_bytes(vc_cm, pc_cm)
    b_chair_ubo = p.create_buffer(np.frombuffer(vbc_bytes, dtype=np.uint8))
    vao_chairs = create_mesh_vao(bq_pos, bq_sh, 0, slab_bufs[2], bq_idx, True, False)

    use(chair_prog)
    bind_range(0x8A11, 8, b_chair_ubo, 0, 2912)
    bind_base(p.SSBO, 0, slab_bufs[0])
    bind_base(p.SSBO, 1, slab_bufs[1])
    bind_base(p.SSBO, 2, 0)
    bind_base(p.SSBO, 3, bq_pos)
    bind_base(p.SSBO, 4, bq_sh)
    fn('glBindVertexArray', None, U)(vao_chairs)

    assert cmd500.tolist() == [6, num_chairs, 0, 0, 0]
    fn('glNamedBufferSubData', None, U, S, S, P)(mdi_buf, 0, cmd500.nbytes, cmd500.ctypes.data)
    fn('glBindBuffer', None, U, U)(0x8F3F, mdi_buf)

    for view_idx in range(3):
        clear_col = (F * 4)(0.0, 0.0, 0.0, 0.0)
        fn('glClearBufferfv', None, U, I, P)(0x1800, 0, clear_col)
        clear(0x100)
        draw_mdi(0x0004, 0x1403, None, 1, 20)
        img = read_tex_u8(c_rgba, 256, 256, rgba=True)
        # Count distinct non-black chair tint colors visible across the 256x256 target
        lit = img[img[:, :, 3] > 0]
        assert lit.shape[0] > 4000, ('500-chair MDI lit pixels too low', lit.shape[0])
        packed_colors = (lit[:, 0].astype(np.uint32) |
                         (lit[:, 1].astype(np.uint32) << 8) |
                         (lit[:, 2].astype(np.uint32) << 16))
        distinct = np.unique(packed_colors).size
        assert distinct == num_chairs, ('Missing or duplicated chair identities', distinct)
        if view_idx == 0:
            first_view = img.copy()
        else:
            assert np.array_equal(img, first_view)
        summary['o2_copy_views_verified'] += 1

    # Independent reference, with edited placements supplied from CPU memory
    # and one direct command per chair. A stale first view must differ.
    chair_places[:208] = edit0
    chair_places[499 * 208:] = edit499
    direct_places = p.create_buffer(np.frombuffer(chair_places, dtype=np.uint8))
    bind_base(p.SSBO, 0, direct_places)
    fn('glClearBufferfv', None, U, I, P)(0x1800, 0, clear_col)
    clear(0x100)
    for ci in range(num_chairs):
        draw_inst(4, 6, 0x1403, None, 1, 0, ci)
    assert np.array_equal(first_view, read_tex_u8(c_rgba, 256, 256, rgba=True))
    summary['chair_500_instances_verified'] = num_chairs
    fn('glUnmapNamedBuffer', C.c_ubyte, U)(slab_bufs[3])
    fn('glUnmapNamedBuffer', C.c_ubyte, U)(slab_bufs[4])
    checked('500_chairs_and_o2')

    # -----------------------------------------------------------------------
    # 5. S5 Per-Run Loose Uniforms (highlight_channel & shadow_target_width) Without Touching MeshViewBlock UBO
    # -----------------------------------------------------------------------
    fn('glBindFramebuffer', None, U, U)(0x8D40, fbo32)
    fn('glViewport', None, I, I, I, I)(0, 0, SIZE, SIZE)
    hl_prog = link_program(mesh_stage_sources('meshHighlightV', ('MESH_PULL',)), frag_src=HIGHLIGHT_UV_FRAG)
    sm_prog = link_program(mesh_stage_sources('meshSunShadowMaskV', ('MESH_PULL',)), frag_src=SUN_TARGET_WIDTH_FRAG)
    hl_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(hl_prog, b'highlight_channel')
    sm_loc = fn('glGetUniformLocation', I, U, C.c_char_p)(sm_prog, b'shadow_target_width')
    assert hl_loc >= 0 and sm_loc >= 0, (hl_loc, sm_loc)

    # PBR LookRecord (packed.z = 16 = kLookPbr) with distinct X scales (1.0, 2.0, 3.0, 4.0) across channels 0..3:
    pbr_anim = np.eye(4, dtype=np.float32)
    pbr_cos = np.array([1.0, 1.0, 0.0, 0.0], dtype=np.float32)       # ch0 scale=(1,1) rot=0, ch1 rot=0
    pbr_sin = np.array([0.0, 0.0, 0.0, 0.0], dtype=np.float32)       # ch2 rot=0, ch3 rot=0, ch3 offset=(0,0)
    pbr_xfm = np.array([[0.0, 0.0, 2.0, 1.0],                        # ch0 offset=(0,0), ch1 scale=(2,1)
                        [0.0, 0.0, 3.0, 1.0],                        # ch1 offset=(0,0), ch2 scale=(3,1)
                        [0.0, 0.0, 4.0, 1.0]], dtype=np.float32)     # ch2 offset=(0,0), ch3 scale=(4,1)
    pbr_pck = np.array([0xFFFFFFFF, 0x3F000000, 16, 0], dtype=np.uint32)
    pbr_ext = np.array([0, 0, 0, 1], dtype=np.uint32)
    pbr_look_raw = (pbr_anim.tobytes() + pbr_cos.tobytes() + pbr_sin.tobytes() +
                    pbr_xfm.tobytes() + pbr_pck.tobytes() + pbr_ext.tobytes())
    b_pbr_look = p.create_buffer(np.frombuffer(pbr_look_raw, dtype=np.uint8))

    bind_range(0x8A11, 8, bub, 0, 2912)  # Bind MeshViewBlock UBO ONCE and never touch it!
    bind_base(p.SSBO, 0, bpl)
    bind_base(p.SSBO, 1, b_pbr_look)
    bind_base(p.SSBO, 3, bp225)
    bind_base(p.SSBO, 4, bs225)
    fn('glBindVertexArray', None, U)(vao225_pull)

    use(hl_prog)
    hl_max_vals = []
    for ch in range(4):
        clear(0x100)
        clear_uiv(0x1800, 0, zero4)
        fn('glUniform1i', None, I, I)(hl_loc, ch)
        draw_inst(0x0004, idx225.size, 0x1403, None, 1, 0, 0)
        hl_max_vals.append(int(read_tex_u32(c32, SIZE, SIZE).max()))
    assert len(set(hl_max_vals)) == 4 and hl_max_vals == sorted(hl_max_vals), ('S5 highlight_channel failed', hl_max_vals)

    use(sm_prog)
    sm_max_vals = []
    for width in (256.0, 2048.0):
        clear(0x100)
        clear_uiv(0x1800, 0, zero4)
        fn('glUniform1f', None, I, F)(sm_loc, width)
        draw_inst(0x0004, idx225.size, 0x1403, None, 1, 0, 0)
        sm_max_vals.append(int(read_tex_u32(c32, SIZE, SIZE).max()))
    assert sm_max_vals[1] > sm_max_vals[0] * 4, ('S5 shadow_target_width failed', sm_max_vals)
    summary['s5_loose_uniforms_verified'] = 1
    checked('s5_loose_uniforms')

    print(json.dumps(summary), flush=True)
    print('PASS Area 5 full OpenGL 4.6 producer equivalence, decals, H12, H19, O2.2/O2.3, S5 & 500-chair MDI!')


if __name__ == '__main__':
    p.run(run_suite)
