# SPDX-License-Identifier: GPL-3.0-or-later
"""Fail closed on regressions in Stochastic lamp proxy admission.

Run with no arguments to check the source. Add the viewer log after a walk.
These checks complement a GPU capture. Work and reuse counters alone cannot
see standalone glTF draws, the classic body pool or rigid attachments.
Legacy remains a separate control and keeps its original casters.
"""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import re

import shadow_work as work


def require(condition, message):
    if not condition:
        raise ValueError(message)


def code(name):
    src = (work.VIEW/name).read_text(encoding="utf-8")
    # Comments and diagnostic strings must never satisfy a guard.
    src = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"', ' ', src, flags=re.S)
    return re.sub(r'\s+', '', src)


def body(src, signature):
    require(src.count(signature) == 1, 'expected exactly one ' + signature)
    start = src.index('{', src.index(signature))
    depth = 1
    for i in range(start+1, len(src)):
        depth += (src[i] == '{') - (src[i] == '}')
        if not depth:
            return src[start+1:i]
    raise ValueError('unterminated ' + signature)


def audit():
    pipeline = code('pipeline.cpp')
    lamps = code('llprojectorshadows.cpp')
    shadow = body(pipeline, 'voidLLPipeline::renderShadow(')
    original = (work.VIEW/'pipeline.cpp').read_text(encoding='utf-8')
    legacy = original[original.index('void LLPipeline::generateSunShadow('):
                      original.index('void LLPipeline::renderGroups(')]
    sort = body(pipeline, 'voidLLPipeline::postSort(')
    visible = body(pipeline, 'voidLLPipeline::markVisible(')
    bridge = body(pipeline, 'staticboolexcludeProxyBridge(')
    manager = body(code('gltfscenemanager.cpp'), 'voidGLTFSceneManager::render(U8variant,')
    update = body(lamps, 'voidLLProjectorShadows::update(')
    setup = body(lamps, 'voidLLProjectorShadows::setupLight(')
    draw = body(lamps, 'F32LLProjectorShadows::drawAvatars(')
    layer = body(lamps, 'voidLLProjectorShadows::renderLayer(')
    problems = []
    def check(ok, msg):
        if not ok:
            problems.append(msg)

    check(re.match(r'if\(llproxy::enabled\(\)\)\{?return0(?:\.0?)?f?;', draw),
          'guard drawAvatars before probe, replay and GL state')
    check(re.match(r'if\(llproxy::enabled\(\)\)\{?return;', layer),
          'guard renderLayer before any publication')
    check('probe.start(frame);if(grid.proxy&&probe.enabled){probe.enabled=false;' in update and
          update.count('probe.enabled=') == 1 and
          update.index('probe.start(frame);') < update.index('probe.gpu.allocate('),
          'keep whole geometry but reject detailed replay against a fixed-only proxy atlas')
    tile = body(lamps, 'voidLLProjectorShadows::renderTile(')
    check('constbooldirect=mPages&&mPages->direct(rec.rect);' in tile and
          'constU32target=direct?mFboL:mFboS;' in tile and
          'glBindFramebuffer(GL_FRAMEBUFFER,target);' in tile and
          'if(!direct){copyTile(mAtlasS,rec.rect,mAtlasL,rec.rect);' in tile and
          'constboolground=!producer.proxy&&' in setup,
          'avoid reading uncommitted static tiles on the direct lamp path')
    check(update.count('overlay_faces.push_back(') == 1 and
          re.search(r'if\([^;{}]*!llproxy::enabled\(\)[^;{}]*\)\{?overlay_faces\.push_back\(', update),
          'do not queue current-pose overlays in proxy mode')
    check(setup.count('llproxy::pass.publish(') == 1, 'require explicit proxy publication')
    check(lamps.count('gPipeline.renderShadow(') == 2 and
          pipeline.count('renderShadow(') == 5, 'unexpected additional shadow producer')
    # Pin the complete original directional + two-slot Legacy producer after
    # universal newline normalization. Neither establishes a local pool pass.
    check(hashlib.sha256(legacy.encode()).hexdigest() ==
          '89ca76c82fda763a19d298bcd548291b3fd37309643f6d8bede340e2265aa58e',
          'directional / Legacy producer changed')
    check(shadow.startswith('if(sLocalShadowPass==LOCAL_SHADOW_DYNAMIC&&llproxy::enabled())return;'),
          'reject dynamic proxy calls at renderShadow entry')
    check('clearRenderTypeMask(RENDER_TYPE_AVATAR,RENDER_TYPE_CONTROL_AV,END_RENDER_TYPES);renderGeomShadow(' in shadow,
          'mask classic, impostor and control body pools on fixed passes')
    # One map feeds simple, MDI, mask, fullbright, PBR and both blend/tint loops.
    gather = sort.split('sCull->pushDrawInfo(')[0]
    static = 'constboolproxy_fixed=sLocalShadowPass==LOCAL_SHADOW_STATIC&&llproxy::enabled();'
    check(static in visible and 'if(proxy_fixed&&excludeProxyBridge(root)){return;}' in visible and
          all(term in bridge for term in ('isAttachment()', 'isHUDAttachment()', 'isAnimatedObject()',
                                           'isAvatar()', 'getAvatar()')), 'missing static bridge guard')
    check(pipeline.count('sCull->pushDrawInfo(') == 1 and static in gather and
          gather.endswith('if(proxy_fixed&&(!info||info->mAvatar||info->mSkinInfo))continue;') and
          all(key in gather for key in ('if(proxy_fixed){', 'excludeProxyBridge(bridge->mDrawable)',
                                         'PARTITION_AVATAR', 'PARTITION_CONTROL_AV', 'PARTITION_HUD')),
          'guard postSort by attachment/animated group and per-info rig ownership')
    # GLTFSceneManager traverses mObjects globally, outside the render map.
    check('constboolproxy_lamp=(LLPipeline::sLocalShadowPass==LLPipeline::LOCAL_SHADOW_STATIC||'
          'LLPipeline::sLocalShadowPass==LLPipeline::LOCAL_SHADOW_DYNAMIC)&&llproxy::enabled();' in manager and
          all(term in manager.split('render(*asset,')[0] for term in
              ('if(proxy_lamp){', 'object->getRootEdit()', 'root->isAttachment()', 'root->isAnimatedObject()',
               'root->getAvatar()', 'object->getAvatar()){continue;}')),
          'exclude independent attached and animated glTF assets, including MULTI_UV')
    check('llshadowcost::Pose' in update and 'mPages->ranges.meter' in update,
          'dynamic work and rigged submission counters disconnected')
    require(not problems, '\n'.join(problems))


