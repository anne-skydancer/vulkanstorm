# SPDX-License-Identifier: GPL-3.0-or-later
"""Quantify real M1GM capacity, replay coverage and the cost of repeated geometry."""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct

from room import ATTACHED, AVATAR, CONTROLLER, Revisions, require, unpack
from room_replay import packets

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'


def check_session(folder):
    expected = json.loads((EVIDENCE/'room-startup.json').read_bytes())
    session = json.loads((folder/'session.json').read_bytes())
    require(all(expected[k]==session[k] for k in ('binary_sha256','world_vertex_sha256','filter_sha256')),
            'incorrect capture executable or shaders')


def measure(folder):
    check_session(folder)
    stream = sha256()
    history = Revisions()
    results = []
    resident = set()
    required_bytes = unique_bytes = 0
    last_origin = None
    for p in packets(folder):
        census,geometry = p.read_bytes(),p.with_suffix('.m1g').read_bytes()
        frame = unpack(census,geometry)
        snap = frame.scene
        require(int(p.stem)==snap.tick,'sample number')
        stream.update(sha256(census).digest())
        stream.update(sha256(geometry).digest())
        del census,geometry
        if not snap.world:
            continue
        row = frame.summary()
        edits,_ = history.advance(frame)
        require(not results or results[-1]['tick']+1==snap.tick,'gap in world samples')
        row['revisions'] = edits
        row['origin_change'] = last_origin is not None and last_origin!=snap.origin
        last_origin = snap.origin
        row['absent_types'] = dict(sorted(Counter(
            o.render_type for k,o in snap.items.items() if o.point_caster and k not in frame.meshes).items()))
        counts = Counter()
        streams = set()
        for k,m in frame.meshes.items():
            obj = snap.items[k]
            if m.kind==CONTROLLER:
                if m.issues:
                    children = [frame.meshes.get(a) for a,b in m.expected]
                    counts['unresolved_with_limit'] += int(any(c and c.issues&8 for c in children))
                continue
            category = 'body' if obj.flags&AVATAR else 'worn' if obj.flags&ATTACHED else 'world'
            counts['limited_'+category] += int(bool(m.issues&8))
            for part in m.parts:
                v,i = part.vertices,part.indices
                # Fingerprint actual immutable bytes and their partition. Material
                # factors, palette, controller generation and instance remain private per draw.
                h = sha256(struct.pack('<II',len(v),len(i)))
                h.update(v)
                h.update(i)
                key = h.digest()
                size = v.nbytes+i.nbytes
                counts['streams'] += size
                counts['palette'] += part.palette.nbytes
                if key not in streams:
                    counts['unique_within_sample'] += size
                    streams.add(key)
                if key not in resident:
                    counts['first_in_session'] += size
                    resident.add(key)
        required_bytes += counts['streams']
        unique_bytes += counts['first_in_session']
        row['storage'] = dict(counts)
        results.append(row)
        print(snap.tick,row['parts'],row['resolved'],row['controllers'],row['issues']['limit'],
              counts['streams'],counts['unique_within_sample'],counts['first_in_session'],flush=True)
        del frame
    require(results and required_bytes>0,'empty session')
    return dict(spdx='GPL-3.0-or-later',packet_series_sha256=stream.hexdigest(),
                scope='Private attended sample series. Only admitted geometry counts toward byte estimates. '
                      'Unique streams assume unlimited residency, without counting palettes, materials or metadata. '
                      'Missing geometry and textures remain unknown.',
                vertex_index_bytes=required_bytes,unique_vertex_index_bytes=unique_bytes,world=results)


