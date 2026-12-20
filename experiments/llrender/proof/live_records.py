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
    check_session_end()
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


def check_session_end():
    # Only aggregate counts and known failures may appear in the report.
    progress = b'M5 records opened\nM5 records progress frames=5 sweeps=2 faults=0 private=99\n'
    error = (b'ERROR # llprimitive/lltextureentry.cpp(603) LLTextureEntry::getGLTFRenderMaterial'
             b' : ASSERT (getGLTFMaterialOverride() == nullptr || private)\n')
    closed = (b'M5 records closed frames=5 sweeps=2 faults=0 pressure=0 rejected=0 '
              b'matched=2 faces=1 inverse=2 bounded=2 births=1 written=1\n')
    for data,expected in [(progress, 'frames=5 sweeps=2 faults=0'),
                          (progress+error, 'unresolved glTF override'),
                          (progress+closed, 'normal shutdown')]:
        try:
            world(data)
        except RuntimeError as exc:
            m.require(expected in str(exc) and 'private' not in str(exc),'wrong interruption report')
        else:
            raise RuntimeError('accepted an incomplete world session')
    m.require(world(progress+closed+b'Goodbye!')['frames']==5, 'complete session rejected')
    coverage = (b' pre_cull=5 units=9 ready_units=2 actor_units=1 fallback_units=4 changed_units=2'
                b' hot_posed=1 hot_rigged=2 hot_unseen=1 hot_pending=1 unchanged=2'
                b' look_reads=2 place_reads=3 mesh_reads=1 skin_reads=1'
                b' look_bytes=32 place_bytes=32 mesh_bytes=32 skin_bytes=32')
    complete = progress.replace(b'opened',b'opened current=1')+closed.rstrip()+coverage+b'\nGoodbye!'
    m.require(world(complete,True)['units']==9,'fresh coverage rejected')
    check_sun_accounting(complete)
    media = complete.replace(b'\nGoodbye!',b' media_face=0 media_parcel=2 media_diffuse=0 media_flags=0\nGoodbye!')
    m.require(world(media,True,True)['media_parcel']==2,'parcel coverage rejected')
    failed = complete.replace(b'faults=0',b'faults=76').replace(b'Goodbye!',
        b'M5 records mismatch life=private\nM5 record field=look.hasMedia faults=76\nGoodbye!')
    for data,expected in [(failed,'look.hasMedia=76'),(complete,'media counters'),
                          (media.replace(b'media_parcel=2',b'media_parcel=0'),'media transitions'),
                          (media+b'M5 records mismatch life=private','record validation failed'),
                          (media+b'M5 record fixture','fixture')]:
        try:
            world(data,True,True)
        except RuntimeError as exc:
            m.require(expected in str(exc) and 'private' not in str(exc),'wrong validation report')
        else:
            raise RuntimeError('accepted invalid media session')
    for field in (b'hot_posed',b'hot_unseen',b'hot_pending',b'changed_units',b'pre_cull'):
        try:
            world(re.sub(field+rb'=\d+',field+b'=0',complete),True)
        except RuntimeError:
            continue
        raise RuntimeError('accepted incomplete current-frame coverage')


