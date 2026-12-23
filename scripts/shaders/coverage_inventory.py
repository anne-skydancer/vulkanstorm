# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit checked-in viewer shader sources. No compiler, GL context or Git required."""
import argparse
from collections import Counter
import csv
import os
from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[2]
LEDGER = Path(__file__).with_suffix('.csv')
VIEW = 'indra/newview/'
GLSL = VIEW + 'app_settings/shaders/'
SLANG = VIEW + 'slang/'
MANAGER = VIEW + 'llviewershadermgr.cpp'
LOADER = 'indra/llrender/llshadermgr.cpp'
TABLES = (VIEW + 'llslangscreen.inl', VIEW + 'llslanggbuffer.inl')
PROGRAM = 'indra/llrender/llglslshader.cpp'
SELECTION = 'indra/llrender/llslangroutes.inl'
REGISTRATION = (MANAGER, LOADER, 'indra/llrender/llshadermgr.h', VIEW + 'llstochasticmotion.cpp',
                VIEW + 'llslangcluster.cpp', *TABLES, SELECTION)

# A route is evidence of a role in source, never evidence of a draw in a given frame.
# A literal shader registration alone cannot distinguish the class the loader chooses.
ROUTES = {
    'class-search': ('registered', LOADER, 'LLShaderMgr::loadShaderFile'),
    'screen': ('active', MANAGER, 'loadScreenShader('),
    'screen-original': ('fallback-only', MANAGER, 'program.fallback'),
    'surface': ('active', MANAGER, 'loadSurface('),
    'world-pbr': ('active', MANAGER, 'loadWorldVertex('),
    'surface-original': ('fallback-only', MANAGER, 'loadSurface('),
    'stub': ('class-stub', LOADER, 'LLShaderMgr::loadShaderFile'),
    'pbr-hud': ('active', MANAGER, 'gHUDPBROpaqueProgram.mShaderFiles'),
    'blend': ('active', MANAGER, 'gDeferredMaterialProgram[i].createShader()'),
    'fixed-caster': ('active', MANAGER, 'loadLampCasters('),
    'tint': ('active', MANAGER, 'loadTintCasters('),
    'light': ('active', MANAGER, 'loadDirect'),
    'scalar-lamp': ('fallback-only', MANAGER, 'sLampShadersReady = loadDirect(true)'),
    'standard-point': ('fallback-only', MANAGER, 'sLampShadersReady || loadDirect(false)'),
    'receiver': ('active', LOADER, 'PACKET_LAMP_UTIL'),
    'posed': ('active', VIEW + 'llproxypass.h', 'bool init()'),
    'cluster': ('active', VIEW + 'llslangcluster.cpp', 'LLClusteredLighting::init()'),
    'measure': ('active', VIEW + 'llalphameasure.cpp', 'bool link('),
    'measure-original': ('fallback-only', VIEW + 'pipeline.cpp', '!mAlphaMeasure.draw('),
    'motion': ('active', VIEW + 'llstochasticmotion.cpp', 'struct Opacity'),
    'texture-injection': ('active', LOADER, 'llslang::diffuse['),
    'loader': ('active', LOADER, 'll_assemble_shader_source('),
    'clip-adapter': ('active', LOADER, 'lllampclip::wrap('),
    'clip-injection': ('active', 'indra/llrender/lllampclip.h', 'source::moving : source::fixed'),
    'stage-selection': ('active', LOADER, 'llslang::specialize('),
    'routed-stage': ('active', PROGRAM, 'llslang::find(llslang::stages'),
    'routed-helper': ('active', PROGRAM, 'llslang::selectLibrary('),
    'routed-original': ('fallback-only', PROGRAM, 'linkProgramVariant(false)'),
    'routed-library': ('preloaded', MANAGER, 'loadCompanion('),
    'routed-cpu': ('cpu-and-fallback', VIEW + 'pipeline.cpp', 'CASF.glsl'),
    'routed-unused': ('offline', SELECTION, 'avatar/eyeballV.glsl'),
    'geometry-proof': ('offline', 'scripts/perf/slang_world.py', 'worldVertex'),
    'atmosphere-test': ('offline', 'scripts/light/gen_atmosphere_scatter_vectors.py', 'shader_text('),
    'fade-test': ('offline', 'scripts/perf/test_spot_shadow_fade.py', 'shadowUtil_before_spot_fade.glsl'),
    'projector-test': ('offline', 'scripts/shadows/projector_pool_g1.py', 'projector_pool_g1_reference.glsl'),
    'disabled-error': ('disabled', LOADER, '#if 0  // WIP'),
    'no-registration': ('unresolved', '', ''),
    'shader-input': ('build-input', 'scripts/shaders/build.py', 'check_registry('),
    'reference': ('reference', '', ''),
}

