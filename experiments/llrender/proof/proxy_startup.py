# SPDX-License-Identifier: GPL-3.0-or-later
"""Qualify the isolated proxy build at login, including a separate Legacy control."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

import composite_startup as startup
import observe
from replay import require
from room_capture import save


EXE = startup.EXE.with_name('vulkanstorm-proxy.exe')
DEMAND = EXE.with_name('vulkanstorm-demand.exe')
RECEIPT = startup.RECEIPT.with_name('proxy-startup.json')
HERE = Path(__file__).resolve().parent
MARKERS = {k: v for k, v in startup.MARKERS.items()
           if k not in ('composite_ready', 'owner_ready', 'reuse_enabled')}
MARKERS.update(proxy_ready=b'ProxyCasterV1 ready 512x512 samples=8 reads=4',
               point_ready=b'ProxyReceiverV1 ready Deferred Light Shader',
               spot_ready=b'ProxyReceiverV1 ready Deferred SpotLight Shader',
               multispot_ready=b'ProxyReceiverV1 ready Deferred MultiSpotLight Shader')
BYPASS = b'ProxyCasterV1 bypass Legacy'


def previous():
    base = startup.build()
    startup.verify(json.loads(startup.RECEIPT.read_bytes()), base)
    pin = dict(base, previous_sha256=base['binary_sha256'], binary_sha256=observe.file_hash(DEMAND))
    saved = json.loads(RECEIPT.with_name('demand-startup.json').read_bytes())
    startup.verify(saved, pin)
    require(pin['binary_sha256'] != pin['previous_sha256'] and
            all(r.get('demand') is True for r in saved['starts']),
            'invalid demand baseline or startup qualification')
    return pin


def build():
    pin = previous()
    digest = observe.file_hash(EXE)
    require(digest not in (pin['binary_sha256'], pin['previous_sha256']), 'proxy aliases an older build')
    require(startup.layout(EXE) == pin['layout'], 'proxy layout differs from demand')
    return dict(pin, previous_sha256=pin['binary_sha256'], binary_sha256=digest,
                embedded_source_sha256=observe.file_hash(HERE/'generated/proxy_caster.inl'),
                slang_sha256=observe.file_hash(HERE/'proxy_caster.slang'))


def check_log(log, legacy):
    require(b'--> STATE_LOGIN_WAIT' in log and b'STATE_LOGIN_WAIT -->' not in log,
            'missing login screen or unexpected login')
    require(b'Rigged upload and revision probe' not in log, 'unexpected upload probe')
    require(not re.search(rb' ERROR #|OSMessageBox: We are sorry|GL[ _]ERROR|'
                          rb'(?:shader|Proxy\w*V1).*?(?:fail|error|disabled)|'
                          rb'(?:fail|error).*?(?:shader|Proxy\w*V1)', log, re.I),
            'viewer, shader or proxy error in isolated log')
    require(b'CompositePointV1 ready' not in log and b'CompositeOwnerV1 ready' not in log,
            'older composite path active in proxy build')
    if legacy:
        require(BYPASS in log and not re.search(rb'Proxy\w+V1\b', log.replace(BYPASS, b'')),
                'missing Legacy bypass or proxy active in Legacy')
        return
    require(BYPASS not in log, 'ordinary start selected Legacy')
    for marker in MARKERS.values():
        require(marker in log, f'missing startup marker {marker.decode()}')


def row(warm, legacy, files):
    require(type(files) is int and files > 0, 'missing shader cache files')
    markers = dict(legacy_bypass=True, proxy_markers=0) if legacy else dict.fromkeys(MARKERS, True)
    return dict(cache_read=warm, shader_cache_files=files, failed_binary_loads=0,
                clean_exit=True, recording=False, upload_probe=False, log_errors=0,
                method='Legacy' if legacy else 'Stochastic', **markers)


def start(scratch, warm=False, *, legacy=False, exe=EXE, check=check_log):
    require(not observe.login_log(scratch), 'stale startup log')
    proc, _ = observe.launch(exe, scratch, legacy=legacy)
    try:
        observe.ready(proc, scratch=scratch)
        deadline = time.monotonic() + 120
        while not observe.login_ready(scratch):
            require(time.monotonic() < deadline and proc.poll() is None, 'failed to reach login')
            time.sleep(.5)
        time.sleep(4)
        require(proc.poll() is None and observe.login_ready(scratch), 'viewer left login')
    finally:
        observe.finish_prelogin(proc, scratch, None)
    stats = observe.metrics(scratch)
    require(proc.returncode == 0 and stats['goodbye'], 'unclean viewer exit')
    check(observe.login_log(scratch), legacy)
    require(stats['cache_metadata_read'] == warm and stats['cache_bytes'] > 0 and
            stats['failed_binary_loads'] == 0, 'unexpected shader cache state')
    result = row(warm, legacy, stats['cache_files'])
    print('Warm' if warm else 'Cold', result, flush=True)
    return result


def prelogin(pin, *, exe=EXE, check=check_log, identify=build, configure=None):
    observe.TEMP.mkdir(parents=True, exist_ok=True)
    scratch = Path(tempfile.mkdtemp(prefix='proxy-login-', dir=observe.TEMP))
    print('Isolated profile', scratch, flush=True)
    if configure is not None:
        configure(scratch)
    cold = start(scratch, exe=exe, check=check)
    for path in (scratch/'APPDATA').glob('*/logs/*.log'):
        if path.name.lower() in ('firestorm.log', 'vulkanstorm.log', 'secondlife.log'):
            path.rename(scratch/('cold-'+path.name))
    warm = start(scratch, True, exe=exe, check=check)

    # A new GPU identity makes LLViewerWindow reapply feature defaults after
    # --set. Seed only the settings file produced by our own signed-out pair.
    # The control has its own empty cache, logs, APPDATA and LOCALAPPDATA.
    control = Path(tempfile.mkdtemp(prefix='proxy-legacy-', dir=observe.TEMP))
    print('Isolated Legacy profile', control, flush=True)
    settings, = (scratch/'APPDATA').glob('*/user_settings/settings.xml')
    target = control/settings.relative_to(scratch)
    target.parent.mkdir(parents=True)
    shutil.copyfile(settings, target)
    legacy = start(control, legacy=True, exe=exe, check=check)
    require(identify() == pin, 'build changed during prelogin')
    return dict(spdx='GPL-3.0-or-later', **pin, starts=[cold, warm], legacy=legacy,
                scope='Two ordinary isolated starts and one separate Legacy control at login. No world or recording.')


def verify(receipt, pin):
    require(all(receipt.get(k) == v for k, v in pin.items()), 'unqualified proxy build or staged assets')
    cold, warm = receipt['starts']
    for actual, cached, legacy in ((cold, False, False), (warm, True, False), (receipt['legacy'], False, True)):
        require(actual == row(cached, legacy, actual['shader_cache_files']), 'incomplete startup receipt')


def main():
    parser = argparse.ArgumentParser(description=__doc__ + ' Default checks the saved receipt offline.')
    parser.add_argument('--prelogin', action='store_true', help='launch cold, warm and separate Legacy checks')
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
    print('Verified proxy and Legacy startup', flush=True)


if __name__ == '__main__':
    main()