def world(log,require_current=False,require_media=False):
    m.require(b'M5 record fixture' not in log and b'M5 records unavailable' not in log and
              log.count(b'M5 records opened')==1,'fixture, unavailable session or multiple sessions')
    if b'M5 records closed ' not in log:
        message = 'Incomplete world session. The recorder did not close.'
        # A specific assertion identifies the invariant, never its caller.
        # Only a stack from the matching binary can establish the latter.
        if re.search(rb'ERROR # [^\r\n]*lltextureentry\.cpp\(\d+\) LLTextureEntry::getGLTFRenderMaterial'
                     rb' : ASSERT \(getGLTFMaterialOverride\(\) == nullptr',log):
            message += ' Viewer stopped on an unresolved glTF override.'
        last = log.rfind(b'M5 records progress ')
        if last>=0:
            partial = counters(log[last:],'progress')
            message += ' Last checkpoint ' + ' '.join(f'{k}={partial[k]}' for k in
                                                    ('frames','sweeps','faults') if k in partial)
        raise RuntimeError(message)
    row = counters(log,'closed')
    m.require(log.rfind(b'Goodbye!')>log.rfind(b'M5 records closed '),
              'Recorder closed without a normal shutdown. Session incomplete.')
    if b'M5 records mismatch' in log or not row['faults']==row['pressure']==row['rejected']==0:
        counts = ' '.join(f'{k}={row[k]}' for k in ('frames','sweeps','faults','pressure','rejected'))
        # Only known aggregate counters. Never echo object or face diagnostics.
        for field in ('look.hasMedia','look.mediaFlags','look.glow','look.base.resolved','look.render.resolved'):
            hits = re.findall(rb'M5 record field='+re.escape(field.encode())+rb' faults=(\d+)',log)
            if hits:
                counts += f' {field}={int(hits[-1])}'
        raise RuntimeError('record validation failed after normal shutdown. '+counts)
    m.require(row['sweeps']>=2 and all(row[k]>0 for k in
              ('frames','matched','faces','inverse','bounded','births','written')),
              'inconclusive world coverage')
    current=b'M5 records opened current=1' in log
    m.require(not (require_current or require_media) or current,'requires a current-frame recorder')
    if current:
        m.require(row.get('pre_cull')==row['frames'] and row.get('ready_units',0)>0 and
                  row['units']==sum(row[k] for k in ('ready_units','actor_units','fallback_units','changed_units'))
                  and 0<row['hot_posed']<=row['hot_rigged'] and row['hot_unseen']>0
                  and row['hot_pending']>0,
                  'incomplete pre-cull record coverage')
        outcomes=row['written']+row['unchanged']
        m.require(all(0<row[k+'_reads'] and row[k+'_bytes']>0 for k in ('place','look','mesh','skin'))
                  and row['look_reads']<outcomes and row['mesh_reads']<outcomes,
                  'selective updates not exercised')
    if require_media:
        keys = ('media_face','media_parcel','media_diffuse','media_flags')
        m.require(all(k in row for k in keys),'no media counters, requires M5Media')
        m.require(any(row[k] for k in keys[:3]),'no face media transitions observed, inconclusive')
    return row


