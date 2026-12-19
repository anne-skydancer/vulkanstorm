# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the wide-projector viewer against the qualified precision build."""
import json

import observe
from replay import require
import receiver_check
import schedule_capture as capture


def check():
    pin = capture.projector_build()
    saved = json.loads(capture.EVIDENCE.with_name('projector-startup.json').read_bytes())
    prior = json.loads(capture.EVIDENCE.with_name('phantom-startup.json').read_bytes())
    require(all(saved[k]==v for k,v in pin.items()) and saved['projector_enabled'] and
            saved['precision_enabled'] and saved['receiver_enabled'] and
            saved['direct_current_pose'] and saved['recorded_current_pose'] and
            saved['layout']==prior['layout'] and [s['cache_read'] for s in saved['starts']]==[False,True],
            'unqualified wide projector build')
    print(observe.PROJECTOR, pin['binary_sha256'], flush=True)


if __name__ == '__main__':
    receiver_check.startup(observe.PROJECTOR,__doc__)
    check()
