# SPDX-License-Identifier: GPL-3.0-or-later
"""Join the pinned Firestorm and integration inventories with the current source.

The default verifies evidence/cutover.json. --record updates that one file.
No viewer, network, GPU, private logs, source fragments or runtime claims.
"""
import argparse
from collections import Counter
import csv
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess

import inventory


ROOT = inventory.ROOT
REPO = ROOT.parents[1]
OUTPUT = ROOT / 'evidence/cutover.json'
PINS = {
    'oracle.csv': '839ea3c8a729163892b7b5944e3e734baa199b4c232883f54a185a600fc8537a',
    'programs.csv': 'f2d3982aa5a8f0bf80d24acb5ee046bed3551763403c2e87ddcee9620d17a6c6',
    'migration-delta.csv': '835e5399eb2459e3ebee7c0a2cbc6fc1cdc4d74779fc73829088f8d3e16bd20a',
}

# Each key is a review queue. Scenarios in chapter 6 are necessary checks.
# Every queue remains open until its consumers have independent evidence.
BOUNDARIES = {
    'Frame': ('M4', 'View requests and ordered graph outputs', 'Q05 Q09 Q13', 'Compare pass exclusions, tap order and side effects under camera cuts.'),
    'Geometry': ('M4', 'Scene ranges, spatial versions and draw packets', 'Q03 Q08', 'Check winding, face IDs, rebasing, occlusion and deletion with partial LOD arrival.'),
    'SurfaceMaterial': ('M4', 'Material records and Slang surface variants', 'Q02 Q03 Q04', 'Match G-buffer flags, alpha coverage, depth and final colour across rigid and skinned variants.'),
    'Avatar': ('M4', 'Pose and attachment versions per actor', 'Q04 Q08 Q16', 'Compare whole-body depth, colour and caster pose through attachment changes and impostor transitions.'),
    'Bake': ('M4', 'Wearable layer graph and bake publication', 'Q04 Q10', 'Replace clothing mid-bake and reject an older completion. Compare eyes, skin and alpha.'),
    'Alpha': ('M4', 'Stable ordered blend spans', 'Q03 Q05', 'Match visibility on both sides of water with hair, particles and a thin tinted floor.'),
    'Land': ('M4', 'Terrain patch and vegetation packets', 'Q06 Q08', 'Cross LOD and region seams while painting terrain and moving cutout foliage.'),
    'Sky': ('M4', 'Frozen environment and atmosphere inputs', 'Q06 Q09', 'Compare day and night transitions, horizon, fog and cube capture time.'),
    'Water': ('M4', 'Water, exclusion mask and scene copy passes', 'Q05 Q09', 'Cross the plane in both directions and check fog, reflections and ordering.'),
    'Light': ('M4', 'Ordered light set and direct response', 'Q02 Q07', 'Match eligibility, batches, projector image and additive HDR contributions with both extensions off.'),
    'Shadows': ('M4', 'Directional and projector visibility per light', 'Q04 Q08', 'Match slot changes, edge coverage, moving casters and off-camera occlusion.'),
    'Probe': ('M4', 'Isolated capture and filtered cube versions', 'Q09 Q14', 'Replace a partial cube during teleport. Check orientation and prevent history or recursion leaks.'),
    'Targets': ('M4', 'Graph attachment and subresource recipes', 'Q09 Q13 Q14', 'Verify shared depth, clears, sample counts, colour format and readback after resize.'),
    'Image': ('M4', 'Image versions, residency and sampler keys', 'Q02 Q10', 'Check mip eviction, sRGB, borders and late content replacement with a full upload queue.'),
    'Upload': ('M4', 'CPU byte leases and device upload tickets', 'Q10 Q14 Q16', 'Race delayed decode against teleport, worker startup failure and shutdown. Check ownership and stalls.'),
    'Surface': ('M5', 'Window adapter and single presentation owner', 'Q01 Q11 Q14', 'Exercise DPI, minimize, loss, worker teardown and profile rejection per supported platform.'),
    'Device': ('M5', 'GL 4.6 command owner, epochs and retirement', 'Q01 Q14', 'Poison state, reject stale handles and destroy during in-flight work without worker-side GL cleanup.'),
    'Encoder': ('M5', 'Ordered primitive and state packets', 'Q03 Q11', 'Compare quad winding, nested matrices, colour and clipping across adjacent batches.'),
    'Shader': ('M5', 'Slang manifest, reflection and immutable programs', 'Q01 Q03 Q14', 'Check cold and warm links, position invariance, layout mismatches and atomic variant reload.'),
    'Media': ('M5', 'Media dirty rectangles and recipient versions', 'Q10 Q11 Q14', 'Check row pitch, usable extent, origin, clicks and cancelled plugin updates after resize.'),
    'Font': ('M5', 'Glyph run layout and atlas leases', 'Q10 Q11', 'Compare fallback glyphs, emoji, kerning, baseline and eviction during drawing.'),
    'Overlay': ('M5', 'UI clip stack and painter-order stream', 'Q10 Q11 Q13', 'Compare nested clips, text, menus, focus, minimap and world-only capture exclusions.'),
    'HUD': ('M5', 'Independent HUD view and 3D draw order', 'Q04 Q11 Q13', 'Check zoom, depth, names, visibility mask and inclusion in captures.'),
    'Aux': ('M5', 'Named offscreen views and cancellable output tickets', 'Q04 Q13 Q14', 'Compare preview and tiled or cube snapshots with crop, rotation and cancellation.'),
    'Post': ('M5', 'Ordered display transforms and history keys', 'Q12 Q13', 'Check intermediate luminance, AA, focus, legacy gamma and final tap on history reset.'),
    'Tools': ('M5', 'Pick queries, selection identities and debug packets', 'Q03 Q11 Q13', 'Compare hit priority, face and UV through scale and deletion. Check debug visibility masks.'),
    'Policy': ('M5', 'Policy stamps at extraction and delivery', 'Q11 Q13', 'Revoke permissions during capture and verify restricted pixels and stale picks cannot escape.'),
    'Fixture': ('M9', 'Data-only fixture adapters', 'Q01 Q14', 'Run test targets without legacy shader globals or an implicit native context.'),
    'Retire': ('M9', 'Build graph, packaged assets and obsolete entry points', 'Q01 Q14', 'Check linked imports, loader names, runtime variants and clean staged assets on each platform.'),
    'Recorder': ('M9', 'Private experiment and recording hooks', 'Q13 Q14', 'Verify absence from product linkage, generated shaders, environment switches and callbacks.'),
    'LampExtension': ('M9', 'Independent lamp extension admission', 'Q15 Q16 Q17 Q18 Q19', 'Gate transmission and virtual point shadows separately with analytic and dense controls.'),
}

