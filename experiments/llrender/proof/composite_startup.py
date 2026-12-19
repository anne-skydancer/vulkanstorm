# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the composite viewer against the motion build. No sign-in or scene recording."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

import observe
import receiver_check
from replay import require
import reuse_check
from room_capture import save
import schedule_capture as capture


EXE = observe.MOTION.with_name('vulkanstorm-composite.exe')
RECEIPT = capture.EVIDENCE.with_name('composite-startup.json')
FRAGMENT = Path('class1/deferred/compositeShadow.frag')
GENERATED = Path(__file__).resolve().parent/'generated'/FRAGMENT.name
MARKERS = {
    'current_pose': observe.CURRENT_POSE,
    'receiver_enabled': b'Whole avatar shadow detail enabled',
    'precision_enabled': b'Local shadow precision enabled',
    'projector_enabled': b'Wide projector pose completion enabled',
    'virtual_enabled': b'Virtual shadow pages enabled, 512 interior',
    'reuse_enabled': b'Avatar shadow reuse enabled, current pose, 1024 triangles per range',
    'motion_enabled': b'Fixed shadow motion validation enabled',
    'composite_ready': b'CompositePointV1 ready',
    'owner_ready': b'CompositeOwnerV1 ready',
}


def layout(exe):
    objects = exe.parents[1]/(observe.VIRTUAL.stem+'.dir')/exe.parent.name
    for name in ('cmake_pch.pch', 'llviewershadermgr.obj', 'pipeline.obj', 'llprojectorshadows.obj'):
        require((objects/name).is_file(), f'missing isolated object {objects/name}')

    def report(*args):
        return subprocess.check_output(args, text=True, encoding='utf-8', errors='replace')

    # A previous build's PDB can have the expected class sizes too.
    pdb = exe.with_suffix('.pdb')
    image = report('llvm-readobj', '--coff-debug-directory', exe)
    symbols = report('llvm-pdbutil', 'dump', '-summary', pdb)
    for field in ('GUID', 'Age'):
        value = re.findall(rf'\b{field}: (\S+)', symbols)
        require(len(value) == 1 and value == re.findall(rf'\bPDB{field}: (\S+)', image),
                f'{field} mismatch between executable and symbols')
    types = report('llvm-pdbutil', 'pretty', '--classes', '--include-types=^LLPipeline$|^LLProjectorShadows$',
                   '--class-definitions=layout', '--class-recurse-depth=1', pdb)
    return dict(receiver_check.layouts(types), objects=len(list(objects.glob('*.obj'))))


def fragment_pin(base_files):
    # capture.motion_build already pins every .glsl and localShadow.vert to their source.
    source = observe.REPO/'indra/newview/app_settings/shaders'
    stage = EXE.parent/'app_settings/shaders'

    def inventory(root):
        return {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}

    names = inventory(source)
    require(len(names) == base_files and FRAGMENT.as_posix() not in names and
            inventory(stage) == names | {FRAGMENT.as_posix()}, 'unexpected composite shader inventory')
    content = GENERATED.read_bytes()
    require(content.strip() and content == (stage/FRAGMENT).read_bytes(),
            'empty or stale staged composite fragment shader')
    return dict(composite_fragment_sha256=observe.file_hash(GENERATED), staged_shader_files=base_files+1)


def build():
    motion = capture.motion_build()
    previous = json.loads(RECEIPT.with_name('motion-startup.json').read_bytes())
    capture.check_reuse_receipt(previous, motion)
    require(previous.get('motion_enabled') is True and previous.get('direct_without_upload_probe') is True,
            'motion viewer lacks ordinary startup qualification')
    reuse_check.proofs()
    binary = observe.file_hash(EXE)
    require(binary not in (motion['binary_sha256'], motion['previous_sha256']), 'composite aliases old viewer')
    current = layout(EXE)
    require(current == previous['layout'], f'composite layout differs from motion viewer {current}')
    return dict(motion, previous_sha256=motion['binary_sha256'], binary_sha256=binary, layout=current,
                **fragment_pin(motion['shader_files']))


