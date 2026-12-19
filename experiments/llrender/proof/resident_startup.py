# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the single-backed viewer against the staged grid control on the test machine."""
import argparse
import json
from pathlib import Path
import tempfile
import xml.etree.ElementTree as ET

import grid_startup as grid
from observe import file_hash
from replay import require
from room_capture import save

EXE = grid.EXE.with_name('vulkanstorm-resident.exe')
RECEIPT = grid.RECEIPT.with_name('resident-startup.json')
VIEWER = Path(__file__).resolve().parents[3]/'indra/newview'
CONFIG = dict(grid_programs=3, legacy_grid_programs=0, virtual_slots=976,
              base_bytes=8192**2*24, slab_bytes=2176**2*12, max_slabs=61,
              fixture_settings={'RenderShadowMethod': 'U32', 'RenderShadowDetail': 'S32'})


def build():
    control = grid.build()
    grid.proxy.verify(json.loads(grid.RECEIPT.read_bytes()), control)
    digest = file_hash(EXE)
    require(control['binary_sha256'] != digest and grid.proxy.startup.layout(EXE) == control['layout'],
            'missing resident build or changed pipeline layout')
    sources = {f: file_hash(VIEWER/f) for f in ('llshadowbacking.h', 'llshadowpages.h',
                                                'llprojectorshadows.cpp', 'llviewershadermgr.cpp')}
    return dict(control, previous_sha256=control['binary_sha256'], binary_sha256=digest,
                resident_source_sha256=sources)


def check(log, legacy):
    grid.check(log, legacy)
    if legacy:
        require(b'ResidentPagesV1' not in log, 'resident pages active in Legacy')
        return
    require(b'Virtual shadow pages enabled, 512 interior, atlas 32768, slots 976' in log and
            b'ResidentPagesV1 direct depth+tint base=8192 slab=2176 maxSlabs=61 baseBytes=1610612736' in log,
            'unexpected page layout or direct backing inactive')


def configure(scratch):
    # First launch benchmarks the GPU and can overwrite even --set. Get
    # the hardware identity from our own signed-out process. Never copy a
    # user profile or a cache. Select the same two settings on every run.
    bootstrap = Path(tempfile.mkdtemp(prefix='resident-default-', dir=grid.proxy.observe.TEMP))

    def defaults(log, _):
        require(b'--> STATE_LOGIN_WAIT' in log and b'STATE_LOGIN_WAIT -->' not in log and
                b' ERROR #' not in log, 'invalid bootstrap')
        print('Bootstrap Legacy bypass', grid.proxy.BYPASS in log, flush=True)

    grid.proxy.start(bootstrap, exe=EXE, check=defaults)
    settings, = (bootstrap/'APPDATA').glob('*/user_settings/settings.xml')
    target = scratch/settings.relative_to(bootstrap)
    target.parent.mkdir(parents=True)
    tree = ET.parse(settings)
    root = tree.find('map')
    require(root is not None and len(root) % 2 == 0, 'bad fixture settings')
    for key, kind in CONFIG['fixture_settings'].items():
        for i in range(len(root)-2, -1, -2):
            if root[i].text == key:
                del root[i:i+2]
        ET.SubElement(root, 'key').text = key
        item = ET.SubElement(root, 'map')
        for name, tag, value in [('Type', 'string', kind), ('Value', 'integer', '2'),
                                 ('Persist', 'integer', '1'), ('Comment', 'string', 'Fixture')]:
            ET.SubElement(item, 'key').text = name
            ET.SubElement(item, tag).text = value
    tree.write(target, encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prelogin', action='store_true')
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    if args.record and not args.prelogin:
        parser.error('--record requires --prelogin')
    pin = build()
    print(EXE, pin['binary_sha256'], flush=True)
    if args.prelogin:
        receipt = grid.proxy.prelogin(pin, exe=EXE, check=check, identify=build, configure=configure)
        receipt['scope'] = ('Isolated GPU bootstrap, cold and warm starts with method 2 and detail 2, '
                            'then Legacy in a separate profile. No world or recording.')
        receipt.update(CONFIG)
    else:
        receipt = json.loads(RECEIPT.read_bytes())
    grid.proxy.verify(receipt, pin)
    require(all(receipt.get(k) == v for k, v in CONFIG.items()), 'missing resident controls')
    if args.record:
        save(RECEIPT, receipt)
    print('Verified signed-out resident viewer, grid baseline and Legacy bypass')
