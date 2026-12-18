# SPDX-License-Identifier: GPL-3.0-or-later
"""Offscreen local lights. The only reference inputs are pinned Git objects and synthetic floats."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

import numpy as np

from light_subjects import prepare, REPO, SCRATCH
from transmission_test import build
from vectors import check

HERE = Path(__file__).resolve().parent
SHADERS = HERE.parent/'shaders'
WIDTH, HEIGHT = 64, 48
KINDS = ('point', 'spot', 'multi', 'multispot')
# Repeatability is exact. A separate binary32 arithmetic budget covers
# operation ordering and the filtered cookie's finite subtexel precision.
ABS, REL = 2.**-16, 2.**-13
COUNTERS = ('uploads', 'raw', 'war', 'waw', 'transitions', 'cross_submission', 'retired',
            'high_water_bytes', 'blocking_waits')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture(mode, pbr, variation, count=1):
    """One row-major camera/light block and seven bottom-up RGBA32F images."""
    y, x = np.mgrid[:HEIGHT, :WIDTH]
    u, v = (x+.5)/WIDTH, (y+.5)/HEIGHT
    b = np.zeros((46,4), np.float32)
    b[:4] = [[.8,0,0,0], [0,.6,0,0], [0,0,0,-1], [0,0,-.45,.55]]
    b[4:8] = [[.4,0,-.5,-1], [0,.4,-.5,-1], [0,0,-1,-2.1], [0,0,-1,-2]]
    b[8] = [0,0,-2,8]
    b[24] = [1,.7,.35,.05]
    for i in range(1, count):
        b[8+i] = [1.2*np.sin(i*3), 1.2*np.cos(i*3), -.7-.5*(i%3), 2.75+i*.25]
        b[24+i] = [.43-.02*i, .12+.03*i, .5, .1*(i%5)]
    b[40:43] = [[0,0,-2,0], [0,0,-1,0], [0,0,-2.1,0]]
    b[43] = [-1,0,8,0]
    b[44] = [0,WIDTH,HEIGHT,-64]
    b[45] = [mode,count,0,0]
    images = np.ones((7,HEIGHT,WIDTH,4), np.float32)
    base, surface, normal, depth, lut, slide, visibility = images
    base[...,0], base[...,1], base[...,2] = .01+.92*u, .9-.83*v, .04
    normal[...,0], normal[...,1] = .43+.14*u, .55-.1*v
    normal[...,2], normal[...,3] = 0, .67 if pbr else 0
    depth[...,0] = .73+.15*u+.02*v
    surface[...,0], surface[...,1] = .5, .3+.64*v
    surface[...,2], surface[...,3] = .95*u, .1+.8*u
    lut[...,0] = (u**3)*v if variation in ('gloss','batch') else .35
    visibility[...,2], visibility[...,3] = u, v
    if variation in ('cookie','shadow','full_shadow','fade','ambient','back','bright','saturated'):
        slide[...,0], slide[...,1] = .3+.7*u, .8-.6*v
        slide[...,2], slide[...,3] = .7, .25+.75*v
    if variation == 'flat':
        normal[...,:2] = .5
        surface[:] = (1,1,0,0) if pbr else 0
    elif variation == 'mixed':
        normal[...,3] = ((x//3+y//4)%2)*.67
    elif variation == 'black':
        base[:] = surface[:] = 0
    elif variation == 'smooth':
        surface[...,1] = .05+.2*u
    elif variation == 'grazing':
        normal[...,0] = .68+.21*u
    elif variation == 'cutoff':
        b[8,3] = 2.75
    elif variation == 'on_radius':
        b[:4] = 0
        b[2,3], b[3,3], b[8,3] = -4, 1, 2
    elif variation == 'far':
        b[44,3] = -3.5
    elif variation == 'classic':
        b[44,0] = 1
    elif variation == 'bright':
        b[24,:3] = 10
    elif variation == 'falloff':
        b[24,3] = -.6
    elif variation == 'apex':
        b[8,2] = -4.2
    elif variation == 'near':
        b[6] = [0,0,-1,-3.9]
    elif variation == 'at_plane':
        b[6] = 0
    elif variation == 'reverse':
        b[4:8] *= -1
    elif variation == 'opaque_slide':
        slide[:] = 0
    elif variation == 'rotated':
        # Held out from model development. Rotate the cookie in the image
        # plane, displace the apex and vary depth independently of albedo.
        b[4:8] = [[.32,-.24,-.5,-1.046], [.24,.32,-.5,-.872],
                  [0,0,-1,-1.9], [0,0,-1,-1.8]]
        b[8] = [.13,-.27,-1.8,5.25]
        b[40,:3] = [.13,-.27,-1.8]
        b[42,2] = -1.9
        b[43] = [mode//2,.035,6,.17]
        b[24] = [.82,.61,.97,.18]
        depth[...,0] = .77+.07*np.sin(5*u+7*v)
        normal[...,0], normal[...,1] = .42+.13*v, .53-.14*u
        surface[...,1] = .45+.5*u
        slide[...,0], slide[...,1], slide[...,2] = .22+.26*u, .55-.24*v, .62
        visibility[...,2], visibility[...,3] = (x%5)/4, (y%7)/6
    elif variation in ('shadow','fade','ambient','back','saturated','full_shadow'):
        b[43,0] = mode//2
        b[43,1] = .1 if variation != 'fade' else .72
        if variation == 'full_shadow':
            b[43,1] = 0
            visibility[...,2:] = 0
        if variation in ('ambient','back','saturated'):
            b[43,3] = .95 if variation == 'saturated' else .14
        if variation == 'back':
            normal[...,0] = .95
    return b, images


def scenes():
    for mode, name in enumerate(KINDS):
        cases = 'flat gloss black smooth grazing cutoff on_radius classic bright falloff mixed'
        if mode % 2:
            cases += ' cookie shadow full_shadow fade ambient back saturated near at_plane reverse opaque_slide apex'
        if mode == 2:
            cases += ' far'
        for pbr, material in enumerate(('legacy','pbr')):
            for variation in cases.split():
                if pbr and variation == 'mixed':
                    continue
                yield f'{name}/{material}/{variation}', fixture(mode,pbr,variation)
            if mode == 2:
                for n in range(1,17):
                    yield f'{name}/{material}/batch{n}', fixture(mode,pbr,'batch',n)
            yield f'{name}/{material}/rotated', fixture(mode,pbr,'rotated',16 if mode==2 else 1)


def write_inputs(work, rows, resident=False):
    with (work/'lights.bin').open('wb') as out:
        out.write(struct.pack('<III', WIDTH, HEIGHT, len(rows)))
        for i, (b, images) in enumerate(rows):
            if resident and i:
                check(np.array_equal(images,rows[0][1]), 'G-buffer changed')
            for a in ((b,) if resident and i else (b,images)):
                check(a.dtype == np.dtype('<f4') and np.isfinite(a).all(), 'bad fixture')
                out.write(a.tobytes())


def toolchain(*, gl=True):
    if 'VCToolsInstallDir' not in os.environ and 'RENDER_VCVARS' not in os.environ:
        where = Path(os.environ['ProgramFiles(x86)'])/'Microsoft Visual Studio/Installer/vswhere.exe'
        vs = subprocess.check_output([where,'-latest','-products','*','-requires',
            'Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath'], text=True).strip()
        os.environ['RENDER_VCVARS'] = str(Path(vs)/'VC/Auxiliary/Build/vcvarsall.bat')
    if not gl:
        return
    inc = Path(os.environ.get('RENDER_GL_INCLUDE', REPO/'build-vc180-64/packages/include')).resolve()
    check((inc/'GL/glext.h').is_file(), 'missing Khronos GL headers')
    os.environ['RENDER_GL_INCLUDE'] = str(inc)


def compile_pass(work):
    manifest = dict(slangc=subprocess.check_output(['slangc','-version'], text=True, stderr=subprocess.STDOUT).strip(),
                    sources={p.name:digest(p.read_bytes()) for p in
                             (SHADERS/'deferred.slang', SHADERS/'local_response.slang')},
                    glsl='460 core', spirv='1.5 / Vulkan 1.2 validation', set=0, uniform_bytes=736,
                    vertex_translation='first=0 procedural triangle uses gl_VertexID')
    for entry, slots, stage in [('fullscreen',[],'vert'), ('deferred',list(range(8)),'frag')]:
        src = build(work, SHADERS/'deferred.slang', entry, slots, stage, fullscreen=stage=='vert')
        (work/('deferred.'+stage)).write_bytes(src.encode())
        (work/(stage+'.spv')).write_bytes((work/'test.spv').read_bytes())
        manifest[entry] = dict(bindings=slots, glsl_sha256=digest(src.encode()),
                               spirv_sha256=digest((work/'test.spv').read_bytes()))
    return manifest


def run(work, program, mapping, count, resident=False):
    exe = work/'deferred.exe'
    cmd = [exe,program,mapping]+(['accumulate'] if resident else [])
    lines = subprocess.check_output(cmd, cwd=work, text=True, timeout=100).splitlines()
    renderer, version, values = lines
    stats = dict(zip(COUNTERS, map(int,values.split()), strict=True))
    if resident:
        check(stats['uploads'] == 7 and stats['waw'] == count-1 and stats['cross_submission'] >= count-1,
              'expected resident blend chain', stats)
    else:
        check(stats['uploads'] == 7*count and stats['raw'] >= 8*count and
              min(stats[k] for k in ('cross_submission','war','waw')) >= (count-1)*8,
              'missing dependencies', stats)
    result = np.fromfile(work/'linear.bin',np.float32).reshape(1 if resident else count,HEIGHT,WIDTH,4)
    check(np.isfinite(result).all(), 'non-finite output')
    rejected = result[...,3] == -1
    check((result[rejected] == -1).all() and (result[...,3][~rejected] == 0).all(), 'coverage encoding')
    timing = np.loadtxt(work/'timing.csv', skiprows=1, delimiter=',')
    check(timing.shape == (count,2) and (timing >= 0).all(), 'timestamps')
    for col,name in enumerate(('cpu_submit_ns','gpu_draw_ns')):
        stats[name] = dict(zip(('median','p95','max'), np.percentile(timing[:,col],[50,95,100]).tolist()))
    return result, dict(device=renderer, gl=version, sha256=digest(result.tobytes()), **stats)


def differences(a,b):
    coverage = a[...,3] != b[...,3]
    delta = np.abs(a[...,:3].astype(np.float64)-b[...,:3])
    bad = np.any(delta > ABS+REL*np.abs(a[...,:3]), axis=-1)
    return coverage, delta, bad


def composition(work):
    # One shared G-buffer, a point, a full light batch and two different
    # projector shadow slots. Only the last draw packs a CPU-visible result.
    rows = []
    for mode in (0,2,1,3):
        b, images = fixture(mode,True,'shadow',16 if mode == 2 else 1)
        normal = images[2]
        normal[::2,::2,3] = 0
        if mode == 0:
            b[8] = [.5,.2,-1.7,3.8]
        if mode == 3:
            b[4,3] -= .34
            b[6,3] = -3.4
        rows.append((b,images))
    write_inputs(work,rows)
    isolated, _ = run(work,'oracle','coherent',len(rows))
    expected = np.where(isolated[...,3:]<0,0,isolated).sum(axis=0,keepdims=True)
    check((expected[...,:3]>1).any(), 'missing HDR range')
    write_inputs(work,rows,True)
    reference, ref_stats = run(work,'oracle','coherent',len(rows),True)
    check(np.array_equal(reference,expected), 'blend differs from ordered reference sum')
    candidate, stats = run(work,'candidate','flush',len(rows),True)
    lost, error, bad = differences(reference,candidate)
    check(not lost.any() and not bad.any(), 'composition error',error.max())
    return dict(max_abs=float(error.max()), peak=float(expected.max()), reference=ref_stats,
                candidate=stats, draws=len(rows), readbacks=1, inputs_sha256=digest((work/'lights.bin').read_bytes()))


def qualify(work):
    reference = prepare(work, all_counts=True)
    candidate = compile_pass(work)
    inputs = dict(scenes())
    names, rows = list(inputs), list(inputs.values())
    n = len(rows)
    write_inputs(work, rows)
    manifest = dict(spdx='GPL-3.0-or-later', reference=reference, candidate=candidate,
                    width=WIDTH, height=HEIGHT, images=n, pixels=WIDTH*HEIGHT*n,
                    fixture_sha256=digest((work/'lights.bin').read_bytes()), runs={},
                    extensions='off', absolute_budget=ABS, relative_budget=REL,
                    timing='Unwarmed synthetic draws. Submission includes uploads, pack and flush. No FPS inference.')
    def repeat(program, modes):
        first = None
        for seq, mapping in enumerate(modes):
            current, info = run(work,program,mapping,n)
            manifest['runs'][f'{program}_{seq}_{mapping}'] = info
            if first is None:
                first = current
            else:
                check(first.tobytes() == current.tobytes(), 'repeat drift',program,mapping)
        return first

    ref = repeat('oracle', ['coherent','coherent','flush'])
    test = repeat('candidate', ['coherent','flush'])
    manifest['repeat_difference'] = 0
    coverage, delta, bad = differences(ref,test)
    manifest['discarded'] = int((ref[...,3] == -1).sum())
    manifest['coverage_mismatches'] = int(coverage.sum())
    manifest['colour_mismatches'] = int(bad.sum())
    manifest['max_abs'] = float(delta.max())
    manifest['p99_abs'] = float(np.percentile(delta,99))
    ratio = delta / (ABS+REL*np.abs(ref[...,:3]))
    manifest['max_budget_fraction'] = float(ratio.max())
    manifest['holdout_max_abs'] = float(delta[[s.endswith('/rotated') for s in names]].max())
    i, y, x, channel = map(int,np.unravel_index(delta.argmax(),delta.shape))
    manifest['worst'] = dict(case=names[i], x=x, y=y, channel=channel,
                             oracle=float(ref[i,y,x,channel]), candidate=float(test[i,y,x,channel]))
    manifest['by_pass'] = {}
    for family in KINDS:
        mask = [name.split('/')[0] == family for name in names]
        subset = delta[mask]
        manifest['by_pass'][family] = dict(images=sum(mask), max_abs=float(subset.max()),
                                           lit=int((ref[mask,...,:3].max(axis=-1)>0).sum()))
    errors = []
    for i, name in enumerate(names):
        if (coverage[i] | bad[i]).any():
            y,x = np.argwhere(coverage[i] | bad[i])[0]
            errors.append((name,int(x),int(y),ref[i,y,x].tolist(),test[i,y,x].tolist()))
    check(not errors, 'pass mismatch', errors[:6])

    # Distinguish genuine silence, clipped fragments and missing work.
    for family in ('spot','multispot'):
        for material in ('pbr','legacy'):
            def tap(tag):
                return ref[names.index(f'{family}/{material}/{tag}')]
            check((tap('full_shadow') == 0).all() and (tap('reverse') == -1).all(), 'shadow/clip sentinel')
            check(0 < (tap('near')[...,3] < 0).sum() < WIDTH*HEIGHT, 'near plane untested')
            check((tap('cookie')[...,:3] >= tap('shadow')[...,:3]-ABS).all(), 'shadow brightened direct light')
    controls = {'falloff':'point/pbr/gloss', 'channel':'spot/pbr/shadow',
                'projection':'multispot/legacy/cookie', 'light16':'multi/pbr/batch16',
                'clip':'multispot/pbr/near'}
    changed = []
    for kind, name in controls.items():
        b, images = inputs[name]
        b = b.copy()
        if kind == 'falloff':
            b[24,3] += .2
        elif kind == 'channel':
            b[43,0] = 1
        elif kind == 'projection':
            b[4,3] += .125
        elif kind == 'light16':
            b[45,1] = 15
        else:
            b[6,3] = -2.1
        changed.append((b,images))
    write_inputs(work, changed)
    wrong, _ = run(work,'candidate','coherent',len(changed))
    manifest['negative_control_pixels'] = {}
    for got, (kind, name) in zip(wrong,controls.items()):
        lost, _, off = differences(ref[names.index(name)], got)
        check((lost | off).any(), 'insensitive control',kind)
        manifest['negative_control_pixels'][kind] = int((lost | off).sum())
    manifest['composition'] = composition(work)
    return manifest


def main():
    SCRATCH.mkdir(parents=True,exist_ok=True)
    toolchain()
    with tempfile.TemporaryDirectory(dir=SCRATCH) as path:
        work = Path(path)
        os.environ['TMP'] = os.environ['TEMP'] = path
        status = subprocess.run([HERE/'deferred.cmd'], cwd=work, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=180)
        print(status.stdout,flush=True)
        status.check_returncode()
        check('Validation Error' not in status.stdout and 'VUID-' not in status.stdout, 'Vulkan diagnostics')
        report = qualify(work)
        report['device_checks'] = [line for line in status.stdout.splitlines()
                                   if line.startswith(('WGL ', 'PASS', 'SKIP', 'Adapters '))]
        report['ring_trials'] = []
        for i in range(4):
            cmd = [work/'ring_bench.exe']+(['coherent-first'] if i%2 else [])
            result = json.loads(subprocess.check_output(cmd,cwd=work,timeout=60))
            check(all(m['zero_timeout_calls'] == m['poll_hits']+m['poll_timeouts']
                      and m['zero_timeout_calls'] > 0 for m in result['modes']), 'invalid poll accounting')
            report['ring_trials'].append(result)
        target = SCRATCH/'deferred.json'
        target.write_text(json.dumps(report,indent=2,sort_keys=True)+'\n',encoding='utf-8',newline='\n')
        print('PASS',report['images'],'images',report['pixels'],'pixels, max abs',report['max_abs'],target)


if __name__ == '__main__':
    main()
