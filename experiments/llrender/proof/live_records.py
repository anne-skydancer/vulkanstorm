# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the record contracts and evaluate aggregate viewer counters only."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

import m5_viewer as m


def offline():
    m.TMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(m.TMP), TMP=str(m.TMP), TMPDIR=str(m.TMP))
    cc = env.get('CXX') or shutil.which('cl.exe') or 'g++'
    with tempfile.TemporaryDirectory(dir=m.TMP,prefix='records-') as name:
        work = Path(name)
        src = (m.REPO/'indra/newview/llviewertexture.cpp').read_text(encoding='utf-8-sig')
        pos = src.index('void LLViewerFetchedTexture::scheduleCreateTexture()')
        end = src.index('\n}',pos)+2
        (work/'schedule.inc').write_text(src[pos:end],encoding='utf-8')
        for case,debug in [('record_journal',0),('record_look',0),('upload_post',0),('upload_post',1)]:
            exe = work/f'{case}-{debug}.exe'
            if Path(cc).stem.lower() in ('cl','clang-cl'):
                flags = ['/nologo','/std:c++20','/O2','/permissive-','/W4','/WX','/EHsc',
                         '/I'+name,'/Fe:'+str(exe),f'/DLL_IMAGEGL_THREAD_CHECK={debug}']
            else:
                flags = ['-std=c++20','-O2','-Wall','-Wextra','-Werror','-I',name,'-o',exe,
                         f'-DLL_IMAGEGL_THREAD_CHECK={debug}']
            subprocess.run([cc,*flags,m.HERE/(case+'_test.cpp')],check=True,cwd=work,env=env)
            subprocess.run([exe],check=True,cwd=work,env=env,timeout=60)


def counters(log,phase):
    rows = re.findall(rb'M5 records '+phase.encode()+rb' ([^\r\n]*)',log)
    m.require(len(rows)==1,'missing or duplicate record phase '+phase)
    return {k.decode():int(v) for k,v in re.findall(rb'(\w+)=(\d+)',rows[0])}


def world(log):
    m.require(b'M5 record fixture' not in log and b'M5 records unavailable' not in log and
              b'M5 records mismatch' not in log and log.count(b'M5 records opened')==1,
              'fixture, unavailable session, multiple sessions or missed notification')
    row = counters(log,'closed')
    m.require(row['faults']==row['pressure']==row['rejected']==0, 'record validation failed')
    m.require(row['sweeps']>=2 and all(row[k]>0 for k in
              ('frames','matched','faces','inverse','bounded','births','written')),
              'inconclusive world coverage')
    return row


def probe():
    import observe
    binary = m.digest(m.EXE)
    scratch = Path(tempfile.mkdtemp(prefix='m5-record-probe-',dir=m.TMP))
    print('Fixture:',scratch,flush=True)
    child,_ = observe.launch(m.EXE,scratch,records_check=True)
    hwnd = None
    try:
        hwnd = observe.ready(child,scratch=scratch)
        end = time.monotonic()+120
        while b'M5 record fixture end' not in observe.login_log(scratch):
            m.require(child.poll() is None and time.monotonic()<end, 'record fixture failed to finish')
            observe.login_ready(scratch)
            time.sleep(.25)
        time.sleep(3)
        hwnd = observe.ready(child,scratch=scratch)
    finally:
        observe.finish_prelogin(child,scratch,hwnd)
    log = observe.login_log(scratch)
    m.require(child.returncode==0 and observe.metrics(scratch)['goodbye'] and
              observe.login_ready(scratch) and m.digest(m.EXE)==binary and
              b'M5 records unavailable' not in log and b'M5 device failure' not in log,
              'unclean signed-out fixture')
    test = log.split(b'M5 record fixture begin')[1].split(b'M5 record fixture end')[0]
    edited,negative,closed = (counters(test,key) for key in ('edited','negative','closed'))
    m.require(edited['births']==edited['live']==2 and edited['matched']==edited['written']==4 and
              edited['faces']==14 and edited['bounded']==2 and edited['surfaces']==12 and
              edited['faults']==edited['pending']==0 and edited['retired']==2,
              'journal did not observe the box and the object waiting for its mesh')
    joined,shared = (counters(test,key) for key in ('joined','shared'))
    m.require(joined['meshes']==1 and joined['subscribers']==2 and joined['written']==5 and
              shared['tangents']==1 and shared['shared_edits']==2 and shared['written']==7 and
              shared['pending']==shared['faults']==0,'lazy tangents failed to invalidate both subscribers')
    m.require(test.count(b'M5 records mismatch')==1 and
              b'field=look.glow face=1 ' in test and negative['faults']==closed['faults']==1 and
              negative['written']==7, 'missing setter was not detected')
    m.require(closed['removed']==closed['deaths']==2 and closed['written']==8 and
              all(closed[k]==0 for k in ('objects','live','pending','retired','pressure','rejected','meshes','subscribers')),
              'record fixture did not retire both objects')
    m.save(m.REPORTS/'probe.json',dict(binary_sha256=binary,edited=edited,negative=negative,
           joined=joined,shared=shared,closed=closed,expected_fault='look.glow face 1, intentionally bypassed setter'))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--world',type=Path,help='Validate one completed viewer log, printing only counts.')
    args = parser.parse_args()
    if args.world:
        print(world(args.world.read_bytes()))
    else:
        offline()
