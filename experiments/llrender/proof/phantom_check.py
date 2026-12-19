# SPDX-License-Identifier: GPL-3.0-or-later
"""Qualify direct and recorded prelogin starts of the isolated phantom viewer."""
import json

import observe
import receiver_check
from replay import require
import schedule_capture as capture


def check():
    pin = capture.phantom_build()
    saved = json.loads(capture.EVIDENCE.with_name('phantom-startup.json').read_bytes())
    orbit = json.loads(capture.EVIDENCE.with_name('projector-orbit.json').read_bytes())
    prior = json.loads(capture.EVIDENCE.with_name('receiver-startup.json').read_bytes())
    require(pin['local_shadow_sha256']==orbit['vertex_sha256'] and
            pin['filter_sha256']==orbit['filter_sha256'], 'shader differs from the GPU orbit proof')
    require(all(saved[k]==v for k,v in pin.items()) and saved['receiver_enabled'] and
            saved['precision_enabled'] and saved['direct_current_pose'] and saved['recorded_current_pose']
            and saved['layout']==prior['layout'] and [s['cache_read'] for s in saved['starts']]==[False,True],
            'unqualified phantom build')
    print(observe.PHANTOM, pin['binary_sha256'], flush=True)


if __name__ == '__main__':
    receiver_check.startup(observe.PHANTOM,__doc__)
    check()