GENERATED = {'slang-output', 'slang-linked', 'mixed-bridge', 'glsl-output'}
ORIGINS = GENERATED | {'slang', 'glsl', 'injected-glsl', 'adapter'}
ADAPTERS = {
    'loader': LOADER,
    'clip-adapter': 'indra/llrender/lllampclip.h',
    'stage-selection': 'indra/llrender/llslangroutes.h',
}
SHADERS = {'.slang', '.glsl', '.vert', '.frag', '.geom', '.tesc', '.tese', '.comp', '.hlsl', '.spv'}
CPP = {'.cpp', '.c', '.cc', '.cxx', '.h', '.hpp', '.hh', '.hxx', '.inc', '.inl', '.mm', '.m'}

# Find literal shader text, including raw C++ strings. Discard comments before
# accepting a marker. A named full translation unit gets its own asset key.
LITERALS = re.compile(rb'//[^\n]*|/\*.*?\*/|R"([^\s()\\]{0,16})\((.*?)\)\1"|"((?:[^"\\\n]|\\.)*)"', re.S)
SIGNATURE = re.compile(rb'#\s*version\s+\d+|\bvoid\s+main\s*\(|\bgl_(?:Position|FragCoord|FragDepth|FragColor|GlobalInvocationID)\b|'
                       rb'\blayout\s*\(\s*(?:binding|std\d+|location|local_size_x)|\buniform\s+(?:[iu]?vec|mat|sampler)\w+\s+\w+')
NAME = re.compile(rb'(\w+)\s*(?:\[\s*\])?\s*=\s*$')


def embedded(path, text):
    """Keep injected fragments together by adapter, separate named programs."""
    assets = set()
    if not any(marker in text for marker in (b'version', b'main', b'gl_', b'layout', b'uniform')):
        return assets
    if not SIGNATURE.search(text):
        return assets
    for token in LITERALS.finditer(text):
        body = token[2] or token[3]
        if not body or not SIGNATURE.search(body):
            continue
        name = NAME.search(text[max(0, token.start() - 150):token.start()])
        if name and re.search(rb'\bvoid\s+main\s*\([^)]*\)\s*\{', body):
            assets.add(path + '#' + name[1].decode('ascii'))
        else:
            assets.add(path)
    return assets


def discover(root):
    assets = set()
    for base in ('indra', 'scripts'):
        for folder, _, names in os.walk(root / base):
            directory = Path(folder)
            rel = directory.relative_to(root).as_posix() + '/'
            for name in names:
                suffix = os.path.splitext(name)[1].lower()
                if suffix in SHADERS or rel.startswith((GLSL, SLANG)):
                    assets.add(rel + name)
                elif base == 'indra' and suffix in CPP:
                    assets.update(embedded(rel + name, (directory / name).read_bytes()))
    return assets


def read_ledger(path):
    rows = {}
    with path.open(encoding='utf-8', newline='') as stream:
        reader = csv.reader(line for line in stream if not line.startswith('#'))
        if next(reader, None) != ['asset', 'origin', 'route', 'input']:
            raise ValueError('invalid shader inventory header')
        for asset, origin, route, source in reader:
            if asset in rows:
                raise ValueError(f'duplicate shader asset: {asset}')
            if origin not in ORIGINS or route not in ROUTES:
                raise ValueError(f'unknown origin or route: {asset}: {origin}, {route}')
            rows[asset] = (origin, route, source)
    return rows


def registrations(root):
    refs = {}
    for path in REGISTRATION:
        code = (root / path).read_bytes()
        for token in LITERALS.finditer(code):
            name = token[3]
            if name and name.endswith(b'.glsl'):
                line = code.count(b'\n', 0, token.start()) + 1
                refs.setdefault(name.decode('utf-8'), []).append(f'{path}:{line}')
    return refs


def logical_name(asset):
    return re.sub(r'^class\d+/', '', asset.removeprefix(GLSL))