PROXY = 'ProxyCasterV1 '
READY = PROXY+'ready 512x512 samples=8 reads=4'
RECEIVERS = {'ProxyReceiverV1 ready Deferred '+name+' Shader'
             for name in ('Light', 'SpotLight', 'MultiSpotLight')}
FIELDS = set(('frames bodies parts shells skipped deferred builds hits prepared lights faces '
              'ownFaces submitted pixels misses poseMs drawMs').split())
FITTED = {'fitted', 'fittedTriangles'}


def parse_proxy(line):
    tokens = line.split(PROXY, 1)[1].split()
    data = dict(pair.split('=', 1) for pair in tokens)
    require(len(data) == len(tokens) and data.keys() in (FIELDS, FIELDS | FITTED),
            'unknown, duplicate or incomplete proxy fields')
    row = {}
    for key, raw in data.items():
        if key.endswith('Ms'):
            require(re.fullmatch(r'[0-9]+(?:\.[0-9]*)?(?:[eE][+-]?[0-9]+)?', raw)
                    and math.isfinite(float(raw)), 'invalid proxy timing')
            row[key] = float(raw)
        else:
            bits = 64 if key in ('submitted', 'pixels', 'fittedTriangles') else 32
            require(re.fullmatch(r'[0-9]{1,20}', raw) and int(raw) < 1 << bits, 'invalid proxy counter')
            row[key] = int(raw)
    faces, lights, prepared = row['faces'], row['lights'], row['prepared']
    require(row['frames'] == 64 and not row['misses'], 'incomplete or stale proxy publication')
    require(lights <= faces <= 6*lights and row['ownFaces'] <= faces and
            faces <= row['pixels'] <= faces*544*544 and
            faces <= row['submitted'] <= prepared*faces, 'inconsistent proxy face totals')
    require(not row['ownFaces'] or row['bodies'] or row['shells'] or row.get('fitted'),
            'own face without a prepared avatar')
    if 'fitted' in row:
        require(row['fitted'] <= row['fittedTriangles'] <= prepared and
                bool(row['fitted']) == bool(row['fittedTriangles']), 'inconsistent fitted geometry')
    if not row.get('fitted'):
        # appendPerson has 3720 triangles. A fallback shell has 24 and
        # each successful attachment part contributes one to four shells.
        extra = prepared - 3720*row['bodies'] - 24*row['shells']
        require(24*row['parts'] <= extra <= 96*row['parts'] and extra % 24 == 0 and
                row['submitted'] % 24 == 0, 'unexpected proxy topology')
    return row


