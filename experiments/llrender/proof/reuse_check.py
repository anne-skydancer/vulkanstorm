# SPDX-License-Identifier: GPL-3.0-or-later
"""Check avatar shadow reuse against the qualified virtual shadow viewer."""
import json
import hashlib
from pathlib import Path

import observe
import receiver_check
from replay import require
import schedule_capture as capture


def proofs():
    here = Path(__file__).resolve().parent
    files = {'header_sha256':observe.REPO/'indra/newview/llshadowranges.h',
             'bridge_sha256':here/'reuse_bridge.cpp','python_sha256':here/'reuse_replay.py'}
    digests = {k:hashlib.sha256(p.read_bytes()).hexdigest() for k,p in files.items()}
    def evidence(name):
        return json.loads((here.parent/'evidence'/f'reuse-{name}.json').read_bytes())
    points, spots, skin = map(evidence,('replay','projectors','skin'))
    for data in (points,spots,skin):
        s = data['summary']
        require(all(data.get('sources',data)[k]==v for k,v in digests.items()) and
                data['interior']==512 and data['guard']==16 and len(data['poses'])==6 and
                s['texels']>s['covered']>0 and s['mismatch']==s['discarded_coverage']==0 and
                s['dense_submitted']==s['kept_submitted']+s['dropped_submitted'] and
                0<s['kept_submitted']<s['dense_submitted'],'missing or stale depth replay')
        if data is not skin:
            require(data['block_indices']==3072 and s['warm_hits']>0 and
                    s['warm_fallback']==0 and s['warm_skipped']==s['dropped_submitted'],
                    'unexpected rigged selector accounting')
    require(spots['summary']['off_axis_mismatch']==spots['summary']['off_axis_discarded_coverage']==0 and
            spots['summary']['off_axis_texels']==spots['summary']['texels'] and
            all(skin['summary'][k]==points['summary'][k] for k in ('dense_submitted','kept_submitted','texels')),
            'projector or skinning controls missing')
    print('Verified both light families, off-axis projection and GPU skinning')


def check(layout=None):
    pin = capture.reuse_build()
    saved = json.loads(capture.EVIDENCE.with_name('reuse-startup.json').read_bytes())
    if layout is None:
        layout = receiver_check.verify_layout(observe.REUSE)
        proofs()
    capture.check_reuse_layout(layout)
    require(all(saved[k]==v for k,v in pin.items()) and saved['reuse_enabled'] and saved['upload_checked'] and
            saved['virtual_enabled'] and saved['projector_enabled'] and saved['precision_enabled'] and
            saved['receiver_enabled'] and saved['direct_current_pose'] and saved['recorded_current_pose'] and
            saved['layout']==layout and [s['cache_read'] for s in saved['starts']]==[False,True],
            'unqualified avatar shadow reuse build')
    print(observe.REUSE, pin['binary_sha256'], flush=True)


if __name__ == '__main__':
    check(receiver_check.startup(observe.REUSE,__doc__))