def check_sun_accounting(complete):
    # One successful palette and one failed visit. A single texture
    # command may contain more than one missing logical map.
    pose=(b' pose_cache=1 pose_joints=0 pose_no_actor=0 pose_dead=0 pose_unbuilt=0 pose_no_skin=1'
          b' pose_empty=0 pose_bind=0 pose_uninitialized=0 pose_short=0 pose_negative=0'
          b' pose_missing=0 pose_chain=0 pose_invalid=0 pose_reused=0')
    inputs=(b'M5 lamp inputs closed frames=5 affected=1 rejected=2 rejected_spots=1 rejected_points=1'
            b' accepted=7 object=0 path=0 input=0 falloff=0 colour=0 parameters=0 angle=1 scale=0'
            b' apex=0 axes=0 scalars=0 depth=1 slope=0 margin=0 length=0 orthogonality=0 other=0\n'
            b'M5 device closed worlds=5\nM5 ordered alpha display=5 accepted=5 rejected=0\n'
            b'M5 texture inputs closed frames=5 commands=9 missing=3 required=1 uncertain=1 unused=1'
            b' absent_slots=1 unnamed_slots=1 disabled_slots=1 indexed_slots=1 normal_choice_slots=0'
            b' unknown_slots=0 required_base=1 required_normal=1 required_packed=0 required_emissive=0\n')
    draw=b'M5 sun depth display=1 cascade=0 faces=6 indices=36 samples=8 changed=0 hits=2 uploads=4\n'
    closed=(b'M5 sun closed compared=1 covered=1 mask=1 different=0 pixels=0 failures=0 invalid=0 '
            b'xyz_checked=24 xyz_different=0\n')
    m.require(validate_sun(draw+closed,fixture=True)['samples']==8,'signed-out box rejected')
    draws=b''.join(draw.replace(b'cascade=0',f'cascade={i}'.encode()) for i in range(4))
    summary=closed.replace(b'compared=1 covered=1 mask=1',b'compared=4 covered=4 mask=15')
    log=complete.replace(b'\nGoodbye!',pose+b'\n'+inputs+draws+summary+b'Goodbye!')
    m.require(validate_sun(log,parity=True)['sun']['covered']==4,'four-cascade comparison rejected')
    taken=(b'M5 sun live closed attempts=9 issued=4 draws=8 faces=10 indices=30 excluded=8 '
           b'mask=15 busy=3 incomplete=2 invalid=0 late=0 failures=0 xyz_checked=30 xyz_different=0\n')
    m.require(validate_live(log.replace(summary,taken+summary))['live']['draws']==8,'whole draw gate')
    for changed in (b'',taken+taken,taken.replace(b'excluded=8',b'excluded=7'),
                    taken.replace(b'mask=15',b'mask=3'),taken.replace(b'xyz_different=0',b'xyz_different=1'),
                    taken.replace(b'failures=0',b'failures=1'),
                    taken.replace(b'busy=3',b'busy=0'),taken.replace(b'indices=30',b'indices=29')):
        try:
            validate_live(log.replace(summary,changed+summary))
        except RuntimeError:
            continue
        raise RuntimeError('accepted inconsistent live draw ownership')
    for old,new in ((b'pose_cache=1',b'pose_cache=0'),(b' pose_chain=0',b''),(b'pose_no_skin=1',b'pose_no_skin=0'),
                    (b'lamp inputs closed',b'lamp inputs progress'),(b'rejected_points=1',b'rejected_points=0'),
                    (b'angle=1',b'angle=2'),(b'worlds=5',b'worlds=4'),(b'accepted=5',b'accepted=4'),
                    (b'missing=3',b'missing=2'),(b'indexed_slots=1',b'indexed_slots=0'),(b' unnamed_slots=1',b''),
                    (draw,b''),(b' samples=8',b''),(b'uploads=4',b'uploads=5'),(b'mask=15',b'mask=7'),
                    (summary,summary+summary),(b' invalid=0',b''),(b' affected=1',b' affected=0'),
                    (b'xyz_checked=24',b'xyz_checked=0'),(b'xyz_different=0',b'xyz_different=1'),
                    (b' xyz_different=0',b''),(b' xyz_checked=24 xyz_different=0',b''),
                    (b'failures=0',b'failures=1'),(b'changed=0',b'changed=1')):
        m.require(old in log,'unknown synthetic counter')
        try:
            validate_sun(log.replace(old,new,1),parity=True)
        except RuntimeError:
            continue
        raise RuntimeError(f'accepted inconsistent comparison after changing {old!r}')


def validate_live(log):
    report=validate_sun(log,parity=True)
    lines=re.findall(rb'M5 sun live closed ([^\r\n]+)',log)
    m.require(len(lines)==1,'missing or duplicate live draw summary')
    r={k.decode():int(v) for k,v in re.findall(rb'(\w+)=(\d+)',lines[0])}
    try:
        m.require(r['attempts']==r['issued']+r['busy']+r['incomplete'] and
                  0<r['issued']<=r['draws']==r['excluded']<=r['faces']<=64*r['issued'] and
                  r['indices']%3==0 and 3*r['faces']<=r['indices']<=49152*r['issued'] and
                  r['mask']==15 and r['xyz_checked']>0 and r['invalid']==r['failures']==r['xyz_different']==0,
                  f'live draw ownership incomplete {r}')
    except KeyError as exc:
        raise RuntimeError(f'missing live sun field {exc.args[0]}') from None
    report['live']=r
    return report