def summarize(lines):
    selected, receivers, ready = [], set(), False
    proxy = Counter()
    schema = None
    for line in lines:
        if work.TAG in line or 'CasterReuseV1 ' in line:
            selected.append(line)
        if 'ProxyReceiverV1 ready ' in line:
            receivers.update(marker for marker in RECEIVERS if marker in line)
        if PROXY not in line:
            continue
        if line.rstrip().endswith(READY):
            ready = True
            continue
        require(ready and receivers == RECEIVERS, 'missing Stochastic proxy startup')
        row = parse_proxy(line)
        require(schema is None or schema == row.keys(), 'mixed proxy telemetry versions')
        schema = row.keys()
        proxy.update(row)
    require(proxy['frames'] and proxy['submitted'] and proxy['ownFaces'],
            'no complete proxy work with own-avatar submissions')
    require(all(math.isfinite(v) for v in proxy.values()), 'proxy timing overflow')
    t = work.summarize(selected)
    require(sum(t['fixed'].values()) > 0 and t['timed'] > 0, 'no timed fixed shadow work')
    require(not t['calls']['pose'] and not t['integrity_failures'], 'stale, invalid or detailed shadow work')
    keys = set('frames draws inputTriangles skippedTriangles omittedDraws spans fallbackDraws builds poses hits deferred'.split())
    blocks = 0
    for line in selected:
        if 'CasterReuseV1 ' not in line:
            continue
        parts = line.split('CasterReuseV1 ', 1)[1].split()
        row = dict(item.split('=', 1) for item in parts)
        require(len(parts) == len(row) and row.keys() == keys, 'unknown rigged telemetry')
        require(row.pop('frames') == '64' and all(v == '0' for v in row.values()),
                'detailed rigged work or malformed reuse block')
        blocks += 1
    require(0 < blocks*64 <= t['frames'], 'missing or unmatched rigged telemetry blocks')
    # The proxy prepares even on displays where no fixed atlas update runs.
    # Its 64-display blocks do not share the fixed meter's denominator.
    return dict(frames=t['frames'], reuseBlocks=blocks, detailedCalls=t['calls']['pose'],
                riggedTriangles=0, fixedCalls=t['fixed'], proxyBlocks=proxy['frames']//64,
                proxy=dict(proxy))


def checks():
    fixed = ('ShadowWorkV1 frames=64 boxes=0 global=0 hits=0 repeats=0 failed=0 timed=63 missed=1 '
             'active=1 retained=1 promoted=0 under=0 extra=0 stale=0 fallback=0 calls=1,0,0,0,0 '
             'fixed=1,0,0 poses=0,0,0 base=0,0,0 causes=1,0,0,0,0,0,0,0,0 '
             'sources=1,0,0,0,0,0,0,0,0,0 cpuMs=1,0,0,0,0 gpuNs=10,0,0,0,2')
    reuse = ('CasterReuseV1 frames=64 draws=0 inputTriangles=0 skippedTriangles=0 omittedDraws=0 '
             'spans=0 fallbackDraws=0 builds=0 poses=0 hits=0 deferred=0')
    active = ('ProxyCasterV1 frames=64 bodies=64 parts=64 shells=0 skipped=0 deferred=1 builds=1 '
              'hits=63 prepared=239616 lights=64 faces=128 ownFaces=128 submitted=479232 '
              'pixels=524288 misses=0 poseMs=1.5 drawMs=3e-2')
    idle = PROXY+' '.join(k+'='+('64' if k == 'frames' else '0') for k in sorted(FIELDS))
    start = [READY, *sorted(RECEIVERS)]
    base = [*start, fixed, reuse]
    good = summarize([*base, idle, active, active])
    require(good['frames'] == 64 and good['proxyBlocks'] == 3 and
            good['proxy']['frames'] == 192 and good['proxy']['submitted'] == 958464 and
            good['proxy']['ownFaces'] == 256 and good['proxy']['poseMs'] == 3 and
            'fitted' not in good['proxy'], 'bad proxy aggregation')
    fitted = active+' fitted=2 fittedTriangles=200'
    require(summarize([*base, fitted])['proxy']['fittedTriangles'] == 200, 'lost fitted counts')
    bad = [[fixed, reuse], base, [*base, idle], [*base, active, fitted],
           [*base[1:], active], [*base[:-1], active],
           [*start, fixed, reuse.replace('draws=0', 'draws=1'), active]]
    for token in ('ownFaces=0', 'ownFaces=129', 'frames=63', 'pixels=0', 'pixels=90000000',
                  'lights=0', 'submitted=0', 'faces=-1', 'drawMs=nan', 'poseMs=1e999',
                  'prepared=239615', 'misses=1', 'hits=4294967296'):
        bad.append([*base, re.sub(token.split('=')[0]+r'=\S+', token, active)])
    for extra in (' fitted=2', ' fittedTriangles=200', ' fitted=1 fittedTriangles=0',
                  ' ownFaces=128', ' unknown=1'):
        bad.append([*base, active+extra])
    for lines in bad:
        try:
            summarize(lines)
        except ValueError:
            continue
        raise AssertionError('bad proxy telemetry accepted')
    print('Proxy aggregation, fitted geometry and', len(bad), 'negative controls passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, nargs='?')
    parser.add_argument('--test', action='store_true')
    args = parser.parse_args()
    audit()
    print('Local shadow source checks passed')
    if args.test:
        checks()
    if args.log:
        with args.log.open(encoding='utf-8', errors='replace') as source:
            print(json.dumps(summarize(source), indent=2))
