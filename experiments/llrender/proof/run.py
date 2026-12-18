# SPDX-License-Identifier: GPL-3.0-or-later
"""Run from the root of the checkout. All transient work stays under .fixture-tmp."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
import contracts
import floor
import inventory
import opacity_models
import page_updates
import parity
import receiver
import vectors
from vectors import check

HERE = Path(__file__).resolve().parent
BASE = HERE.parent
REPO = Path.cwd()
LICENCE = 'GPL-3.0-or-later'
STAGES = {'prepare':('compute','comp',[0,1]), 'caster':('vertex','vert',[]),
          'cutout':('fragment','frag',[]), 'resolve':('compute','comp',[2,3,4,5]),
          'weighted':('compute','comp',[2,3,4,5])}
SCHEMA = [
    ('vertices', 16, 'float32x4'),
    ('commands', 20, [('count',0,'uint32'), ('instances',4,'uint32'), ('firstIndex',8,'uint32'),
                      ('baseVertex',12,'int32'), ('firstInstance',16,'uint32')]),
    ('pages', 16, 'uint32x4'),
    ('depths', 0, 'float32'),
    ('queries', 32, [('position',0,'float32x4'), ('expected',16,'uint32x4')]),
    ('results', 16, 'uint32x4')]


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def run(*cmd):
    p = subprocess.run(cmd,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=120)
    if p.returncode:
        raise RuntimeError(f'{cmd} failed ({p.returncode})\n{p.stdout}')
    return p.stdout.strip()


def scalar(t):
    if t['kind']=='vector':
        return t['elementType']['scalarType']+'x'+str(t['elementCount'])
    return t['scalarType']


def verify_reflection(name, obj):
    stage, _, slots = STAGES[name]
    entry, = obj['entryPoints']
    check(entry['stage']==stage and entry['name']==name, 'stage',name)
    check(sorted(b['binding']['index'] for b in entry['bindings'] if b['binding']['used'])==slots, 'slots')
    if stage=='compute':
        check(entry['threadGroupSize']==[32,1,1], 'local size')
    if stage=='vertex':
        check([(p['binding']['index'],scalar(p['type'])) for p in entry['parameters']]
              ==[(0,'float32x4'),(1,'uint32')], 'vertex layout')
    params = obj['parameters']
    check(len(params)==len(SCHEMA),'arity')
    for idx, (field, size, layout) in enumerate(SCHEMA):
        p = params[idx]
        ty = p['type']
        b = p['binding']
        check(p['name']==field and b.get('space',0)==0 and b['index']==idx, 'binding',field)
        check((ty.get('access')=='readWrite') == (idx in {1,5}),'write access',field)
        elem = ty['resultType']
        if size:
            check(ty['baseShape']=='structuredBuffer' and elem['sizes'][0]['value']==size, 'size',field)
        else:
            check(ty['baseShape']=='texture2D' and ty['array'] and ty['combined'],'combined array sampler')
        if isinstance(layout,list):
            actual = [(x['name'],x['binding']['offset'],scalar(x['type'])) for x in elem['fields']]
        else:
            actual = scalar(elem)
        check(layout==actual,'type or offset',field,actual)


def shaders():
    result = {}
    stages = {**STAGES, **{k: (*v, [] if k == 'overlay' else [0]) for k, v in floor.STAGES.items()}}
    for entry, (_, short, slots) in stages.items():
        gl = entry+'.glsl'
        vk = entry+'.spv'
        source = 'weighted.slang' if entry == 'weighted' else 'point.slang'
        if entry in floor.STAGES:
            source = 'floor.slang'
        for target,profile,file in [('glsl','glsl_460',gl),('spirv','spirv_1_5',vk)]:
            extra = ['-emit-spirv-directly'] if target=='spirv' else []
            run('slangc', HERE/source, '-entry',entry,'-target',target,'-profile',profile,
                '-line-directive-mode','none',*extra,'-reflection-json',file+'.json','-o',file)
            verify = floor.reflection if entry in floor.STAGES else verify_reflection
            verify(entry,json.loads(Path(file+'.json').read_text()))
        src = Path(gl).read_text()
        check(src.startswith('#version 460\n') and not re.search(r'\bset\s*=|gl_(Vertex|Instance)Index|#extension',src),
              'unsupported GL surface',entry)
        check(sorted(map(int,re.findall(r'\bbinding\s*=\s*(\d+)',src)))==slots,'GLSL slots')
        # Add provenance and normalize final line endings. No shader token substitutions.
        Path(gl).write_text('// SPDX-License-Identifier: '+LICENCE+'\n'+src.rstrip('\n')+'\n',
                            encoding='utf-8',newline='\n')
        run('glslangValidator','-S',short,gl)
        run('spirv-val','--target-env','vulkan1.2',vk)
        ir = run('spirv-dis',vk)
        check(sorted(map(int,re.findall(r'\bBinding (\d+)',ir)))==slots,'SPIR-V slots')
        check(re.findall(r'\bDescriptorSet (\d+)',ir)==['0']*len(slots),'SPIR-V sets')
        strides = sorted(map(int,re.findall(r'OpDecorate %\S+ ArrayStride (\d+)',ir)))
        for index in slots:
            if SCHEMA[index][1]:
                check(SCHEMA[index][1] in strides,'missing stride',index)
        result[entry] = dict(used=slots, glsl_sha256=digest(gl), spirv_sha256=digest(vk))
    bad = json.loads(Path('prepare.glsl.json').read_text())
    bad['parameters'][1]['type']['resultType']['fields'][3]['binding']['offset']=16
    try:
        verify_reflection('prepare',bad)
    except AssertionError as e:
        check('type or offset' in str(e),'negative ABI canary')
    else:
        raise AssertionError('drift not detected')
    return result


def build():
    if 'VCToolsInstallDir' not in os.environ and 'RENDER_VCVARS' not in os.environ:
        vswhere = Path(os.environ['ProgramFiles(x86)'])/'Microsoft Visual Studio/Installer/vswhere.exe'
        vs = run(vswhere,'-latest','-products','*','-requires','Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                 '-property','installationPath')
        os.environ['RENDER_VCVARS'] = str(Path(vs)/'VC/Auxiliary/Build/vcvarsall.bat')
    inc = os.environ.get('RENDER_GL_INCLUDE', REPO/'build-vc180-64/packages/include')
    os.environ['RENDER_GL_INCLUDE']=str(inc)
    check((Path(inc)/'GL/glext.h').is_file(), 'set RENDER_GL_INCLUDE to Khronos include root')
    check((Path(os.environ['VULKAN_SDK'])/'Lib/vulkan-1.lib').is_file(),'Vulkan SDK')
    run(HERE/'build.cmd')


def save(path, obj):
    path.write_text(json.dumps(obj,indent=2)+'\n',encoding='utf-8',newline='\n')


def repeats(job, report, data):
    """Keep process 1 in times.csv. Check the same bytes on every independent launch."""
    series=[report['gl_probe']['timing']]
    for i in range(2,6):
        device,version=run(job/'probe.exe').splitlines()
        check((device,version)==(report['device'],report['gl']),'device drift')
        result=vectors.verify(data)
        for key,expected in report['buffers_sha256'].items():
            check(digest(key+'.bin')==expected,'buffer drift',i,key)
        series.append(result['timing'])
        shutil.copyfile('times.csv',job/f'times-{i}.csv')
    save(job/'series.json',dict(spdx=LICENCE,processes=series))


def camera_sweep(job, report, shader):
    # Keep the performance workload and the fully resident control disjoint.
    record = dict(spdx=LICENCE, device=report['device'], gl=report['gl'],
                  pitches_deg=receiver.PITCHES, yaw_step_deg=receiver.YAWS.step, faces=6,
                  point_sha256=report['slang_sha256'], imports_sha256=report['imports_sha256'],
                  weighted_sha256=digest(HERE/'weighted.slang'),
                  weighted_shader=shader, depth_sha256=digest(job/'depth.bin'))
    for mode in ('resolve', 'weighted'):
        work = job/('receiver-'+mode)
        work.mkdir()
        for file in ('vertices.bin', 'layers.bin', 'prepare.glsl', 'caster.glsl', 'cutout.glsl'):
            shutil.copyfile(job/file, work/file)
        shutil.copyfile(job/(mode+'.glsl'), work/'resolve.glsl')
        os.chdir(work)
        try:
            inputs = receiver.prepare()
            for key in ('queries', 'pages'):
                actual = digest(key+'.bin')
                check(record.setdefault(key+'_sha256', actual) == actual, 'receiver input drift', key)
            device, version = run(job/'probe.exe').splitlines()
            check((device, version) == (report['device'], report['gl']), 'orbit device drift')
            check(digest('depth.bin') == digest('single-depth.bin') == record['depth_sha256'],
                  'orbit changed shadow depth')
            result = receiver.verify(inputs, mode == 'weighted')
            record[mode] = dict(hits_sha256=digest('hits.bin'), **result)
            print('Fixed receiver sweep', mode, result, flush=True)
        finally:
            os.chdir(job)
    save(job/'receiver.json', record)


def floor_sweep(job, report, stages, compare):
    device, version = run(job/'floor.exe').splitlines()
    check((device, version) == (report['device'], report['gl']), 'floor device drift')
    result = floor.verify()
    save(job/'floor.json', dict(spdx=LICENCE, device=device, gl=version, stages=stages,
                                slang_sha256=digest(HERE/'floor.slang'), csv_sha256=digest('floor.csv'),
                                **result))
    print('PASS floor depth and blended coverage', result['cases'], 'cases', flush=True)
    if compare:
        subjects = floor.external_vertices(REPO, inventory.ORACLE)
        check(run(job/'floor.exe', '--compare').splitlines() == [device, version], 'floor comparison device')
        result = floor.verify(compare=True)
        save(job/'floor-vertices.json', dict(spdx=LICENCE, device=device, gl=version,
                                            oracle=inventory.ORACLE, vertex_sha256_lf=subjects,
                                            csv_sha256=digest('floor-vertices.csv'), **result))
        print('PASS isolated Firestorm and M1 vertex stages', result['cases'], 'cases', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--record',action='store_true',help='replace study evidence with this successful run')
    parser.add_argument('--models-only',action='store_true',help='run only the Python contract tests')
    parser.add_argument('--check-inventory',action='store_true',
                        help='rescan pinned viewer Git trees and compare vertex shaders in a full run')
    args=parser.parse_args()
    suite = unittest.defaultTestLoader.loadTestsFromModule(contracts)
    suite.addTests(unittest.defaultTestLoader.loadTestsFromModule(parity))
    passed = unittest.TextTestRunner(verbosity=2).run(suite)
    check(passed.wasSuccessful(),'models')
    opacity_models.verify()
    page_updates.verify()
    if args.check_inventory:
        for name,value in inventory.inventory().items():
            check((BASE/'evidence'/name).read_text(encoding='utf-8')==value,'inventory drift',name)
        print('PASS reference inventory and development delta',flush=True)
    if args.models_only:
        check(not args.record,'models only cannot record a full run')
        return
    check((REPO/'indra/llrender').is_dir(),'run from repository root')
    temp = REPO/'.fixture-tmp'
    temp.mkdir(exist_ok=True)
    job = Path(tempfile.mkdtemp(prefix='render46-',dir=temp))
    os.environ['TMP']=os.environ['TEMP']=os.environ['TMPDIR']=str(job)
    print('Fixture output',job,flush=True)
    os.chdir(job)
    outputs = shaders()
    weighted = outputs.pop('weighted')
    floor_stages = {name: outputs.pop(name) for name in floor.STAGES}
    build()
    native = run(job/'plan_test.exe')
    print(native,flush=True)
    data = vectors.fixture()
    device,version = run(job/'probe.exe').splitlines()
    result = vectors.verify(data)
    other, length = run(job/'compute_vk.exe').splitlines()
    check(int(length)==7200,'command bytes')
    report = dict(spdx=LICENCE,oracle=inventory.ORACLE,target=inventory.TARGET,
                  model_tests=passed.testsRun, native_plan=native, device=device, gl=version,
                  tooling=dict(slangc=run('slangc','-version'),glslang=run('glslangValidator','--version').splitlines()[0],
                               spirv_val=run('spirv-val','--version').splitlines()[0],python=sys.version.split()[0]),
                  slang_sha256=digest(HERE/'point.slang'),
                  imports_sha256={k:digest(HERE/k) for k in ('point_lookup.slang','shadow_math.slang')},
                  shader_abi=SCHEMA, stages=outputs,
                  negative_abi_test='wrong signed baseVertex offset rejected',
                  gl_probe=result, vk_compute=dict(device=other,identical_bytes=int(length)),
                  buffers_sha256={k:digest(k+'.bin') for k in ('vertices','pages','layers','queries','commands','depth','hits')})
    save(job/'result.json',report)
    save(job/'frame.json',dict(spdx=LICENCE,**contracts.compile_frame()))
    shutil.copyfile('times.csv','first.csv')
    repeats(job,report,data)
    shutil.copyfile('first.csv','times.csv')
    camera_sweep(job, report, weighted)
    floor_sweep(job, report, floor_stages, args.check_inventory)
    if args.record:
        out = BASE/'evidence'
        (out/'glsl').mkdir(exist_ok=True)
        for f in ('result.json','frame.json','series.json','receiver.json','floor.json','floor.csv',
                  'times.csv',*(f'times-{i}.csv' for i in range(2,6))):
            shutil.copyfile(job/f,out/f)
        for entry in (*STAGES, *floor.STAGES):
            shutil.copyfile(job/(entry+'.glsl'),out/'glsl'/(entry+'.glsl'))
        if args.check_inventory:
            for f in ('floor-vertices.csv','floor-vertices.json'):
                shutil.copyfile(job/f,out/f)
    print(json.dumps(result,indent=2))
    print('PASS. Vulkan compute output matched',length,'OpenGL bytes.')


if __name__ == '__main__':
    main()