def validate_sun(log,fixture=False,parity=False):
    try:
        return _validate_sun(log,fixture,parity)
    except KeyError as exc:
        raise RuntimeError(f'incomplete M5Sun report, missing counter {exc.args[0]}') from None


def closed_totals(log,name):
    hits=re.findall(rb'M5 '+name.encode()+rb' closed ([^\r\n]+)',log)
    m.require(len(hits)==1,'missing or duplicate '+name+' report')
    return {k.decode():int(v) for k,v in re.findall(rb'(\w+)=(\d+)',hits[0])}


def sun_samples(log,parity):
    """Reconcile the observed comparisons. Only validate_sun qualifies world coverage."""
    summary=closed_totals(log,'sun')
    visits=[{k.decode():int(v) for k,v in re.findall(rb'(\w+)=(\d+)',line)}
            for line in re.findall(rb'M5 sun depth ([^\r\n]+)',log)]
    mask=0
    for r in visits:
        m.require(r['cascade']<4 and r['indices']>0 and r['hits']+r['uploads']==r['faces']>0,
                  'invalid sun draw')
        if r['samples']:
            mask|=1<<r['cascade']
    m.require(len(visits)==summary['compared'] and sum(r['samples']>0 for r in visits)==summary['covered']
              and summary['mask']==mask and sum(r['changed'] for r in visits)==summary['pixels']
              and sum(r['changed']>0 for r in visits)==summary['different'],'inconsistent sun totals')
    m.require(summary['failures']==summary['invalid']==summary['pixels']==0,
              f'sun comparison failed {summary}')
    if parity or 'xyz_checked' in summary or 'xyz_different' in summary:
        m.require(summary['xyz_checked']>0 and summary['xyz_different']==0,
                  f'baked vertex comparison failed {summary}')
    return summary,visits


