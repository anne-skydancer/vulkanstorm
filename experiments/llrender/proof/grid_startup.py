# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the direct-launch grid viewer and its untouched proxy control."""
import argparse
import json
from hashlib import sha256

import grid_build
import proxy_startup as proxy
from observe import file_hash
from replay import require
from room_capture import save

EXE = proxy.EXE.with_name('vulkanstorm-grid.exe')
RECEIPT = proxy.RECEIPT.with_name('grid-startup.json')


def build():
    control = proxy.build()
    proxy.verify(json.loads(proxy.RECEIPT.read_bytes()),control)
    digest = file_hash(EXE)
    require(control['binary_sha256'] != digest and proxy.startup.layout(EXE) == control['layout'],
            'missing grid build or changed pipeline layout')
    return dict(control,previous_sha256=control['binary_sha256'],binary_sha256=digest,
                grid_source_sha256=sha256(grid_build.splice().encode()).hexdigest(),
                grid_header_sha256=file_hash(grid_build.HEADER))


def check(log,legacy):
    proxy.check_log(log,legacy)
    if legacy:
        require(b'GridPlaneV1' not in log,'private shader active in Legacy')
        return
    version = sha256(grid_build.splice().encode()).hexdigest()[:20].encode()
    for key in ('point_ready','spot_ready','multispot_ready'):
        expected = proxy.MARKERS[key].replace(b'ProxyReceiverV1',b'GridPlaneV1')+b' '+version
        require(expected in log,'missing grid lamp '+key)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prelogin',action='store_true')
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if args.record and not args.prelogin:
        parser.error('--record requires --prelogin')
    pin = build()
    print(EXE,pin['binary_sha256'],flush=True)
    if args.prelogin:
        receipt = proxy.prelogin(pin,exe=EXE,check=check,identify=build)
        receipt.update(grid_programs=3,legacy_grid_programs=0)
    else:
        receipt = json.loads(RECEIPT.read_bytes())
    proxy.verify(receipt,pin)
    require(receipt['grid_programs']==3 and receipt['legacy_grid_programs']==0,'missing grid controls')
    if args.record:
        save(RECEIPT,receipt)
    print('Verified grid, original proxy and Legacy startup')
