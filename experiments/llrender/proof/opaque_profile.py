# SPDX-License-Identifier: GPL-3.0-or-later
"""Report the complete viewer frame and main deferred timing during an M5 opaque visit."""
from pathlib import Path
import argparse
import subprocess
import m5_viewer as viewer
import m5_alpha_profile as alpha
import opaque_handoff as handoff
from demand_profile import stats, digest, containing

def profile(folder,city):
    trace=folder/'world.tracy'
    log=(folder/'closed.log').read_bytes()
    receipt,_=handoff.analyze(log,city)
    fingerprint=digest(trace)
    reader=viewer.TMP/'zone-one/Release/zone_times.exe'
    csv=viewer.BUILD/'packages/bin/tracy-csvexport.exe'
    with (folder/'gpu.tsv').open('wb') as f:
        subprocess.run([reader,trace],stdout=f,check=True,timeout=180)
    for name,label in (('FTM_FRAME','FTM_FRAME'),('M5','M5 '),('df-Display','df Display'),
                       ('deferred','renderGeomDeferred')):
        with (folder/(name+'.csv')).open('wb') as f:
            subprocess.run([csv,'-u','-f',label,trace],stdout=f,check=True,timeout=180)
    result=alpha.profile(folder)
    viewer.require(result['m5'] and fingerprint==result['trace_sha256']==digest(trace),'unexpected Tracy input')
    thread,frames=alpha.cpu(folder/'FTM_FRAME.csv','FTM_FRAME')
    def aggregate(times):
        viewer.require(times,'empty scope')
        return dict(calls=len(times),per_frame_ms=sum(times)/1e6/len(frames),per_call_ms=stats(times))
    cpu={}
    for name,label in (('FTM_FRAME','FTM_FRAME'),('M5',alpha.MARKER),('M5',alpha.PRESENT),
                       ('df-Display','df Display'),('deferred','LLPipeline::renderGeomDeferred')):
        tid,spans=alpha.cpu(folder/(name+'.csv'),label)
        viewer.require(tid==thread,'thread mismatch')
        cpu[label]=aggregate([b-a for a,b in spans if containing(frames,a,b) is not None])
    gpu=[]
    for line in (folder/'gpu.tsv').read_bytes().splitlines():
        name,_,rest=line.partition(b'\t')
        if name!=b'renderGeomDeferred': continue
        _,a,b,x,y=map(int,rest.split())
        viewer.require(x<=y,'negative GPU time')
        if containing(frames,a,b) is not None: gpu.append(y-x)
    result.update(cpu=cpu,deferred_gpu=aggregate(gpu),binary_sha256=receipt['binary_sha256'],
                  log_sha256=receipt['log_sha256'])
    result['scope'].append('Deferred covers all renderGeomDeferred calls including auxiliary views. CPU spans can include waits.')
    return result

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--city',action='store_true')
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=profile(args.folder,args.city)
    if args.record:
        viewer.save(viewer.PIN.parent/('m5-opaque-'+('city-' if args.city else '')+'profile.json'),result)
    print(result['measured'],'complete stochastic sequences',result['cpu'],result['deferred_gpu'])
