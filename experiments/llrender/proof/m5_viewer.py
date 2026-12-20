# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolated Windows M5 stage, incremental build and signed-out UI smoke test."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
BUILD = REPO/'build-vc180-m1'
SOURCE = BUILD/'newview/RelWithDebInfo'
PRIOR = BUILD/'newview/M5/RelWithDebInfo'
STALL_CONTROL = BUILD/'newview/M5Stalls/RelWithDebInfo/vulkanstorm-m5-stalls.exe'
STAGE = BUILD/'newview/M5Lod/RelWithDebInfo'
RESIDENT = SOURCE/'vulkanstorm-resident.exe'
EXE = STAGE/'vulkanstorm-m5-lod.exe'
TMP = REPO/'.fixture-tmp/m01'
REPORTS = TMP/'m5-lod-reports'
PIN = HERE.parent/'evidence/resident-startup.json'
TARGETS = HERE/'m5.targets'
TEXTURE_SHADERS = tuple(Path('app_settings/shaders/class1/deferred')/(name+'.glsl') for name in (
    'alphaStochasticCurrentF', 'alphaStochasticResolveF', 'cloudsVolTraceF', 'cloudsVolReconF'))
TEXTURE_STAGES = ('M5Texture', 'M5Transparent', 'M5Owned','M5Shared','M5Batches','M5Opaque')


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def digest(path):
    with path.open('rb') as src:
        return hashlib.file_digest(src, 'sha256').hexdigest()