# Stable event keys in the pinned cache log. These are comparison cohorts.
# No label-to-source or program-equivalence inference is made here.
COHORTS = {
    'Water': [('surface, underwater and haze', '1-2 147')],
    'Post': [('glow, extraction and combine', '3-4 14-15'), ('vignette', '5'),
             ('meter and exposure', '165-167'), ('tone, gamma and bypass', '168-175'),
             ('FXAA qualities', '176-179'), ('SMAA edge, weights and blend per quality', '180-191'),
             ('sharpening and legacy gamma', '192-193'), ('focus, noise and bypass', '194-198'),
             ('buffer visualization', '208')],
    'Aux': [('snapshot frame', '6'), ('object, rigged and physics preview', '44-46')],
    'Tools': [('face, normals and specular highlights', '7-10 48'), ('pathfinding', '12-13'),
              ('rigid and skinned debug normals', '22-27')],
    'Overlay': [('UI colours and clip', '11 18 28 33')],
    'HUD': [('PBR and alpha', '93 96 127'), ('fullbright and shiny', '133 136 139 142')],
    'Targets': [('filter and compare', '16-17'), ('colour and depth copy', '31-32')],
    'Geometry': [('occlusion, skinned and cube', '19-21')],
    'Shader': [('benchmark', '29')],
    'Probe': [('display and environment', '30 199'), ('mips, radiance, hero and irradiance', '35-39'),
              ('probe sun', '123')],
    'SurfaceMaterial': [('mask and diffuse including non-indexed', '34 42 49-54'),
                        ('bump and normal generation', '40-41 55-56 205'),
                        ('material slots 0 through 15', '57-72'), ('skinned material slots 16 through 31', '73-88'),
                        ('PBR opaque and glow', '89-92'), ('fullbright, shiny and emissive', '131-132 134-135 140-141 143-144')],
    'Avatar': [('impostor and alpha impostor', '43 102 128-129'), ('body, eyes and alpha', '47 130 163-164')],
    'Alpha': [('PBR blend', '94-95'), ('classic and fullbright alpha', '125-126 137-138')],
    'Land': [('height, paint and classic terrain', '97-98 162'), ('tree', '99')],
    'Shadows': [('tree and skinned tree', '100-101'), ('opaque, skinned and cube', '148-150'),
                ('fullbright and classic masks', '151-154'), ('glTF mask and blend', '155-158'),
                ('avatar, alpha and mask', '159-161')],
    'Light': [('point volume and 16 multi-light entries', '103-119'), ('box and fullscreen projector', '120-121'),
              ('sun, blur and soften', '122 124 145'), ('BRDF generation', '206'), ('screen reflection', '207')],
    'Sky': [('haze and celestial passes', '146 200-204')],
    'Policy': [('RLVa sphere', '209')],
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def rows(name):
    text = (OUTPUT.parent / name).read_text(encoding='utf-8')
    require(hashlib.sha256(text.encode()).hexdigest() == PINS[name], 'review changed input ' + name)
    return list(csv.DictReader(io.StringIO(text)))


def group_programs(programs):
    ids = {int(r['event']): r for r in programs}
    require(len(ids) == len(programs) == 209, 'cache event identity')
    seen, groups = set(), []
    for boundary, cohorts in COHORTS.items():
        for name, spans in cohorts:
            events = []
            for span in spans.split():
                ends = list(map(int, span.split('-')))
                events.extend(range(ends[0], ends[-1] + 1))
            for i in events:
                require(i in ids and i not in seen, f'duplicate or missing cache event {i}')
                owner = 'Overlay' if boundary == 'HUD' else boundary
                require(ids[i]['first_review_owner'] == inventory.program_route(ids[i]['label']) == owner,
                        f'wrong family at cache event {i}')
                seen.add(i)
            groups.append(dict(boundary=boundary, family=name, events=events))
    require(seen == ids.keys(), 'ungrouped program')
    return groups


LIB = 'indra/llrender/'
GLSL = inventory.SHADER
SLANG = GLSL.rstrip('/') + '_slang/'
GENERATED = 'experiments/llrender/proof/generated/'
HEADERS = {'.h', '.hh', '.hpp', '.hxx', '.inl'}
CODE = HEADERS | {'.c', '.cc', '.cpp', '.cxx', '.m', '.mm'}
STRIP = re.compile(
    r'//[^\n]*|/\*.*?\*/|R"(?P<tag>\w{0,16})\(.*?\)(?P=tag)"|'
    r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
CALL = re.compile(r'\b((?:gl[A-Z]|glu[A-Z]|wgl[A-Z]|glX[A-Z]|egl[A-Z]|CGL[A-Z]|'
                  r'OSMesa[A-Z]|SDL_GL_|glfw[A-Z])\w*)\s*\(')
LOOKALIKES = {'glPointToScreen', 'glRectToScreen', 'glReady', 'glSwapBuffers', 'glTF'}
COMPAT = re.compile(r'gl(?:Begin|End|MatrixMode|(?:Push|Pop)(?:ClientAttrib|Attrib|Matrix)|'
                    r'Color[34]\w*|Material[fi]v?|LoadIdentity|LoadMatrix[fd]|VertexPointer|'
                    r'ClientActiveTexture|(?:En|Dis)ableClientState|AreTexturesResident)$')
INDICATORS = {key: re.compile(r'\b(?:' + expr.replace('[[:space:]]', r'\s') + ')')
              for key, expr in inventory.GROUPS.items() if key != 'context'}
INDICATORS.update({
    'loader': re.compile(r'\b(?:PFN(?:W?GL|EGL)\w+PROC|gl[A-Z]\w*\s*=\s*\(|GLH_EXT_GET_PROC_ADDRESS)\b'),
    'window': re.compile(r'\b(?:(?:NSOpenGL|SDL_GL_|glX|wgl|egl|CGL|OSMesa)[A-Z]\w*|'
                         r'(?:create|destroy|make|restore|acquire)SharedContext|swapBuffers|glSwapBuffers|makeContextCurrent)\b'),
    'immediate': re.compile(r'\bgGL\s*\.\s*(?:begin|vertex\w*|color\w*|matrixMode|end)\s*\('),
    'recorder': re.compile(r'\b(?:LL_RENDER_EXTRACT\w*|render_extract|llvolume_observer|llproxy|llcomposite|llshadowreuse|llshadowmotion)\b'),
    'media': re.compile(r'\b(?:LLViewerMediaImpl|LLPluginClassMedia|LLMediaTexture|LLViewerMediaTexture)\b'),
    'transfer': re.compile(r'\b(?:LLImageGLThread|LLTextureFetchWorker|LLTextureCacheWorker)\b'),
})


def scan(text):
    source = STRIP.sub(' ', text)
    calls = Counter(c for c in CALL.findall(source) if c not in LOOKALIKES)
    groups = {name for name, regex in INDICATORS.items() if regex.search(source)}
    if calls:
        groups.add('native')
    return groups, calls


def shader_boundary(path):
    name = path.lower()
    for expr, key in [
            ('/interface/(copy|onetexturefilter|twotexturecompare)', 'Targets'),
            ('/interface/pbrterrainbake', 'Land'), ('/post/snapshotframe', 'Aux'),
            ('/environment/srgb', 'Image'), ('cloudshadow', 'Sky'),
            ('shadowalphatrans|localshadow\\.vert', 'LampExtension'),
            ('/deferred/(pbrglow|diffusealphamaskindexed)|/core/gbuffer', 'SurfaceMaterial'),
            ('/windlight/', 'Sky')]:
        if re.search(expr, name):
            return key
    return inventory.shader_route(path)


def explicit(path):
    if path == 'indra/llmath/llvolume.cpp':
        return 'Geometry'
    if path == 'indra/llmath/llvolumeobserver.h':
        return 'Recorder'
    if path.startswith((SLANG, GLSL)):
        return shader_boundary(path)
    if path == LIB + 'llwindowframebuffer.h':
        return 'Surface'
    if path.startswith('indra/newview/render_extract/m5_'):
        return {'m5_display': 'Device', 'm5_world': 'Geometry', 'm5_alpha': 'Alpha', 'm5_material': 'SurfaceMaterial',
                'm5_gbuffer': 'Geometry', 'm5_mesh': 'Geometry', 'm5_opaque': 'Geometry',
                'm5_opaque_compare': 'Recorder',
                'm5_stall': 'Recorder', 'm5_stall_log': 'Recorder', 'm5_sun_draw': 'Shadows'}[Path(path).stem]
    if path in {GENERATED + 'window_geometry.inl', GENERATED + 'alpha_measure.inl', GENERATED + 'sun_depth.inl'}:
        return 'Shader'
    if path == 'indra/newview/render_extract/sun_capture.h':
        return 'Shadows'
    if path.startswith(GENERATED) or '/render_extract/' in path:
        return 'Recorder'
    if path in {LIB + 'CMakeLists.txt', 'indra/newview/CMakeLists.txt', 'indra/newview/viewer_manifest.py'}:
        return 'Retire'
    if path.startswith('indra/media_plugins/') and Path(path).stem.startswith('media_plugin_'):
        return 'Media'
    if '/tests/' in path or '/integration_tests/' in path:
        return None
    if path.startswith('indra/newview/'):
        if Path(path).stem in {'lldirectionalshadowgate', 'llshadowcascadefit', 'llshadowmethod'}:
            return 'Shadows'
        if re.match(r'll(?:shadow|localshadow|pointshadow|projector|proxy|composite|ownshadow)', Path(path).stem):
            return 'LampExtension'
    for pattern, key in [
            ('llfont', 'Font'), ('llhud', 'HUD'), ('ll(?:viewer)?texlayer', 'Bake'),
            ('ll(?:viewertexture(?:list)?$|texturefetch|texturecache|imagegl|imageworker)', 'Upload'),
            ('ll(?:viewermedia|viewerparcelmedia|mediactrl|pluginclassmedia|pluginprocess)', 'Media'),
            ('llriggedrevision', 'Geometry'), ('llprofiler', 'Device'), ('llvisualeffect', 'Policy'),
            ('llinspectobject', 'Overlay')]:
        if re.match(pattern, Path(path).stem):
            return key
    if path.endswith('/gltf/animation.cpp'):
        return 'Avatar'
    return None


def route(path, groups, old):
    if '/tests/' in path or '/integration_tests/' in path:
        return 'Fixture'
    choice = explicit(path)
    if choice or old:
        return choice or old
    if 'media' in groups:
        return 'Media'
    if 'transfer' in groups:
        return 'Upload'
    return inventory.route(path, groups)


def manifest(present):
    spec = json.loads((REPO / SLANG / 'manifest.json').read_text(encoding='utf-8'))
    entries = spec['shaders']
    require(spec['outputDir'] == GLSL + 'slang_gen', 'check Slang output directory')
    for key in ('name', 'output'):
        require(len({x[key] for x in entries}) == len(entries), 'duplicate Slang ' + key)
    require({spec['outputDir'] + '/' + x['output'] for x in entries} ==
            {p for p in present if p.startswith(GLSL + 'slang_gen/')}, 'missing or orphaned generated GLSL')
    for x in entries:
        src, dst = SLANG + x['source'], spec['outputDir'] + '/' + x['output']
        require(src in present and shader_boundary(src) == shader_boundary(dst),
                'missing or misrouted Slang asset ' + src)
    return entries


def status(data, pin):
    if data is None:
        return 'absent'
    if not pin:
        return 'outside-pins'
    normalized = data.replace(b'\r\n', b'\n')
    header = b'blob %d\0' % len(normalized)
    return 'same' if hashlib.sha1(header + normalized).hexdigest() == pin else 'changed'


def classify(path, data, oracle, delta):
    old = (delta or oracle).get('first_review_owner')
    suffix = Path(path).suffix.lower()
    groups, calls = set(), Counter()
    if data and suffix in CODE:
        groups, calls = scan(data.decode('utf-8', errors='replace'))
    if not (old or explicit(path) or path.startswith(LIB)):
        if not groups or (suffix in HEADERS and groups <= {'scene', 'ui'}):
            return None
    boundary = route(path, groups, old)
    secondary = set()
    for name, key in [('loader', 'Device'), ('window', 'Surface'), ('native', 'Device'),
                      ('immediate', 'Encoder'), ('media', 'Media'), ('recorder', 'Recorder'),
                      ('transfer', 'Upload')]:
        if name in groups:
            secondary.add(key)
    if path == GENERATED + 'window_geometry.inl':
        secondary.update(['Device', 'Geometry'])
    elif path == GENERATED + 'sun_depth.inl':
        secondary.update(['Device', 'Geometry', 'Shadows', 'Targets'])
    elif path == GENERATED + 'alpha_measure.inl':
        secondary.update(['Device', 'Alpha', 'Targets'])
    elif path.startswith(GENERATED):
        secondary.update(['Shader', 'LampExtension'])
    if path.startswith('indra/newview/render_extract/m5_world.'):
        secondary.update(['Light', 'Avatar', 'SurfaceMaterial', 'Image'])
    if path.startswith('indra/newview/render_extract/m5_display.'):
        secondary.update(['Frame', 'Surface', 'Targets', 'Geometry', 'Alpha', 'Shadows'])
    if path == 'indra/newview/render_extract/sun_capture.h':
        secondary.update(['Frame', 'Geometry', 'Recorder'])
    if path.startswith((GLSL, SLANG)) or path == 'indra/newview/viewer_manifest.py':
        secondary.add('Shader')
    if boundary == 'LampExtension':
        secondary.add('Shadows')
    if boundary == 'Upload' or path.endswith('/llviewermedia.cpp'):
        secondary.add('Image')
    if path.endswith('/lldrawpool.cpp'):
        secondary.add('Encoder')
    if path.endswith('/llglstates.h'):
        secondary.add('SurfaceMaterial')
    if path == 'indra/newview/CMakeLists.txt':
        secondary.add('Recorder')
    if any(c.startswith(('glX', 'egl', 'wgl', 'SDL_GL_', 'CGL', 'OSMesa', 'glfw')) for c in calls):
        secondary.add('Surface')
    secondary.discard(boundary)
    require({boundary, *secondary} <= BOUNDARIES.keys(), 'no contract for ' + path)
    result = dict(path=path, boundary=boundary,
                  working=status(data, delta.get('target_blob', oracle.get('blob'))))
    if old:
        result['first_review_owner'] = old
    if oracle:
        result['oracle'] = oracle['scope']
        if 'context' in oracle['indicators'].split():
            result['oracle_context'] = True
    if delta:
        result['delta'] = delta['scope_difference']
    if secondary:
        result['also'] = sorted(secondary)
    if groups:
        result['indicators'] = sorted(groups)
    if calls:
        result['native'] = dict(sorted(calls.items()))
        legacy = sorted(c for c in calls if COMPAT.fullmatch(c))
        if legacy:
            result['compat'] = legacy
    return result


def build():
    oracle = {r['path']: r for r in rows('oracle.csv')}
    delta = {r['path']: r for r in rows('migration-delta.csv')}
    programs = rows('programs.csv')
    cohorts = group_programs(programs)
    require(len(oracle) == 595 and len(delta) == 201, 'duplicated source path')
    for path in oracle.keys() & delta.keys():
        require(oracle[path]['first_review_owner'] == delta[path]['first_review_owner'],
                'first owner split ' + path)
    scenarios = set(re.findall(r'^\| (Q\d\d) \|', (ROOT / '06-migration.md').read_text(encoding='utf-8'), re.M))
    for key, (_, _, refs, _) in BOUNDARIES.items():
        require(set(refs.split()) <= scenarios, 'missing qualification scenario for ' + key)
    owners = Counter(r['first_review_owner'] for r in oracle.values())
    owners.update({row['first_review_owner']: 0 for row in [*delta.values(), *programs]})
    require(owners.keys() <= BOUNDARIES.keys(), 'missing historical owner')

    files = subprocess.check_output(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard',
                                     '--', 'indra', GENERATED], cwd=REPO).decode('utf-8').split('\0')
    selected, present = [], set()
    for path in sorted(set(files) | oracle.keys() | delta.keys()):
        if not (path in oracle or path in delta or path.startswith(LIB) or
                Path(path).suffix.lower() in CODE or explicit(path)):
            continue
        file = REPO / path
        data = file.read_bytes() if file.is_file() else None
        if data is not None:
            present.add(path)
        obj = classify(path, data, oracle.get(path, {}), delta.get(path, {}))
        if obj:
            selected.append(obj)
    paths = {r['path'] for r in selected}
    require(oracle.keys() | delta.keys() <= paths, 'lost historical path')
    require({p for p in present if p.startswith((GLSL, SLANG, LIB, GENERATED))} <= paths,
            'lost current asset or library file')
    require(set(BOUNDARIES) == {r['boundary'] for r in selected}, 'empty queue')
    active = [r for r in selected if r['working'] != 'absent']
    native = [r for r in active if 'native' in r]
    shaders = Counter(r['path'].rsplit('/', 1)[0].split('/app_settings/')[1]
                      for r in active if r['path'].startswith((GLSL, SLANG)))
    indicators = Counter(g for row in active for g in row.get('indicators', []))
    queues = {}
    for key, (stage, replacement, refs, gap) in BOUNDARIES.items():
        primary = [r for r in selected if r['boundary'] == key]
        queues[key] = dict(stage=stage, replacement=replacement, scenarios=refs.split(), open_check=gap,
                           oracle_paths=owners[key], primary_paths=len(primary),
                           secondary_paths=sum(key in r.get('also', []) for r in selected),
                           native_paths=sum('native' in r for r in primary),
                           cache_events=sum(len(r['events']) for r in cohorts if r['boundary'] == key))
    counts = dict(oracle=len(oracle), pinned_owners=len(owners), queues=len(queues),
        oracle_context_outside_library=sum(
        bool(r.get('oracle_context')) and not r['path'].startswith(LIB) for r in selected),
        delta=Counter(r['scope_difference'] for r in delta.values()),
        pinned_union=len(oracle.keys() | delta.keys()), paths=len(selected),
        working=Counter(r['working'] for r in selected), current_library=sum(p.startswith(LIB) for p in present),
        current_assets=sum(shaders.values()), current_indicators=indicators,
        native_tokens=sum(sum(r['native'].values()) for r in native),
        native_outside_library=sum(not r['path'].startswith(LIB) for r in native),
        native_headers=sum(Path(r['path']).suffix.lower() in HEADERS for r in native),
        compat_candidates=sum('compat' in r for r in native), events=len(programs),
        unique_labels=len({p['label'] for p in programs}), cohorts=len(cohorts))
    return dict(schema=1, scope='Review assignment only. Every check remains open.',
                reference=inventory.ORACLE, integration=inventory.TARGET, inputs_sha256_lf=PINS,
                totals=counts, boundaries=queues, program_groups=cohorts,
                asset_directories=shaders, existing_slang=manifest(present), paths=selected)


def encode(ledger):
    # One line per source row keeps drift reviews local to the changed files.
    head = json.dumps({k: v for k, v in ledger.items() if k != 'paths'}, indent=2, sort_keys=True)
    records = ',\n'.join('    ' + json.dumps(r, separators=(',', ':')) for r in ledger['paths'])
    return head[:-2] + ',\n  "paths": [\n' + records + '\n  ]\n}\n'


def selftest():
    groups, calls = scan('''// glWrong()
        const char* s = "glWrong()"; auto a = R"my(glWrong())my";
        glPointToScreen(0); gGL.begin(7); glDrawElements (0); /* glWrong() */
        wglMakeCurrent(x); glColor4ubv(c); glDrawElements(1);''')
    require(calls == {'glDrawElements': 2, 'glColor4ubv': 1, 'wglMakeCurrent': 1}
            and {'native', 'window', 'immediate'} <= groups, 'lexer regression')
    sample = classify('indra/llui/clip.cpp', b'glPushAttrib(x); gGL.begin(y);', {}, {})
    require(sample['boundary'] == 'Overlay' and sample['also'] == ['Device', 'Encoder']
            and sample['compat'] == ['glPushAttrib'], 'cross-boundary bypass')
    require(classify('indra/llrender/retired.h', None, {'scope': 'library', 'first_review_owner': 'Device',
            'indicators': ''}, {})['working'] == 'absent', 'dropped retired file')
    require(status(b'a\r\n', '78981922613b2afb6025042ff6bd878ac1994e85') == 'same', 'working line endings')
    programs = rows('programs.csv')
    for invalid in [programs[:-1] + [programs[0]], programs[:-1] + [dict(programs[-1], label='water')]]:
        try:
            group_programs(invalid)
        except ValueError:
            continue
        raise ValueError('bad cache assignment accepted')
    try:
        classify('indra/newview/unassigned.cpp', b'glDrawArrays(0);', {}, {})
    except ValueError:
        return
    raise ValueError('unassigned native call accepted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true', help='refresh the current working tree ledger')
    mode.add_argument('--check', action='store_true', help='compare to checked evidence (default)')
    mode.add_argument('--test', action='store_true', help='run synthetic contract and failure tests only')
    parser.add_argument('--raw', action='store_true', help='list current call-token sites by file')
    parser.add_argument('--queue', choices=sorted(BOUNDARIES), help='list primary and secondary review paths')
    args = parser.parse_args()
    if args.test:
        selftest()
        print('cutover synthetic checks passed')
        return
    ledger = build()
    encoded = encode(ledger)
    require(json.loads(encoded) == ledger, 'ledger serialization mismatch')
    if args.record:
        OUTPUT.write_text(encoded, encoding='utf-8', newline='\n')
    elif OUTPUT.read_text(encoding='utf-8') != encoded:
        raise SystemExit('cutover.json drift. Review the working paths and re-run --record.')
    if args.raw or args.queue:
        for r in ledger['paths']:
            keys = [r['boundary'], *r.get('also', [])]
            if (args.queue and args.queue not in keys) or (args.raw and 'native' not in r):
                continue
            print(r['path'], '+'.join(keys), ' '.join(r.get('native', {})) if args.raw else r['working'])
    print(json.dumps(ledger['totals'], sort_keys=True))


if __name__ == '__main__':
    main()
