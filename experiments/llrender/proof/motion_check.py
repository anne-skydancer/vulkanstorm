# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify fixed shadow motion validation against the qualified avatar reuse viewer."""
import json

import observe
import receiver_check
from replay import require
import reuse_check
import schedule_capture as capture


def check(layout=None):
    pin = capture.motion_build()
    saved = json.loads(capture.EVIDENCE.with_name('motion-startup.json').read_bytes())
    if layout is None:
        layout = receiver_check.verify_layout(observe.MOTION)
    capture.check_reuse_receipt(saved,pin)
    require(saved['layout']==layout and saved.get('motion_enabled') is True and
            saved.get('direct_without_upload_probe') is True, 'unqualified fixed shadow motion build')
    reuse_check.proofs()
    print(observe.MOTION, pin['binary_sha256'], flush=True)


if __name__ == '__main__':
    check(receiver_check.startup(observe.MOTION,__doc__))