def audit(root, assets, rows, registered):
    errors = [f'unclassified: {a}' for a in sorted(assets - rows.keys())]
    errors += [f'missing: {a}' for a in sorted(rows.keys() - assets)]
    files = {}

    def text(path):
        if path not in files:
            files[path] = (root / path).read_text(encoding='utf-8')
        return files[path]

    for asset in sorted(assets & rows.keys()):
        origin, route, source = rows[asset]
        status, owner, anchor = ROUTES[route]
        path, _, name = asset.partition('#')
        unit = text(path)
        if origin in ('mixed-bridge', 'glsl-output', 'injected-glsl'):
            errors.append(f'non-Slang producer: {asset}: {origin}')
        if status in ('registered', 'unresolved', 'class-stub'):
            errors.append(f'unmigrated shader route: {asset}: {route}')
        if status == 'active' and origin not in ('slang-output', 'slang-linked'):
            if origin != 'adapter' or ADAPTERS.get(route) != asset:
                errors.append(f'active shader requires Slang: {asset}')
        if owner and anchor not in text(owner):
            errors.append(f'missing evidence: {asset}: {owner} {anchor}')
        if path.endswith('.slang') != (origin == 'slang'):
            errors.append(f'wrong language: {asset}')
        if origin == 'slang-output' and ('#version 460' not in unit or 'void main(' not in unit):
            errors.append(f'expected complete GLSL 460 output: {asset}')
        if origin == 'slang-linked' and '#version 460' in unit and 'void main(' in unit:
            errors.append(f'expected linked object or preamble-dependent stage: {asset}')
        if route == 'stub' and 'debug stub' not in unit:
            errors.append(f'check replacement for stub: {asset}')
        generated = bool(re.search(r'^// Generated by scripts/', unit[:512], re.M))
        if generated != (origin in GENERATED):
            errors.append(f'generated notice disagrees with origin: {asset}')
        if origin in GENERATED:
            ext = '.glsl' if origin == 'glsl-output' else '.slang'
            if source == asset or not source.endswith(ext) or source not in assets:
                errors.append(f'wrong or missing primary input: {asset}: {source}')
        elif source:
            errors.append(f'unexpected generated input: {asset}')
        if name and (not owner or not re.search(r'\b' + re.escape(name) + r'\b', text(owner))):
            errors.append(f'unreferenced embedded shader: {asset}')
        if not path.startswith(GLSL):
            continue
        logical = logical_name(path)
        refs = len(registered.get(logical, ()))
        if route == 'screen-original':
            base = logical.removesuffix('.glsl')[:-1]  # loadScreenShader appends V.glsl or F.glsl.
            if refs or f'"{base}"' not in text(TABLES[0]):
                errors.append(f'check fallback screen use: {asset}')
        elif route in ('routed-stage', 'routed-helper', 'routed-original', 'routed-library',
                       'routed-cpu', 'routed-unused'):
            if not any(r.startswith(SELECTION + ':') for r in registered.get(logical, ())):
                errors.append(f'missing shader selection: {asset}')
            if route == 'routed-unused' and any(not r.startswith(SELECTION + ':')
                                                for r in registered.get(logical, ())):
                errors.append(f'new caller for inactive route: {asset}')
        elif status in ('unresolved', 'offline', 'disabled', 'reference'):
            if refs:
                errors.append(f'new viewer reference: {asset}')
        elif not refs or (status == 'fallback-only' and refs != 1):
            errors.append(f'check viewer references: {asset}: {refs}')
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='check inventory and summarize instead of listing assets')
    args = parser.parse_args()
    try:
        rows = read_ledger(LEDGER)
        registered = registrations(ROOT)
        problems = audit(ROOT, discover(ROOT), rows, registered)
    except (OSError, ValueError, csv.Error) as error:
        problems = [str(error)]
    if problems:
        print(*problems, sep='\n', file=sys.stderr)
        return 1
    if args.check:
        print('Shader inventory OK. Source assets by origin, including named embedded units:')
        for origin, count in sorted(Counter(row[0] for row in rows.values()).items()):
            print(f'{origin:16} {count:4d}')
    else:
        out = csv.writer(sys.stdout, lineterminator='\n')
        out.writerow(('asset', 'origin', 'use', 'route', 'input', 'owner', 'evidence', 'literal_references'))
        for asset, (origin, route, source) in sorted(rows.items()):
            status, owner, anchor = ROUTES[route]
            refs = registered.get(logical_name(asset), ()) if asset.startswith(GLSL) else ()
            out.writerow((asset, origin, status, route, source, owner, anchor, ' '.join(refs)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
