# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile a synthetic Firestorm/previous/current rigged LOD sweep. No viewer or assets."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from replay import require

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
OUT = HERE.parent / 'evidence/rigged-lod.json'
TMP = ROOT / '.fixture-tmp/m01'
ORACLE = '4ac201fdc56127de27de34567286885f4e75d194'  # Firestorm_Release_7.2.5.81788
PREVIOUS = 'cec8e46e5a7fa454260eb6c3ae630a0af46ca894'


def extract(rev):
    def read(path):
        path = 'indra/' + path
        data = (subprocess.check_output(['git', 'show', f'{rev}:{path}'], cwd=ROOT)
                if rev else (ROOT / path).read_bytes())
        return re.sub(r'//[^\n]*|/\*.*?\*/', '', data.decode('utf-8-sig'), flags=re.S)

    def part(text, pattern):
        found = re.search(pattern, text, re.S)
        require(found, f'{rev or "worktree"} missing {pattern}')
        return ' '.join(found[0].split())

    volume = read('newview/llvovolume.cpp')
    calc = part(volume, r'bool LLVOVolume::calcLOD\(\).*?\n\}')
    # First presentation and visible LOD now share this selector. Keep
    # extracting the actual ramp, FOV and thresholds from its body.
    selector = calc
    if not rev:
        initial = part(volume, r'S32 LLVOVolume::firstWornLOD\(.*?\n\}')
        require('return selectCameraLOD(distance, radius, sLODFactor);' in initial and
                'radius = (box[1] - box[0]).magVec();' in initial and
                'selectCameraLOD(distance, radius, lod_factor);' in calc,
                'first and visible rigged LOD paths diverged')
        selector = part(volume, r'S32 LLVOVolume::selectCameraLOD\(.*?\n\}')
    group = read('llmath/llvolumemgr.cpp')
    math = read('llmath/llmath.h')
    vectors = read('llmath/v3math.h')
    scale = r'LLVOVolume::sDistanceFactor\s*=\s*[^;]+;'
    startup = part(read('newview/llappviewer.cpp'), scale)
    require(startup == part(read('newview/llviewercontrol.cpp'), scale), 'slider/startup drift')
    return dict(
        rigged=part(calc, r'F32 lod_factor = .*?if \(distance <= 0.f \|\| radius <= 0.f\)'),
        adjust=part(selector, r'distance \*= sDistanceFactor;.*?(?=mLODAdjustedDistance =|static LLCachedControl<S32> debug_selection_lods)'),
        invoke=part(selector, r'cur_detail = computeLODDetail\([^;]+;'),
        detail=part(volume, r'S32 LLVOVolume::computeLODDetail\(.*?\n\}'),
        thresholds=part(group, r'const F32 BASE_THRESHOLD = .*?\};'),
        select=part(group, r'S32 LLVolumeLODGroup::getDetailFromTan\(.*?\n\}'),
        count=part(read('llmath/llvolumemgr.h'), r'NUM_LODS = \d+'),
        rounding=part(math, r'inline F32 ll_round\( F32 val, F32 nearest \).*?\}'),
        pi=part(math, r'constexpr F32\s+F_PI\s*=.*?;'),
        rad=part(math, r'constexpr F32\s+DEG_TO_RAD\s*=.*?;'),
        fov=part(read('llmath/llcamera.h'), r'constexpr F32 DEFAULT_FIELD_OF_VIEW = .*?;'),
        distance=part(read('newview/lldrawable.cpp'), r'pos -= camera.getOrigin\(\);\s*mDistanceWRTCamera = .*?;'),
        length=part(vectors, r'inline F32 LLVector3::length\(\) const.*?LLVector3::magVec\(\) const.*?\}'),
        scale=startup)