def check_log(log):
    require(b'--> STATE_LOGIN_WAIT' in log and b'STATE_LOGIN_WAIT -->' not in log,
            'missing login screen or unexpected login')
    require(b'Rigged upload and revision probe' not in log, 'upload probe ran during ordinary launch')
    require(not re.search(rb' ERROR #|OSMessageBox: We are sorry|GL[ _]ERROR|'
                          rb'(?:shader|CompositePointV1).*?(?:fail|error|disabled)|'
                          rb'(?:fail|error).*?(?:shader|CompositePointV1)', log, re.I),
            'viewer, shader or composite error in isolated log')
    for marker in MARKERS.values():
        require(marker in log, f'missing startup marker {marker.decode()}')


def start(scratch, warm):
    # Reuse only this pair's blank profile and cache. No recorder or upload probe environment.
    require(not observe.login_log(scratch), 'stale startup log')
    proc, _ = observe.launch(EXE, scratch)
    try:
        observe.ready(proc, scratch=scratch)
        deadline = time.monotonic() + 120
        while not observe.login_ready(scratch):
            require(time.monotonic() < deadline and proc.poll() is None, 'failed to reach login screen')
            time.sleep(0.5)
        time.sleep(4)
        require(proc.poll() is None and observe.login_ready(scratch), 'viewer left login')
    finally:
        # A splash or a replaced GL window may own the first startup handle.
        # Resolve the current window for this scratch PID at the login screen.
        observe.finish_prelogin(proc, scratch, None)
    stats = observe.metrics(scratch)
    require(proc.returncode == 0 and stats['goodbye'], 'unclean viewer exit')
    check_log(observe.login_log(scratch))
    require(stats['cache_metadata_read'] == warm and stats['cache_files'] > 0 and
            stats['cache_bytes'] > 0 and stats['failed_binary_loads'] == 0, 'unexpected shader cache state')
    row = dict(cache_read=warm, shader_cache_files=stats['cache_files'], failed_binary_loads=0,
               clean_exit=True, recording=False, upload_probe=False, log_errors=0,
               **dict.fromkeys(MARKERS, True))
    print('Warm' if warm else 'Cold', row, flush=True)
    return row


def prelogin(pin):
    observe.TEMP.mkdir(parents=True, exist_ok=True)
    scratch = Path(tempfile.mkdtemp(prefix='composite-login-', dir=observe.TEMP))
    print('Isolated profile', scratch, flush=True)
    cold = start(scratch, False)
    # Prevent a warm launch from satisfying readiness or marker checks with the cold log.
    for path in (scratch/'APPDATA').glob('*/logs/*.log'):
        if path.name.lower() in ('firestorm.log', 'vulkanstorm.log', 'secondlife.log'):
            path.rename(scratch/('cold-'+path.name))
    warm = start(scratch, True)
    require(build() == pin, 'build changed during prelogin')
    return dict(spdx='GPL-3.0-or-later', **pin, starts=[cold, warm],
                scope='Two ordinary isolated starts at login. No world, recorder or upload probe.')


def verify(receipt, pin):
    require(all(receipt.get(k) == v for k, v in pin.items()), 'unqualified composite build or staged assets')
    starts = receipt['starts']
    require([s['cache_read'] for s in starts] == [False, True] and
            all(s['clean_exit'] and not s['recording'] and not s['upload_probe'] and
                s['log_errors'] == s['failed_binary_loads'] == 0 and s['shader_cache_files'] > 0 and
                all(s.get(k) is True for k in MARKERS) for s in starts), 'incomplete composite startup receipt')


def main():
    parser = argparse.ArgumentParser(description=__doc__ + ' Default checks the saved receipt offline.')
    parser.add_argument('--prelogin', action='store_true', help='launch cold and warm in one fresh scratch profile')
    parser.add_argument('--record', action='store_true', help='save a successful --prelogin receipt')
    args = parser.parse_args()
    if args.record and not args.prelogin:
        parser.error('--record requires --prelogin')
    pin = build()
    print(EXE, pin['binary_sha256'], pin['layout'], flush=True)
    receipt = prelogin(pin) if args.prelogin else json.loads(RECEIPT.read_bytes())
    verify(receipt, pin)
    if args.record:
        save(RECEIPT, receipt)
    print('Verified composite startup', flush=True)


if __name__ == '__main__':
    main()
