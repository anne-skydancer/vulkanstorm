# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the two sides of the stationary floor pattern in the 08:36:12 recording."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

import numpy as np


OUTPUT = Path(__file__).resolve().parents[1]/'evidence/m5-floor-light.json'
# MP4 creation time and the next whole second following the saved file time.
# Use report timestamps only. They are not per-frame GPU timestamps.
BEGIN = '2026-12-20T08:35:54Z'
END = '2026-12-20T08:36:13Z'


def samples(clip):
    info = json.loads(subprocess.check_output([
        'ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
        'stream=width,height,pix_fmt:format_tags=creation_time:frame=best_effort_timestamp_time',
        '-of', 'json', clip]))
    video, = info['streams']
    pts = np.array([float(f['best_effort_timestamp_time']) for f in info['frames']])
    if ((video['width'],video['height'],video['pix_fmt']) != (562,1000,'yuv420p')
            or not info['format']['tags']['creation_time'].startswith(BEGIN[:19])
            or len(pts)!=533 or np.max(abs(pts-np.arange(533)/30))>.001):
        raise ValueError('unexpected recording or timing')
    # Decode the Y plane without RGB conversion or frame-rate resampling.
    # Include the last two columns in the last tile of each row.
    rows = []
    with subprocess.Popen(['ffmpeg','-v','error','-i',clip,'-map','0:v:0','-vf','extractplanes=y',
                           '-fps_mode','passthrough','-f','rawvideo','-'], stdout=subprocess.PIPE) as proc:
        while data := proc.stdout.read(562*1000):
            y = np.frombuffer(data,np.uint8).reshape(1000,562)
            band = y[425:960]
            tiles = np.add.reduceat(y.reshape(50,20,562).mean(1), np.arange(0,560,20),axis=1)
            tiles[:,:-1] /= 20
            tiles[:,-1] /= 22
            rows.append((band[:,52:118].mean(),band[:,141:207].mean(),y[76:104,35:410].mean(),
                         band[:,100:160].mean(0), tiles.ravel()))
        if proc.wait() or len(rows)!=len(pts):
            raise ValueError('incomplete decode')
    return (pts, *(np.array(col) for col in zip(*rows)))


def pulse(pts,profiles):
    # Normalize each frame against both flanks of the edge. A common gain
    # and offset cancel, even while the sky is changing. These are video
    # pixels and video timestamps, without a display-frame correspondence.
    hi = profiles[:,6:18].mean(1)
    lo = profiles[:,38:52].mean(1)
    if not np.all(hi>lo):
        raise ValueError('lost edge contrast')
    y = (profiles-lo[:,None])/(hi-lo)[:,None]
    below = y[:,20:37]<=.5
    if not np.all(below.any(1)) or below[:,0].any():
        raise ValueError('edge left the measurement window')
    i = np.arange(len(pts))
    j = 20+below.argmax(1)
    x = 100+j-(.5-y[i,j])/(y[i,j-1]-y[i,j])
    def resets(threshold):
        # A reset can straddle two recorded frames.
        steps = np.flatnonzero(np.diff(x)>threshold)+1
        return steps[np.r_[True,np.diff(steps)>2]] if len(steps) else steps
    events = resets(.6)
    if len(events)<2:
        raise ValueError('no repeatable reset')
    intervals = np.diff(events)
    spans = [np.ptp(x[a:b]) for a,b in zip(events,events[1:])]
    seconds = (pts[events[-1]]-pts[events[0]])/(len(events)-1)
    return dict(resets=len(events),thresholds_px=[.55,.60,.70,.75],
                counts=[len(resets(v)) for v in (.55,.60,.70,.75)],
                interval_frames=[int(intervals.min()),int(intervals.max())],
                mean_interval_seconds=round(float(seconds),4),
                observed_hz=round(float(1/seconds),3),
                median_span_px=round(float(np.median(spans)),3))


def measure(pts,lit,dark,brace,profiles,tiles):
    # Regress each tile's mean over time on the lit strip. Leave the offsets
    # free so differences in wood grain do not count as lighting variation.
    m = tiles-tiles.mean(0)
    x = lit-lit.mean()
    explained = np.square(m.T@x).sum() / (np.square(m).sum() * (x@x))
    def stats(values):
        return dict(low=round(float(values.min()),3),high=round(float(values.max()),3),
                    max_step=round(float(abs(np.diff(values)).max()),3))
    def half_edge(profile):
        threshold = (profile[6:18].mean()+profile[38:52].mean())/2
        j = 20 + np.flatnonzero(profile[20:37]<=threshold)[0]
        if j==20:
            raise ValueError('edge left the measurement window')
        return round(float(100+j-(threshold-profile[j])/(profile[j-1]-profile[j])),2)
    gap = lit-dark
    def point(i):
        return dict(seconds=round(float(pts[i]),3), lit=round(float(lit[i]),3),
                    shaded=round(float(dark[i]),3), difference=round(float(gap[i]),3))
    return dict(frames=len(pts), pulse=pulse(pts,profiles),
                xy_half_open=dict(lit=[52,425,118,960],shaded=[141,425,207,960],
                brace=[35,76,410,104]),lit=stats(lit),shaded=stats(dark),difference=stats(gap),
                smallest=point(gap.argmin()),largest=point(gap.argmax()),
                brace_correlation=round(float(np.corrcoef(lit,brace)[0,1]),5),
                tile_grid=[28,50], explained_fraction=round(float(explained),5),
                half_edge_x_first_last_second=[half_edge(p.mean(0)) for p in (profiles[:30],profiles[-30:])])


def reports(log):
    lines = [line for line in log.read_text(encoding='utf-8',errors='replace').splitlines()
             if BEGIN <= line[:20] < END]
    def series(marker,key):
        data = [int(re.search(rf'\b{key}=(\d+)\b',s)[1]) for s in lines if f' : {marker} ' in s]
        if not data:
            raise ValueError('missing reports for '+marker)
        return data
    def distinct(marker,key):
        return sorted(set(series(marker,key)))
    coverage = 'VirtualCoverageV1'
    work = 'ShadowWorkV1'
    return dict(begin_utc=BEGIN,end_exclusive_utc=END,
                coverage_reports=len(series(coverage,'frames')),work_reports=len(series(work,'frames')),
                requested=sum(series(coverage,'requested')),missing=sum(series(coverage,'missing')),
                incomplete=sum(series(coverage,'incomplete')),failed=sum(series(work,'failed')),
                stale=sum(series(work,'stale')),fallback=sum(series(work,'fallback')),
                record_faults=distinct('M5 records progress','faults'),
                cumulative_slow=distinct('M5 stalls','slow'),cumulative_severe=distinct('M5 stalls','severe'),
                alpha_samples=distinct('M5 ordered alpha','samples'))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('clip',type=Path)
    parser.add_argument('log',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = dict(spdx='GPL-3.0-or-later',sha256=hashlib.sha256(args.clip.read_bytes()).hexdigest(),
                  scope='Decoded 8-bit luma, fixed screen strips and all tiles. Report timestamps only. No light ID.',
                  video=measure(*samples(args.clip)),reports=reports(args.log))
    if args.record:
        OUTPUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if result!=json.loads(OUTPUT.read_bytes()):
        raise ValueError('floor evidence changed')
    print('PASS 533 frames, two strips, brace, 1400 tiles and report window')