def picker(name, src):
    # Keep both animated-extent branches and the actual detail code. Stub just
    # viewer inputs, logging and the nonpositive-distance early return.
    rig = src['rigged'].split('distance = avatar->mDrawable->mDistanceWRTCamera;')[1]
    rig = re.sub(r'LL_DEBUGS\("DynamicBox"\).*?LL_ENDL;', '', rig.split('if (distance <=')[0])
    adjust = src['adjust'].replace('static LLCachedControl<bool> ignore_fov_zoom(gSavedSettings,"IgnoreFOVZoomForLODs");', '')
    adjust = adjust.replace('LLViewerCamera::getInstance()->getDefaultFOV()', 'fov')
    return f"""
    int {name}(Avatar* avatar, F32 distance, F32 fov, bool ignore_fov_zoom) {{
        F32 radius, lod_factor = LLVOVolume::sLODFactor;
        S32 cur_detail;
        {rig}
        {adjust}
        {src['invoke']}
        return cur_detail;
    }}"""


def fixture(s, old, current):
    # Identical shared functions are compiled once, after source equality checks.
    return f"""
    #include <algorithm>
    #include <cmath>
    #include <iostream>
    using F32 = float;
    using S32 = int;
    using std::sqrt;
    using std::floor;
    S32 llclamp(S32 v, S32 lo, S32 hi) {{ return std::clamp(v,lo,hi); }}
    enum {{ VX, VY, VZ, {s['count']} }};
    {s['pi']} {s['rad']} {s['fov']} {s['rounding']}
    struct LLVector3 {{
        F32 mV[3];
        LLVector3 operator-(LLVector3 b) const {{
            return {{{{mV[0]-b.mV[0], mV[1]-b.mV[1], mV[2]-b.mV[2]}}}};
        }}
        {s['length'].replace('LLVector3::', '')}
    }};
    struct Avatar {{
        bool control;
        LLVector3 box[2] = {{{{0,0,0}},{{0.96f,1.28f,1.2f}}}};
        bool isControlAvatar() const {{ return control; }}
        const LLVector3* getLastAnimExtents() const {{ return box; }}
    }};
    namespace LLPipeline {{ bool sDynamicLOD; }}
    namespace LLVolumeLODGroup {{
        {s['thresholds'].replace('LLVolumeLODGroup::', '')}
        {s['select'].replace('LLVolumeLODGroup::', '')}
    }}
    namespace LLVOVolume {{
        F32 sDistanceFactor, sLODFactor;
        {s['detail'].replace('LLVOVolume::', '')}
        {picker('oracle', s)}
        {picker('previous', old)}
        {picker('restored', current)}
    }}
    using namespace LLVOVolume;
    int main() {{
        for (int i=0; i<3; ++i) {{
            F32 t=LLVolumeLODGroup::mDetailThresholds[i];
            if (LLVolumeLODGroup::getDetailFromTan(t)!=i ||
                LLVolumeLODGroup::getDetailFromTan(std::nextafter(t,1.f))!=i+1) return 1;
        }}
        for (bool control: {{false,true}})
        for (bool dynamic: {{true,false}})
        for (float factor: {{1.f,3.f}})
        for (int degrees: {{30,60,90}})
        for (bool ignore: {{false,true}}) {{
            Avatar a{{control}};
            LLPipeline::sDynamicLOD=dynamic;
            sLODFactor=factor;
            {s['scale']}
            F32 fov=degrees*DEG_TO_RAD;
            int changed=0, last=-1, lastOld=-1;
            for (int cm=100; cm<=30000; ++cm) {{
                F32 d=ll_round(cm/100.f,0.01f);
                int now=restored(&a,d,fov,ignore), before=previous(&a,d,fov,ignore);
                if (now!=oracle(&a,d,fov,ignore) || now<before || (control && now!=before)) return 2;
                changed+=now!=before;
                if (!control && dynamic && factor==3 && !ignore &&
                    (now!=last || before!=lastOld || cm==2500))
                    std::cout << degrees << " " << cm << " " << before << " " << now << '\\n';
                last=now; lastOld=before;
            }}
            std::cout << "summary " << dynamic << " " << changed << '\\n';
        }}
        LLPipeline::sDynamicLOD=true;
        sLODFactor=3.f;
        {s['scale']}
        for (F32 scale: {{1.4f,1.6f,1.4f}}) {{
            Avatar a{{false}};
            for (auto& v: a.box[1].mV) v*=scale;
            int now=restored(&a,25.f,DEFAULT_FIELD_OF_VIEW,false);
            if (now!=oracle(&a,25.f,DEFAULT_FIELD_OF_VIEW,false)) return 3;
            std::cout << "stationary " << scale << " "
                      << previous(&a,25.f,DEFAULT_FIELD_OF_VIEW,false) << " " << now << '\\n';
        }}
    }}"""