def _validate_sun(log,fixture,parity):
    summary,visits=sun_samples(log,parity)
    mask=summary['mask']
    if fixture:
        m.require(len(visits)==1 and mask==1 and visits[0]['faces']==6 and visits[0]['indices']==36,
                  f'box comparison missing {visits}')
        return visits[0]
    m.require(mask==15,f'inconclusive sun coverage {summary}')
    row=world(log,True)
    failures='no_actor dead unbuilt no_skin empty bind uninitialized short negative missing chain invalid'
    m.require(row['pose_cache']+row['pose_joints']==row['hot_posed'] and row['pose_reused']<=row['hot_rigged']
              and sum(row['pose_'+k] for k in failures.split())==row['hot_rigged']-row['hot_posed'],
              'pose counters do not reconcile')
    lamps=closed_totals(log,'lamp inputs')
    reasons='object path input falloff colour parameters angle scale apex axes scalars depth slope margin length orthogonality other'
    m.require(lamps['frames']==closed_totals(log,'device')['worlds'] and lamps['accepted']>0
              and lamps['affected']<=min(lamps['frames'],lamps['rejected'])
              and bool(lamps['affected'])==bool(lamps['rejected'])
              and lamps['rejected']==lamps['rejected_points']+lamps['rejected_spots']+lamps['path']
              and lamps['rejected']==sum(lamps[k] for k in reasons.split()),'lamp counters do not reconcile')
    textures=closed_totals(log,'texture inputs')
    reports=re.findall(rb'M5 ordered alpha ([^\r\n]*)',log)
    alpha=reports and re.search(rb'\baccepted=(\d+) rejected=(\d+)\b',reports[-1])
    required=textures['absent_slots']+textures['unnamed_slots']
    uncertain=textures['indexed_slots']+textures['normal_choice_slots']+textures['unknown_slots']
    disabled=textures['disabled_slots']
    m.require(alpha and int(alpha[2])==0 and int(alpha[1])==textures['frames']>0
              and textures['commands']>=textures['missing']==sum(textures[k] for k in ('required','uncertain','unused'))
              and textures['required']<=required and textures['uncertain']<=uncertain and textures['unused']<=disabled
              and bool(textures['required'])==bool(required) and bool(textures['missing'])==bool(required+uncertain+disabled)
              and required==sum(textures['required_'+k] for k
                  in ('base','normal','packed','emissive')),'texture counters do not reconcile')
    return dict(sun=summary,records=row,lamps=lamps,textures=textures)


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
    parity=m.STAGE.parent.name in ('M5SunParity','M5Appearance','M5SunLive','M5Fit',*m.TEXTURE_STAGES)
    sun=m.STAGE.parent.name=='M5Sun' or parity
    media=m.STAGE.parent.name=='M5Media' or sun
    fresh=m.STAGE.parent.name=='M5Fresh' or media
    expected=25 if parity else 21 if media else 13 if fresh else 8
    m.require(closed['removed']==closed['deaths']==2 and closed['written']==expected and
              all(closed[k]==0 for k in ('objects','live','pending','retired','pressure','rejected','meshes','subscribers')),
              'record fixture did not retire both objects')
    material = (b'M5 material fixture copied=1 provisional=1 stable=1 refreshed=1 '
                b'stale=1 removed=1 detached=1 replay=1 isolated=1 cleared=1 grown=1')
    passed = test.count(material)==1
    if m.STAGE.parent.name=='M5Material' or fresh:
        m.require(passed and b'recovering unpublished glTF override face=0' in test
                  and b'action=rebuild' in test and b'action=detach' in test,
                  'material handoff or recovery diagnostics failed')
    freshness={}
    media_check={}
    if fresh:
        copies=re.findall(rb'M5 signed-out copy pixels=(\d+) colors=(\d+) changed=(\d+)',log)
        m.require(len(copies)==1,'missing signed-out framebuffer check')
        pixels,colors,changed=map(int,copies[0])
        m.require(pixels>=600*420 and colors>16 and changed==0,
                  f'GL presentation failed, {pixels} pixels, {colors} RGB444 bins, {changed} changed')
        m.require(test.count(b'M5 current fixture pending=1 pose=1 sealed=1 grouped=1')==1 and
                  closed['hot_pending']==closed['fallback_units']==closed['ready_units']==closed['changed_units']==1
                  and closed['members']==closed['pre_cull']==closed['units']==3,
                  'current placement under backlog or non-mutating pose test failed')
        phases=['restored','moved','tinted','skin','coarse','selected','deselected','neighbor']
        reads=[counters(test,phase) for phase in phases]
        def delta(a,b):
            return [b[k+'_reads']-a[k+'_reads'] for k in ('place','look','mesh','skin')]
        changes=[delta(a,b) for a,b in zip(reads,reads[1:])]
        m.require(changes==[[1,0,0,0],[0,1,0,0],[0,0,0,1],[1,1,1,1],
                            [0,1,0,0],[0,1,0,0],[1,1,0,0]] and
                  delta(joined,shared)==[0,0,2,0] and
                  [r['written'] for r in reads]==[8,9,10,10,10,11,12,13] and
                  all(r['pending']==0 and r['faults']==1 for r in reads),
                  f'wrong split, order placement/look/mesh/skin, deltas {changes}, shared {delta(joined,shared)}')
        freshness=dict(move_while_pending=True,dirty_parent_pose=True,late_edit_rejected=True,rigid_sealed=True,
                       gl_copy=dict(pixels=pixels,rgb444_bins=colors,changed=changed),
                       order=['placement','appearance','mesh','skin'],
                       reads=dict(zip(phases[1:],changes)),shared=delta(joined,shared))
        if media:
            m.require(test.count(b'M5 media fixture stale=look.hasMedia face=4')==1,
                      'did not reproduce the stale media field')
            keys=('media_face','media_parcel','media_diffuse','media_flags')
            last=reads[-1]
            exercised={}
            for phase,events,look_reads,writes in [
                    ('direct',      [1,0,0,0],1,1), ('cleared',      [1,0,0,0],1,1),
                    ('parcel',      [0,2,0,0],1,1), ('masked',       [0,0,0,0],0,0),
                    ('unbound',     [0,0,1,0],1,1), ('detached',     [0,1,0,0],1,1),
                    ('reattached',  [0,1,0,0],1,1), ('rebound',      [0,0,1,0],1,1),
                    ('unshared',    [0,2,0,0],1,1), ('synchronized', [0,0,0,1],1,0)]:
                now=counters(test,phase)
                seen=[now[k]-last[k] for k in keys]
                m.require(seen==events and delta(last,now)==[0,look_reads,0,0] and
                          now['written']-last['written']==writes and now['faults']==1 and not now['pending'],
                          f'media phase {phase} events {seen}, reads {delta(last,now)}, writes {now["written"]-last["written"]}')
                exercised[phase]=dict(events=seen,look_reads=look_reads,writes=writes)
                last=now
            media_check=dict(stale='look.hasMedia face 4',order=keys,phases=exercised)
            if parity:
                bound,resolved,repeated=(counters(test,k) for k in ('bound','resolved','repeated'))
                m.require(test.count(b'M5 binding fixture stale=look.base.resolved face=1 isolated=1')==1
                          and closed['base_assets']==closed['base_subscribers']==0
                          and all(r['faults']==r['base_assets']==1 and r['base_subscribers']==2
                                  and not r['pending'] for r in (bound,resolved,repeated))
                          and [r['written'] for r in (bound,resolved,repeated)]==[23,25,25]
                          and delta(bound,resolved)==[0,2,0,0] and delta(resolved,repeated)==[0,0,0,0],
                          'shared glTF texture binding changes were not isolated or retired')
                media_check['bindings']=dict(stale='look.base.resolved face 1',subscribers=2,
                                             resolved=delta(bound,resolved),repeated=delta(resolved,repeated))
    sun_check={}
    if sun:
        m.require(test.count(b'M5 pose fixture classified=1')==1,'pose counters failed')
        sun_check=validate_sun(log,fixture=True,parity=parity)
        if parity:
            m.require(test.count(b'M5 merged sun full=1 trimmed=1 selected=5 skipped=0 invalid=0 detected=1')==1,
                      'missing vertex comparison control')
        if m.STAGE.parent.name in ('M5SunLive','M5Fit',*m.TEXTURE_STAGES):
            m.require(test.count(b'M5 texture alpha empty=1 partial=1 restored=1 invalidated=1')==1,
                      'missing GL alpha coverage control')
            sun_check['texture_alpha_fixture']=True
            m.require(test.count(b'M5 live ranges complete=1 partial_rejected=1 trimmed=1')==1,
                      'missing whole-draw admission control')
            sun_check['whole_draw_fixture']=True
    m.save(m.REPORTS/'probe.json',dict(binary_sha256=binary,edited=edited,negative=negative,freshness=freshness,
           sun=sun_check,pose_classified=sun,
           material_handoff=passed,media=media_check,
           joined=joined,shared=shared,closed=closed,expected_fault='look.glow face 1, intentionally bypassed setter'))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--world',type=Path,help='Validate one completed viewer log, printing only counts.')
    parser.add_argument('--current',action='store_true',help='Require M5Fresh coverage for a world log.')
    parser.add_argument('--media',action='store_true',help='Require M5Media current-frame and media coverage.')
    parser.add_argument('--sun',action='store_true',help='Require M5Sun depth comparisons and classified inputs.')
    parser.add_argument('--parity',action='store_true',help='Require M5SunParity including baked vertex checks.')
    parser.add_argument('--live',action='store_true',help='Require live directional draws and exact exclusion.')
    args = parser.parse_args()
    if args.world:
        try:
            log=args.world.read_bytes()
            print(validate_live(log) if args.live else validate_sun(log,parity=args.parity)
                  if args.sun or args.parity else world(log,args.current,args.media))
        except RuntimeError as exc:
            raise SystemExit(str(exc)) from None
    else:
        offline()
