# SPDX-License-Identifier: GPL-3.0-or-later
"""Report the real cloud fixture's all-sky readbacks without changing its checks.

Run once with --prior and once without it, on the same GPU. Keep the fixture's
exit code, including its independent fair-cumulus assertion. See chapter 54.
"""
import argparse
import hashlib
from pathlib import Path
from unittest.mock import patch

from cloud_edge import ROOT, SOURCE, require, source


def snapshot(name, view, pixels, trace_ms, recon_ms, composite_ms):
    digest = hashlib.sha256(bytes(pixels)).hexdigest()
    print('CLOUD_PROBE', name, view, digest, trace_ms, recon_ms, composite_ms, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prior', action='store_true')
    prior = parser.parse_args().prior
    fixture = ROOT/'scripts/light/check_volumetric_clouds.py'
    reader = Path.read_text
    shaders = {SOURCE/'cloudsVolTraceF.glsl', SOURCE/'cloudsVolReconF.glsl'}

    def read_text(path, *args, **kwargs):
        if prior and path in shaders:
            return source(path, True)
        return reader(path, *args, **kwargs)

    # Reuse the readback already outside the timing interval. The fixture
    # is a top-level script with no callback. Instrument its in-memory copy.
    marker = 'out = read(trace, tw, th); cnt = tw * th'
    script = fixture.read_text(encoding='utf-8')
    require(script.count(marker) == 1, 'update the probe for the current cloud fixture')
    script = script.replace(marker, marker+'; snapshot(name, view, out, tf, tr, tc)')
    with patch.object(Path, 'read_text', read_text), patch('sys.argv', [str(fixture)]):
        exec(compile(script, str(fixture), 'exec'),
             dict(__name__='__main__', __file__=str(fixture), snapshot=snapshot))


if __name__ == '__main__':
    main()