def run():
    oracle, old, new = map(extract, (ORACLE, PREVIOUS, None))
    for key in oracle:
        require(oracle[key] == new[key], f'Firestorm mismatch in {key}')
        expected = oracle[key].replace('radius = diag.magVec();', 'radius = diag.magVec() * 0.5f;')
        require(expected == old[key], f'unexpected previous change in {key}')
    TMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(TMP), TMP=str(TMP), TMPDIR=str(TMP))
    with tempfile.TemporaryDirectory(dir=TMP) as work:
        exe = Path(work) / 'rigged_lod.exe'
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-O2', '-ffp-contract=off',
                        '-x', 'c++', '-', '-o', exe], cwd=work, env=env, text=True,
                       input=fixture(oracle, old, new), check=True)
        rows = subprocess.check_output([exe], cwd=work, env=env, text=True).splitlines()
    changed = {'dynamic': 0, 'static': 0}
    transitions = {}
    stationary = []
    sweeps = 0
    for row in rows:
        kind, *data = row.split()
        if kind == 'summary':
            dynamic, count = map(int, data)
            sweeps += 1
            changed['dynamic' if dynamic else 'static'] += count
        elif kind == 'stationary':
            stationary.append([float(data[0]), int(data[1]), int(data[2])])
        else:
            transitions.setdefault(kind, []).append(list(map(int, data)))
    require(sweeps == 48 and min(changed.values()) > 0, 'negative control did not distinguish radii')
    require(transitions['60'][1:4] == [[1671, 2, 3], [2500, 2, 3], [3341, 2, 2]],
            'expected a 16.71 m vs 33.41 m LOD 3 to 2 transition at 60 degrees')
    require([3341, 2, 3] in transitions['30'] and [1114, 2, 3] in transitions['90'],
            'expected zoom-dependent transitions')
    require(stationary == [[1.4, 2, 3], [1.6, 3, 3], [1.4, 2, 3]], 'fixed camera animated bounds')
    return dict({'SPDX-License-Identifier': 'GPL-3.0-or-later'},
                scope='Synthetic animated bounds, ordinary unselected non-HUD rigged LOD. No scene observations.',
                firestorm_7_2_5=ORACLE, previous=PREVIOUS, extent_m=[0.96, 1.28, 1.2],
                sweep=dict(camera_cm=[100, 30000], step_cm=1, factors=[1, 3], fov_degrees=[30, 60, 90],
                           ignore_fov=[False, True], dynamic=[False, True], control_avatar=[False, True]),
                sweep_comparisons=sweeps * 29901, restored_mismatches=0, control_avatar_changes=0,
                previous_regular_mismatches=changed,
                stationary_dynamic_regular=dict(camera_m=25, factor=3, fov_degrees=60, ignore_fov=False,
                                                columns=['extent_scale', 'previous', 'restored'], samples=stationary),
                dynamic_regular_factor_3=dict(ignore_fov=False, columns=['camera_cm', 'previous', 'restored'],
                                              transitions_and_25m_by_fov=transitions))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    result = run()
    if args.record:
        OUT.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8', newline='\n')
    else:
        require(result == json.loads(OUT.read_bytes()), 'rigged-lod.json drift')
    print('Rigged LOD sweep:', result['sweep_comparisons'], 'restored mismatches:', result['restored_mismatches'])
