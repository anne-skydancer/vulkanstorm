# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the direct demand viewer, its previous executable and all protected assets."""
import json
import composite_startup as startup
from replay import require


def main():
    baseline = startup.build()
    startup.verify(json.loads(startup.RECEIPT.read_bytes()), baseline)
    startup.EXE = startup.EXE.with_name('vulkanstorm-demand.exe')
    startup.RECEIPT = startup.RECEIPT.with_name('demand-startup.json')
    startup.MARKERS = dict(startup.MARKERS, demand=b'Shadow demand enabled, guarded current pose')
    original = startup.build

    def build():
        pin = original()
        require(pin['binary_sha256'] != baseline['binary_sha256'], 'demand viewer aliases composite')
        for field in ('shader_sha256', 'composite_fragment_sha256', 'layout'):
            require(pin[field] == baseline[field], f'changed {field}')
        return dict(pin, previous_sha256=baseline['binary_sha256'])

    startup.build = build
    startup.main()


if __name__ == '__main__':
    main()
