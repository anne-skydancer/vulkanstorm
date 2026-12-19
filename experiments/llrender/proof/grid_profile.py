# SPDX-License-Identifier: GPL-3.0-or-later
"""Split the deferred receiver cost in two existing viewer traces.

Run grid_profile.py GRID_EXPORT_DIRECTORY PROXY_EXPORT_DIRECTORY [--record]
with the private Tracy exports specified in proxy_profile.py. The independent
GPU zone reader must include cubeSnapshot and all lighting children in gpu.tsv.
Run --test with no inputs for the synthetic positive and negative controls.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

import proxy_profile as proxy
from demand_profile import DISPLAY, EVIDENCE, NS, containing, digest, groups, nonoverlap
from replay import require

TARGET = EVIDENCE/'grid-profile.json'
GRID = '32321b9e94eada4f8059c88eb65d308dadda787f251905998bc92cef9ce80797'
CUBE = 'cubeSnapshot'
SUN, ATM, LOCAL = 'sun program', 'atmospherics', 'local lights'
ACCUM = 'alpha stochastic accumulation'
ALPHA = ('alpha stochastic total alpha', 'alpha stochastic depth', ACCUM)
LIGHTS = (SUN, ATM, LOCAL)
MAIN = ('shadow stochastic resolve', 'soften shadow', *ALPHA)
LABELS = (*LIGHTS, *MAIN)
COMPONENTS = (SUN, ATM, ACCUM, 'cube_sun_and_atmospherics', 'other')


def extra_zones(path):
    names = {name.encode():name for name in (CUBE, *LABELS)}
    zones = defaultdict(list)
    lines = defaultdict(set)
    with path.open('rb') as f:
        require(next(f).decode('utf-8-sig').split() ==
                'name line cpu_start cpu_end gpu_start gpu_end'.split(), 'GPU schema')
        for line in f:
            name, _, data = line.partition(b'\t')
            if name in names:
                location, a, b, x, y = map(int, data.split())
                lines[names[name]].add(location)
                zones[names[name]].append((a,b,x,y))
    for key in LABELS:
        require(zones[key], 'missing zone '+key)
    for spans in zones.values():
        spans.sort()
    return zones, {name:sorted(ids) for name,ids in sorted(lines.items())}


def nested(inner, outer):
    """Match the two clocks independently. Partial crossings are invalid."""
    a,b,x,y = inner
    l,r,u,v = outer
    if l<=a<=b<=r and u<=x<=y<=v:
        return True
    require((b<=l and y<=u) or (a>=r and x>=v), 'inconsistent CPU/GPU containment')
    return False


def split(frame, z, cube_samples):
    # This walk has one non-cube deferred lighting pass per display.
    # A second non-cube view is ambiguous, even if it is more expensive.
    for spans in z.values():
        require(nonoverlap(spans) and nonoverlap([r[2:] for r in spans]), 'overlap within one scope')
        for a,b,x,y in spans:
            require(frame[0]<=a<=b<=frame[1] and frame[2]<=x<=y<=frame[3], 'outside frame')
    cubes = z[CUBE]
    lights = z[proxy.LIGHT]
    owners = [[p for p in lights if nested(p, cube)] for cube in cubes]
    require(all(len(p)==1 for p in owners), 'missing or repeated cube lighting')
    main = [p for p in lights if not any(nested(p, cube) for cube in cubes)]
    require(len(main)==1 and len(lights)==1+len(cubes), 'ambiguous main lighting')
    main = main[0]
    for key in LIGHTS:
        require(len(z[key])==len(lights) and all(nested(c,p) for c,p in zip(z[key],lights)),
                'wrong lighting parent for '+key)
    for key in MAIN:
        require(len(z[key])==1 and not any(nested(z[key][0],cube) for cube in cubes)
                and nested(z[key][0],main), 'unexpected main scope '+key)
    focus = [r for key in LABELS for r in z[key]]
    require(nonoverlap(sorted(r[:2] for r in focus)) and nonoverlap(sorted(r[2:] for r in focus)),
            'overlapping receiver scopes')
    result = Counter(frame=frame[3]-frame[2], cube_views=len(cubes))
    for key in LABELS:
        for span in z[key]:
            a,b,x,y = span
            if nested(span,main):
                result[key] += y-x
                result[key+' cpu'] += b-a
            else:
                cube_samples[key].append(y-x)
                if key in (SUN,ATM):
                    result['cube_sun_and_atmospherics'] += y-x
    result['other'] = result['frame']-sum(result[k] for k in COMPONENTS[:-1])
    require(result['other']>=0, 'GPU duration accounting')
    return result


def detail(rows, cube_samples):
    def timing(samples):
        return dict(**proxy.distribution(samples), minimum=min(samples)/NS, maximum=max(samples)/NS)

    def measure(name):
        return timing([v[name] for v in rows])

    count=sum(v['cube_views'] for v in rows)
    require(all(len(cube_samples[k])==count for k in LIGHTS),'cube samples')
    return dict(cube_views=count,
                cube_per_call_ms={k:timing(cube_samples[k]) for k in LIGHTS} if count else {},
                gpu_partition_ms={key:measure(key) for key in COMPONENTS},
                receiver_fraction=round(1-sum(v['other'] for v in rows)/sum(v['frame'] for v in rows),6),
                gpu_controls_ms={key:measure(key) for key in LABELS if key not in COMPONENTS},
                cpu_brackets_ms={key:measure(key+' cpu') for key in LABELS})


def analyse(folder):
    cpu,gpu = proxy.read(folder)
    displays,frames = cpu[DISPLAY],gpu['Frame']
    accepted,quality = proxy.join(cpu,gpu)
    require(accepted, 'no complete frames')
    extra,lines = extra_zones(folder/'gpu.tsv')
    bad = {}
    by_display = {k:groups(displays,spans,bad,'gpu') for k,spans in
                  {**extra,proxy.LIGHT:gpu[proxy.LIGHT]}.items()}
    rows = []
    cube_samples = defaultdict(list)
    for i,(a,b) in enumerate(displays):
        owner = containing(frames,a,b)
        if owner is None:
            continue
        require(i not in bad, 'GPU scope crossing display')
        z = defaultdict(list,{k:values[i] for k,values in by_display.items()})
        rows.append(split(frames[owner],z,cube_samples))
    # Refuse to mix a broader lighting population with the original split.
    require(len(rows)==len(accepted) and all(r['frame']==p['frame'] and r[ACCUM]==p[ACCUM]
            for r,p in zip(rows,accepted)), 'display populations disagree')
    return dict(trace_sha256=digest(folder/'world.tracy'),zone_lines=lines,
                ftm=proxy.fast_timer(cpu[proxy.FTM]),join=quality,
                observed=proxy.segment(accepted),receiver=detail(rows,cube_samples))


def checks():
    # The cube intentionally costs more, and precedes the visible view.
    def span(a,b):
        return a,b,a+1000,b+1000
    frame = span(0,200)
    valid = {CUBE:[span(0,100)],proxy.LIGHT:[span(1,99),span(105,195)],
             SUN:[span(5,65),span(110,120)], ATM:[span(66,75),span(130,135)],
             LOCAL:[span(76,80),span(136,140)]}
    for j,key in enumerate(MAIN):
        valid[key] = [span(145+5*j,148+5*j)]
    cubes = defaultdict(list)
    row = split(frame,valid,cubes)
    require(cubes=={SUN:[60], ATM:[9], LOCAL:[4]}, 'incorrect cube samples')
    require([row[k] for k in COMPONENTS]==[10,5,3,69,113], 'incorrect view split')
    for bad in ({CUBE:[]}, {SUN:valid[SUN][1:]}, {ATM:[span(10,30),span(130,135)]},
                {SUN:[span(5,65),(110,120,1050,1060)]}, {ACCUM:[span(197,199)]},
                {proxy.LIGHT:[span(1,99),span(105,196),span(197,198)]}):
        try:
            split(frame,{**valid,**bad},defaultdict(list))
        except ValueError:
            continue
        raise ValueError('bad scope accepted')


def compare(grid,control):
    return dict(spdx='GPL-3.0-or-later', grid=analyse(grid), proxy=analyse(control),
                sources={
                    'lighting':'indra/newview/pipeline.cpp',
                    'variants':'indra/newview/llviewershadermgr.cpp',
                    'cubeSnapshot':'indra/newview/llviewerwindow.cpp',
                    'alpha stochastic':'indra/newview/lldrawpoolalpha.cpp',
                    'main sun program':'class2/deferred/sunLightSSAOF.glsl',
                    'cube sun program':'class2/deferred/sunLightF.glsl',
                    'directional sampling':'class1/deferred/shadowStochasticUtil.glsl',
                    'atmospherics':'class3/deferred/softenLightF.glsl',
                    'alpha receivers':['class2/deferred/alphaF.glsl','class2/deferred/pbralphaF.glsl',
                                       'class3/deferred/materialF.glsl']},
                scope=[
                    'Distributions in milliseconds per matched display except cube_per_call_ms, '
                    'which uses each individual cube view. Frame timer samples are independent.',
                    'GPU partition assigns sun, atmospherics and accumulation to the only non-cube '
                    'renderDeferredLighting call. Require enclosing CPU and GPU intervals to agree. '
                    'Every cubeSnapshot encloses its own lighting call.',
                    'Other includes all time outside the three receivers in both main and cube views. '
                    'Controls, CPU brackets and the original proxy breakdown overlap the partition. '
                    'Never add them. CPU brackets measure CPU time between GPU marker submissions.',
                    'Independent sessions and viewpoints. Elapsed GPU scopes can include waits. '
                    'Tracy does not establish texture residency or a causal driver mechanism.',
                    'Shader paths are relative to indra/newview/app_settings/shaders. '
                    'The main sun program includes SSAO in the observed soften-shadow configuration. '
                    'Cube snapshots select the separate sun program without SSAO.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('grid',nargs='?',type=Path)
    parser.add_argument('proxy',nargs='?',type=Path)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--test',action='store_true')
    args=parser.parse_args()
    checks()
    if args.grid and args.proxy:
        result=compare(args.grid,args.proxy)
        text=json.dumps(result,indent=2,allow_nan=False)+'\n'
        if args.record:
            for name,pin,count in [('grid',GRID,128),('proxy',proxy.BASELINE,1168)]:
                run=result[name]
                require(run['trace_sha256']==pin and run['join']['accepted']==count, 'unexpected trace')
            TARGET.write_text(text,encoding='utf-8',newline='\n')
        print(text,end='')
    elif args.test and not (args.grid or args.proxy or args.record):
        print('GPU receiver partition and invalid containment checks passed')
    else:
        parser.error('specify two export directories or --test')
