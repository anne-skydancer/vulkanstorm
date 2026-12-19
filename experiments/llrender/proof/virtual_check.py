# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the virtual shadow viewer against the qualified wide-projector build."""
import json

import observe
import receiver_check
from replay import require
import schedule_capture as capture


def check(layout=None):
    pin = capture.virtual_build()
    saved = json.loads(capture.EVIDENCE.with_name('virtual-startup.json').read_bytes())
    # This viewer owns a new object set and PDB. Its class sizes can change.
    if layout is None:
        layout = receiver_check.verify_layout(observe.VIRTUAL)
    require(all(saved[k]==v for k,v in pin.items()) and saved['virtual_enabled'] and
            saved['projector_enabled'] and saved['precision_enabled'] and saved['receiver_enabled'] and
            saved['direct_current_pose'] and saved['recorded_current_pose'] and
            saved['layout']==layout and [s['cache_read'] for s in saved['starts']]==[False,True],
            'unqualified virtual shadow build')
    print(observe.VIRTUAL, pin['binary_sha256'], flush=True)


if __name__ == '__main__':
    check(receiver_check.startup(observe.VIRTUAL,__doc__))