def uploads(folder):
    """Verify the two closed replays without a graphics context or an additional capture."""
    from PIL import Image

    check_session(folder)
    coverage = json.loads((EVIDENCE/'room-coverage.json').read_bytes())
    paths = packets(folder)
    require([int(p.stem) for p in paths]==list(range(1,18)) and len(coverage['world'])==12,
            'expected five startup samples followed by twelve world samples')
    stream = sha256()
    census = {}
    for path in paths:
        digest = sha256(path.read_bytes())
        stream.update(digest.digest())
        census[int(path.stem)] = digest.hexdigest()
        geometry = sha256()
        with path.with_suffix('.m1g').open('rb') as binary:
            for block in iter(lambda:binary.read(1<<20),b''):
                geometry.update(block)
        stream.update(geometry.digest())
    require(stream.hexdigest()==coverage['packet_series_sha256'],'different packet series')

    device = json.loads((EVIDENCE/'room.json').read_bytes())['device']
    totals = {}
    colour,depth,traffic = sha256(),sha256(),sha256()
    baseline = []
    for key,subdir in [('before','replay'),('shared','replay-stream')]:
        directory = folder/subdir
        report = json.loads((directory/'replay.json').read_bytes())
        require(report['device']==device and report['size']==[1280,800] and
                report['offset']==[0,0,0] and report['pitch']==report['pivot']==0 and
                report['lights'] is True and report['rendered']==len(report['frames'])==12,
                'different renderer, camera settings or sample count')
        vertices = indices = resident_peak = 0
        for i,(row,ref) in enumerate(zip(report['frames'],coverage['world'])):
            tick = i+6
            require(row['tick']==ref['tick']==tick and row['census_sha256']==census[tick] and
                    all(row[k]==value for k,value in ref.items()
                        if k not in ('storage','absent_types','origin_change')) and len(row['views'])==1,
                    f'census or geometry mismatch at sample {tick}')
            view = row['views'][0]
            require(view['yaw']==0 and view['file']==f'{tick}-000.png' and
                    view['vertices']==ref['vertices'] and view['triangles']==ref['triangles'] and
                    view['opaque']+view['blended']==ref['parts'] and view['lights']==ref['points'],
                    f'changed submission at sample {tick}')
            with Image.open(directory/view['file']) as image:
                require(image.mode=='RGBA' and list(image.size)==report['size'] and
                        sha256(image.tobytes()).hexdigest()==view['rgba_sha256'],
                        f'wrong rendered pixels at sample {tick}')
            # Depth is retained only as a digest of the original floating-point readback.
            z = bytes.fromhex(view['depth_sha256'])
            require(len(z)==32,'bad depth digest')
            v,b = view['vertex_bytes_written'],view['index_bytes_written']
            require(type(v) is int and type(b) is int and v%64==b%4==0 and
                    0<=v<=64*ref['vertices'] and 0<=b<=12*ref['triangles'],'bad upload counters')
            traffic.update(struct.pack('<III',tick,v,b))
            vertices += v
            indices += b
            resident = ref['storage']['streams']
            if key=='before':
                baseline.append(view)
                colour.update(bytes.fromhex(view['rgba_sha256']))
                depth.update(z)
            else:
                require(all(view[k]==value for k,value in baseline[i].items()
                            if k not in ('prepare_upload_ms','gpu_ms','vertex_bytes_written','index_bytes_written')),
                        f'replay output or draw counts changed at sample {tick}')
                resident = view['resident_geometry_bytes']
                require(resident==ref['storage']['unique_within_sample'] and
                        0<view['unique_streams']<=ref['parts'],'incorrect stream sharing')
            require(v+b<=resident,'writes exceed geometry footprint')
            resident_peak = max(resident_peak,resident)
        totals[key] = dict(vertex_bytes_written=vertices,index_bytes_written=indices,
                           total_bytes_written=vertices+indices,peak_geometry_bytes=resident_peak)
    old,new = (x['total_bytes_written'] for x in totals.values())
    require(0<new<old<=coverage['vertex_index_bytes'],'no measured upload reduction')
    return dict(spdx='GPL-3.0-or-later',scope='Twelve paired offline views of admitted geometry. '
                'RGBA checked against both PNG series. Depth compared by saved readback hashes. '
                'Counts submitted vertex and index bytes only. No timing or live frame-rate claim.',
                packet_series_sha256=stream.hexdigest(),rgba_series_sha256=colour.hexdigest(),
                depth_series_sha256=depth.hexdigest(),upload_counters_sha256=traffic.hexdigest(),
                matching_views=len(baseline),triangles_per_series=sum(v['triangles'] for v in baseline),
                **totals,bytes_saved=old-new,reduction_percent=round(100*(old-new)/old,4))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--uploads',action='store_true',help='compare the two existing offline replay reports')
    args = parser.parse_args()
    if args.uploads:
        folder = args.folder or EVIDENCE.parents[2]/'reports/llrender/observations/20261218-180721-room'
        report = uploads(folder)
        path = EVIDENCE/'room-uploads.json'
    else:
        if not args.folder:
            parser.error('specify a capture folder')
        report = measure(args.folder)
        path = EVIDENCE/'room-coverage.json'
    output = json.dumps(report,indent=2,allow_nan=False)+'\n'
    if args.record:
        path.write_text(output,encoding='utf-8',newline='\n')
    require(path.read_text(encoding='utf-8')==output,'capture or aggregate changed')
    if args.uploads:
        print('PASS. Twelve matching colour and depth views.',report['bytes_saved'],'upload bytes saved.')
    else:
        print('PASS. Verified geometry and revision history.')