def save(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    print('Evidence:', path, flush=True)


def verify_shaders(root, pin):
    shaders = root/'app_settings/shaders'
    paths = sorted(p.relative_to(shaders) for p in shaders.rglob('*') if p.is_file())
    composite = Path('class1/deferred/compositeShadow.frag')
    require(len(paths) == pin['staged_shader_files'] and composite in paths, 'shader inventory changed')
    paths.remove(composite)
    require(digest(shaders/composite) == pin['composite_fragment_sha256'], 'composite shader changed')
    checksum = hashlib.sha256()
    for path in paths:
        checksum.update(path.as_posix().encode()+b'\0'+bytes.fromhex(digest(shaders/path)))
    require(checksum.hexdigest() == pin['shader_sha256'], f'fixed shader pin mismatch in {root}')


def verify_resident():
    if STALL_CONTROL.exists():
        old = json.loads((PIN.parent/'m5-stalls-viewer.json').read_bytes())
        require(digest(STALL_CONTROL) == old['binary_sha256'], 'previous M5 stall control changed')
    for binary, receipt in [('vulkanstorm-m5.exe', 'm5-viewer.json'),
                            ('vulkanstorm-m5-arena.exe', 'm5-arena.json'),
                            ('vulkanstorm-m5-alpha.exe', 'm5-alpha.json')]:
        if (PRIOR/binary).exists():
            old = json.loads((PIN.parent/receipt).read_bytes())
            require(digest(PRIOR/binary) == old['binary_sha256'], f'{binary} changed')
    pin = json.loads(PIN.read_bytes())
    require(digest(RESIDENT) == pin['binary_sha256'], 'resident executable changed')
    verify_shaders(SOURCE, pin)
    return pin


def runtime_files(base):
    for folder, dirs, names in os.walk(base, onerror=raise_io):
        for entry in dirs+names:
            path = Path(folder)/entry
            info = path.lstat()
            require(not (info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT),
                    f'unexpected link in viewer stage: {path}')
            if stat.S_ISDIR(info.st_mode):
                continue
            if base == STAGE:
                require(info.st_nlink == 1, f'shared output file: {path}')
            if path.parent == base and (path.match('vulkanstorm-*.exe') or
                                         path.suffix.lower() in ('.pdb', '.exp', '.lib', '.ilk')):
                continue
            yield path.relative_to(base)


def raise_io(exc):
    raise exc


def inventory(base):
    sha = hashlib.sha256()
    files = sorted(runtime_files(base))
    for rel in files:
        sha.update(rel.as_posix().encode()+b'\0'+bytes.fromhex(digest(base/rel)))
    return dict(runtime_files=len(files), runtime_sha256=sha.hexdigest())


def texture_paths():
    # runtime_files checks the contents of both trees, including output hard
    # links. Also protect their roots, the receipt and checkout inputs.
    for path in (SOURCE, STAGE, REPORTS/'stage.json', *(REPO/'indra/newview'/p for p in TEXTURE_SHADERS)):
        require(path.resolve() == path and not path.is_symlink(), f'redirected texture stage path: {path}')
    receipt = REPORTS/'stage.json'
    require(not receipt.exists() or receipt.stat().st_nlink == 1, 'shared texture stage receipt')


def texture_runtime(pin, pristine=None):
    """Verify every byte against the resident tree plus four checkout files.

    Only stage() supplies a verified pristine inventory and may write shaders.
    check_stage() independently reconstructs both inventories on every check.
    """
    paths = sorted(runtime_files(STAGE))
    require(paths == sorted(runtime_files(SOURCE)) and set(TEXTURE_SHADERS).issubset(paths),
            'texture runtime inventory changed, check and restage')
    overrides = {}
    for rel in TEXTURE_SHADERS:
        src, dst = REPO/'indra/newview'/rel, STAGE/rel
        data = src.read_bytes()
        if pristine is not None:
            dst.write_bytes(data)
        overrides[rel.as_posix()] = dict(resident_sha256=digest(SOURCE/rel),
                                         checkout_sha256=hashlib.sha256(data).hexdigest())

    original, actual = hashlib.sha256(), hashlib.sha256()
    for rel in paths:
        key = rel.as_posix()
        prefix = key.encode()+b'\0'
        before, after = digest(SOURCE/rel), digest(STAGE/rel)
        expected = overrides[key]['checkout_sha256'] if key in overrides else before
        require(after == expected, f'texture runtime differs from its source: {rel}')
        original.update(prefix+bytes.fromhex(before))
        actual.update(prefix+bytes.fromhex(after))
    if pristine is not None:
        require(pristine == dict(runtime_files=len(paths), runtime_sha256=original.hexdigest()),
                'resident runtime changed during overlay')
    return dict(runtime_files=len(paths), runtime_sha256=actual.hexdigest(),
                resident_runtime_sha256=original.hexdigest(), resident_shader_sha256=pin['shader_sha256'],
                shader_overrides=overrides)


def check_stage():
    if STAGE.parent.name in TEXTURE_STAGES:
        texture_paths()
        pin = verify_resident()
        stage = json.loads((REPORTS/'stage.json').read_bytes())
        runtime = texture_runtime(pin)
        require(stage == dict(resident_sha256=pin['binary_sha256'], runtime=runtime,
                              shaders=pin['staged_shader_files']), 'texture stage receipt changed, restage')
        return runtime
    pin = verify_resident()
    verify_shaders(STAGE, pin)
    # Staging checks every byte. Keep incremental checks inexpensive by
    # checking both inventories, sizes and any timestamp discrepancies in
    # addition to the complete shader pin and resident executable digest.
    stage = json.loads((REPORTS/'stage.json').read_bytes())
    paths = sorted(runtime_files(SOURCE))
    require(len(paths) == stage['runtime']['runtime_files'] and paths == sorted(runtime_files(STAGE)),
            'runtime inventory changed, check and restage')
    for path in paths:
        src, dst = SOURCE/path, STAGE/path
        left, right = src.stat(), dst.stat()
        require(left.st_size == right.st_size and
                (left.st_mtime_ns == right.st_mtime_ns or digest(src) == digest(dst)),
                f'runtime changed, check and restage: {path}')
    return stage['runtime']


def stage():
    if STAGE.parent.name in TEXTURE_STAGES:
        texture_paths()
    pin = verify_resident()
    for name in ('slplugin.exe', 'llplugin/dullahan_host.exe', 'llplugin/libcef.dll',
                 'llplugin/libvlc.dll', 'llwebrtc.dll', 'featuretable.txt', 'skins', 'fonts', 'character'):
        require((SOURCE/name).exists(), f'missing staged runtime: {name}')
    baseline = inventory(SOURCE)
    STAGE.mkdir(exist_ok=True, parents=True)
    list(runtime_files(STAGE))  # Refuse aliases before writing through an existing tree.
    status = subprocess.run(['robocopy.exe', SOURCE, STAGE, '/E', '/XJ', '/MT:8', '/R:1', '/W:1',
                             '/NFL', '/NDL', '/NJH', '/NJS', '/NP', '/XF', 'vulkanstorm-*.exe', '*.pdb'],
                            cwd=REPO).returncode
    require(0 <= status < 8, f'robocopy failed ({status})')
    verify_resident()
    verify_shaders(STAGE, pin)
    require(baseline == inventory(STAGE) == inventory(SOURCE), 'stage copy did not match resident runtime')
    runtime = texture_runtime(pin, baseline) if STAGE.parent.name in TEXTURE_STAGES else baseline
    save(REPORTS/'stage.json', dict(resident_sha256=pin['binary_sha256'], runtime=runtime,
                                    shaders=pin['staged_shader_files']))
    print('Staged', runtime, flush=True)


def measure_inputs():
    files = [HERE/'alpha_measure_test.cpp', HERE/'alpha_measure.py',
             HERE.parent/'shaders/alpha_measure.slang', HERE/'generated/alpha_measure.inl',
             HERE.parent/'gl46/alpha_measure.h', HERE.parent/'gl46/api.h', HERE.parent/'gl46/device.h',
             REPO/'indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCurrentF.glsl']
    return {path.name: digest(path) for path in files}


def contracts():
    import deferred_test
    os.environ.setdefault('RENDER_GL_INCLUDE', str(BUILD/'packages/include'))
    deferred_test.toolchain()
    subprocess.run([sys.executable, '-B', HERE/'window_geometry.py'], check=True, cwd=REPO)
    subprocess.run([sys.executable, '-B', HERE/'alpha_measure.py'], check=True, cwd=REPO)
    pinned = measure_inputs()
    with tempfile.TemporaryDirectory(dir=TMP, prefix='m5-contracts-') as name:
        run = subprocess.run([HERE/'m5_contracts.cmd'], cwd=name, stdout=subprocess.PIPE,
                             text=True, errors='replace')
        print(run.stdout, end='')
        run.check_returncode()
    matches = re.findall(r'^(\d+)x(\d+) differing pixels current=0 aux=0 mask=0$', run.stdout, re.M)
    sizes = [[int(w), int(h)] for w, h in matches]
    require(len(sizes) == 10 and sizes[::2] == sizes[1::2] and
            len(set(matches)) == 5 and pinned == measure_inputs(), 'incomplete differential or input drift')
    save(REPORTS/'contracts.json', dict(inputs_sha256=pinned, sizes=sizes[::2], states_per_size=2,
         pixel_comparisons=sum(w*h for w, h in sizes), differing_pixels=dict(current=0, aux=0, mask=0)))


def build():
    check_stage()
    cache = (BUILD/'CMakeCache.txt').read_text(encoding='utf-8').splitlines()
    for line in ('USE_TRACY:BOOL=ON', 'USE_TRACY_GPU:BOOL=ON', 'USE_TRACY_ON_DEMAND:BOOL=ON',
                 'PACKAGE:BOOL=OFF', 'CMAKE_GENERATOR_PLATFORM:INTERNAL=x64'):
        require(line in cache, f'configured M1 build missing {line}')
    try:
        # All M5 stages share the window implementation and disable automatic
        # project references to keep the accepted staged runtime isolated.
        for target in ('llmath', 'llprimitive', 'llrender', 'llwindow', 'llappearance', 'vulkanstorm-bin'):
            cmd = ['cmake', '--build', BUILD, '--config', 'RelWithDebInfo', '--target', target,
                   '--parallel', '1', '--', '/nodeReuse:false', '/p:BuildProjectReferences=false']
            if target == 'vulkanstorm-bin':
                cmd.append(f'/p:ForceImportBeforeCppTargets={TARGETS}')
            subprocess.run(cmd, check=True, cwd=REPO)
    finally:
        check_stage()
    require(EXE.is_file() and EXE.with_suffix('.pdb').is_file(), 'missing isolated executable or symbols')
    binary = digest(EXE)
    require(binary != digest(RESIDENT), 'candidate identical to resident')
    save(REPORTS/'build.json', dict(binary_sha256=binary, targets_sha256=digest(TARGETS)))
    print('Candidate:', EXE, binary)


def device_events(log, receipt):
    markers = (b'M5 device ready', b'M5 surface ', b'M5 presented ', b'M5 device closed ')
    receipt['events'] = {}
    for marker in markers:
        lines = [line[line.index(marker):].decode('utf-8', 'replace')
                 for line in log.splitlines() if marker in line]
        receipt['events'][marker.decode().strip()] = dict(count=len(lines), examples=lines[:3]+lines[3:][-1:])
        require(lines, f'missing {marker.decode()} marker')
    require(b'M5 device failure' not in log and
            log.index(markers[0]) < log.index(markers[1]) < log.index(markers[2]) < log.rindex(markers[3]),
            'unexpected M5 device lifetime')
    surfaces = [tuple(map(int, row)) for row in re.findall(rb'M5 surface (\d+)x(\d+) generation=(\d+)', log)]
    receipt['surface_generations'] = surfaces
    require([g for _, _, g in surfaces] == list(range(1, len(surfaces)+1)),
            'non-sequential M5 surface generations')
    sizes = iter((w, h) for w, h, _ in surfaces)
    for row in receipt['frames']:
        require(row['requested'] in sizes, 'M5 surface did not follow client resize')
    counters = dict((k.decode(), int(v)) for k, v in
                    re.findall(rb'(\w+)=(\d+)', log[log.rindex(markers[3]):].splitlines()[0]))
    receipt['counters'] = counters
    summaries = [line for line in log.splitlines() if b'M5 stalls frames=' in line]
    require(summaries, 'missing M5 stall recorder')
    receipt['stalls'] = {k.decode(): int(v) for k, v in re.findall(rb'(\w+)=(\d+)', summaries[-1])}
    require(receipt['stalls']['frames'] >= 3 and
            receipt['stalls']['severe'] <= receipt['stalls']['triggers'] <= receipt['stalls']['slow'],
            'invalid M5 stall summary')
    require(counters.get('frames', 0) >= 3 and counters.get('surfaces') == len(surfaces),
            'M5 shutdown counter mismatch')


def shadow_modes():
    """Re-use the resident viewer's shader and page tests on isolated M5 starts."""
    import proxy_startup
    import resident_startup

    def identify():
        check_stage()
        return dict(binary_sha256=digest(EXE), resident_sha256=digest(RESIDENT))

    pin = identify()
    require(pin['binary_sha256'] == json.loads((REPORTS/'build.json').read_bytes())['binary_sha256'],
            'candidate has changed since build')
    events = []

    def inspect(log, legacy):
        resident_startup.check(log, legacy)
        counters = dict(frames=[])
        device_events(log, counters)
        events.append(counters['counters'])

    # A busy GPU can cause the startup benchmark to select Legacy. Use
    # the resident probe's isolated method/detail pair for both M5 runs.
    result = proxy_startup.prelogin(pin, exe=EXE, check=inspect, identify=identify,
                                    configure=resident_startup.configure)
    result['fixture'] = dict(RenderShadowMethod=2, RenderShadowDetail=2, legacy_control=0)
    proxy_startup.verify(result, pin)
    result['device'] = events
    save(REPORTS/'modes.json', result)


def smoke(resident=False, settle=3):
    import observe
    require(check_stage(), 'incomplete viewer stage')
    exe = RESIDENT if resident else EXE
    expected = (dict(binary_sha256=verify_resident()['binary_sha256']) if resident else
                json.loads((REPORTS/'build.json').read_bytes()))
    require(digest(exe) == expected['binary_sha256'] and
            (resident or digest(TARGETS) == expected['targets_sha256']), 'build receipt mismatch')
    scratch = Path(tempfile.mkdtemp(prefix='m5-login-', dir=TMP))
    require(scratch.resolve().parent == TMP and not any(scratch.iterdir()), 'expected empty isolated profile')
    print('Isolated profile:', scratch, flush=True)
    receipt = dict(**expected, scratch=scratch.name, passed=False, frames=[], settle_seconds=settle,
                   pixel_evidence='unproven', scope='Signed-out startup, client resize and shutdown only')
    suffix = '' if settle == 3 else '-settled'
    path = REPORTS/(('resident' if resident else 'smoke')+suffix+'.json')
    save(path, receipt)
    proc = hwnd = None
    try:
        # observe.launch owns the blank APPDATA and LOCALAPPDATA, removes
        # recording flags, disables AutoLogin and selects about:blank.
        proc, args = observe.launch(exe, scratch)
        receipt.update(pid=proc.pid, args=args)
        try:
            hwnd = observe.ready(proc, scratch=scratch)
            deadline = time.monotonic()+120
            while not observe.login_ready(scratch):
                require(proc.poll() is None and time.monotonic() < deadline, 'failed to reach login')
                time.sleep(.5)
            time.sleep(4)
            hwnd = observe.ready(proc, scratch=scratch)
            for index, size in enumerate(((1280, 800), (1024, 768), (1280, 800))):
                require(observe.login_ready(scratch), 'left login before resize')
                for _ in range(2):
                    observe.client.resize(proc.pid, hwnd, *size)
                    time.sleep(settle)
                    actual = observe.client.extent(proc.pid, hwnd)
                    if actual == size:
                        break
                row = dict(requested=size, client=actual)
                receipt['frames'].append(row)
                require(actual == size and observe.login_ready(scratch), 'client resize failed')
                # Only capture the window belonging to this child. A
                # compositor timeout is distinct from a login/resize error.
                try:
                    image = observe.client.read(proc.pid, hwnd)
                except (OSError, RuntimeError, subprocess.SubprocessError) as error:
                    row['capture_error'] = str(error)
                else:
                    require(image.size == size, 'captured window extent mismatch')
                    row['file'] = f'client-{index}.png'
                    image.save(scratch/row['file'])
                    row['rgb_sha256'] = hashlib.sha256(image.tobytes()).hexdigest()
                require(proc.poll() is None and observe.login_ready(scratch), 'left login during capture')
                print('Signed-out frame:', row, flush=True)
        finally:
            observe.finish_prelogin(proc, scratch, hwnd)
        stats = observe.metrics(scratch)
        receipt.update(exit_code=proc.returncode, **stats)
        log = observe.login_log(scratch)
        require(proc.returncode == 0 and stats['goodbye'], 'unclean viewer shutdown')
        require(observe.login_ready(scratch) and b'STATE_LOGIN_WAIT -->' not in log,
                'unexpected login transition')
        require(not re.search(rb' ERROR #|GL[ _]ERROR|(?:shader.*fail|fail.*shader)', log, re.I)
                and not stats['failed_binary_loads'], 'viewer, shader or GL error in isolated log')
        if resident:
            require(b'M5 device' not in log, 'M5 active in resident control')
        else:
            device_events(log, receipt)
        if all('rgb_sha256' in row for row in receipt['frames']):
            receipt['pixel_evidence'] = 'captured'
        require(digest(exe) == expected['binary_sha256'], 'viewer changed during smoke test')
        check_stage()
        receipt['passed'] = True
    except Exception as error:
        receipt['error'] = str(error)
        raise
    finally:
        save(path, receipt)
    print('PASS signed-out login, resize and shutdown. Client pixels:', receipt['pixel_evidence'])


def compare_frames(candidate, control, control_exe=None):
    """Keep the raw result. Also isolate the embedded page and blinking caret
    in the two fixed client extents of the default 100% scale test skin."""
    import numpy as np
    from PIL import Image
    require(candidate['passed'] and candidate['binary_sha256'] == digest(EXE) and
            control['passed'] and control['binary_sha256'] == digest(control_exe or RESIDENT), 'viewer drift')
    rows = []
    for a, b in zip(candidate['frames'], control['frames'], strict=True):
        require(a['requested'] == b['requested'], 'window sizes differ')
        def image(report, frame):
            folder = (TMP/report['scratch']).resolve(strict=True)
            require(folder.parent == TMP and folder.name.startswith('m5-login-'), 'unexpected profile')
            path = folder/frame['file']
            require(path.resolve(strict=True).parent == folder, 'unexpected client capture')
            with Image.open(path) as im:
                require(hashlib.sha256(im.tobytes()).hexdigest() == frame['rgb_sha256'], 'image drift')
                return np.asarray(im, dtype=np.int16)
        current, reference = image(candidate, a), image(control, b)
        delta = np.abs(current-reference)
        y, x = np.where(np.any(delta != 0, axis=2))
        bounds = [int(x.min()), int(y.min()), int(x.max()), int(y.max())] if x.size else []
        width, height = a['requested']
        left = width//2 - 186
        panel = np.s_[18:height-1, left:left+689]
        caret = np.s_[150:175, left-271:left-269]
        native = np.amax(delta, axis=2)
        native[panel] = 0
        native[caret] = 0
        rows.append(dict(size=a['requested'], pixels=int(delta.size//3), changed=int(x.size),
                         page_max=[int(im[panel].max()) for im in (current,reference)],
                         page_changed=int(np.any(delta[panel] > 0, axis=2).sum()),
                         caret_changed=int(np.any(delta[caret] > 0, axis=2).sum()),
                         remaining_changed=int(np.count_nonzero(native)), remaining_max=int(native.max()),
                         over_one=int(np.any(delta > 1, axis=2).sum()),
                         bounds=bounds, max_delta=int(delta.max())))
    return rows


def compare_login(settled):
    suffix = '-settled' if settled else ''
    if settled:
        smoke(settle=8)
    candidate = json.loads((REPORTS/('smoke'+suffix+'.json')).read_bytes())
    require(candidate['passed'] and candidate['binary_sha256'] == digest(EXE), 'run --smoke first')
    smoke(resident=True, settle=8 if settled else 3)
    control = json.loads((REPORTS/('resident'+suffix+'.json')).read_bytes())
    rows = compare_frames(candidate, control)
    save(REPORTS/('comparison'+suffix+'.json'), dict(candidate=candidate['binary_sha256'],
                                                     resident=control['binary_sha256'], frames=rows))
    print(rows)


def report():
    """Only anonymous counters, source hashes and whole-frame comparisons leave scratch."""
    def load(key):
        return json.loads((REPORTS/(key+'.json')).read_bytes())

    checks = load('modes')
    require(checks['binary_sha256'] == digest(EXE) and checks['resident_sha256'] == digest(RESIDENT),
            'mode checks are for another build')
    checks['runtime'] = check_stage()
    checks['controlled_pause'] = load('burst')
    require(checks['controlled_pause']['passed'] and
            checks['controlled_pause']['binary_sha256'] == checks['binary_sha256'],
            'run the isolated signed-out stall check for this binary')
    checks['offline_measure'] = load('contracts')
    require(checks['offline_measure']['inputs_sha256'] == measure_inputs(), 'rerun changed contracts')
    checks['shader_files'] = verify_resident()['staged_shader_files']
    checks['scope'] = 'Windows RelWithDebInfo with Tracy. Signed-out only. No live world or FPS result.'
    checks['page_max_order'] = ['candidate', 'resident']
    checks['resize'] = []
    for suffix in ('', '-settled'):
        current = load('smoke'+suffix)
        baseline = load('resident'+suffix)
        require(current['targets_sha256'] == digest(TARGETS), 'build rules changed')
        counters = current['counters']
        require(counters['retired'] == 2*counters['surfaces']+2 and
                not counters['worlds'] and not counters['measured'],
                'unexpected surface retirement or live scene')
        checks['resize'].append(dict(seconds=current.get('settle_seconds', 3), counters=counters, stalls=current['stalls'],
            surfaces=current['surface_generations'], frames=compare_frames(current, baseline)))
    save(HERE.parent/'evidence/m5-lod-viewer.json', checks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--stage', action='store_true')
    modes.add_argument('--contracts', action='store_true')
    modes.add_argument('--shadow-modes', action='store_true')
    modes.add_argument('--compare-login', action='store_true')
    modes.add_argument('--compare-settled', action='store_true')
    modes.add_argument('--record', action='store_true')
    modes.add_argument('--build', action='store_true')
    modes.add_argument('--smoke', action='store_true')
    args = parser.parse_args()
    require(os.name == 'nt', 'M5 viewer requires Windows')
    for folder in (SOURCE, STAGE.parent, STAGE, TMP, REPORTS):
        require(folder.resolve() == folder, f'unsafe redirected folder: {folder}')
    REPORTS.mkdir(exist_ok=True, parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(TMP)
    if args.stage:
        stage()
    elif args.contracts:
        contracts()
    elif args.shadow_modes:
        shadow_modes()
    elif args.compare_login or args.compare_settled:
        compare_login(args.compare_settled)
    elif args.record:
        report()
    elif args.build:
        build()
    else:
        smoke()


if __name__ == '__main__':
    main()
