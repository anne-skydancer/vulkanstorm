# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate snapshot clipping, cancellation and scoped restoration."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'

FIXTURE = r'''
#include "llframecapture.h"
#include <cassert>
#include <vector>

using llframe::Capture;
int main()
{
    int back = 1, scratch = 2;
    assert(!Capture::validRGB(0, 1) && !Capture::validRGB(1920, -1));
    assert(!Capture::validRGB(65536, 1) && !Capture::validRGB(65000, 64000));
    assert(Capture::validRGB(8192, 8192) && Capture::validRGB(1, 1));
    for (int size : {1, 7, 42, 256, 1379})
    {
        for (int offset : {0, 1, 6, 333, 1900})
        {
            for (int extent : {1, 17, 512, 1223, 4096})
            {
                std::vector<int> hits(extent, 0);
                for (int tile = 0; tile * size < offset + extent; ++tile)
                {
                    const auto span = Capture::span(tile, size, offset, extent);
                    assert(span.source >= 0 && span.source + span.length <= size);
                    assert(span.dest >= 0 && span.dest + span.length <= extent);
                    for (int i = 0; i < span.length; ++i)
                    {
                        assert(span.dest + i + offset == tile * size + span.source + i);
                        ++hits[span.dest + i];
                    }
                }
                for (int hit : hits) assert(hit == 1);
            }
        }
    }

    for (int fail = 0; fail <= 6; ++fail)
    {
        int state = 0;
        int captured = 0;
        auto request = [&]()
        {
            llframe::RestoreCapture ui([&]{ assert(state == 1); state = 0; });
            state = 1;
            llframe::RestoreCapture target([&]{ assert(state == 2); state = 1; });
            state = 2;
            Capture ticket(9, &scratch);
            for (int face = 0; face != 6; ++face)
            {
                if (!ticket.accept(face != fail, 9, &scratch))
                {
                    assert(!ticket.accept(true, 9, &scratch));
                    return false;
                }
                ++captured;
            }
            return true;
        };
        assert(request() == (fail == 6));
        assert(state == 0 && captured == fail);
    }
    Capture changed(9, &scratch), redirected(9, &scratch);
    assert(!changed.accept(true, 10, &scratch));
    assert(!redirected.accept(true, 9, &back));
    assert(!redirected.accept(true, 9, &scratch));
}
'''


class CaptureTicket(unittest.TestCase):
    def test_contract(self):
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
        with tempfile.TemporaryDirectory(dir=TEMP, prefix='CaptureTicket-') as name:
            work = Path(name)
            source = work / 'test.cpp'
            source.write_text(FIXTURE, encoding='utf-8')
            exe = work / 'test.exe'
            if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
                args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/I' + str(VIEWER), '/Fe:' + str(exe)]
            else:
                args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, '-o', exe]
            subprocess.run([compiler, *args, source], cwd=work, env=env, check=True, timeout=60)
            subprocess.run([exe], cwd=work, env=env, check=True, timeout=10)

    def test_live_calls(self):
        window = (VIEWER / 'llviewerwindow.cpp').read_text(encoding='utf-8')
        self.assertIn('do_rebuild, false, show_balance, type)', window)
        for name in ['rawSnapshot', 'simpleSnapshot']:
            body = window.split('bool LLViewerWindow::' + name + '(')[1].split('\n}')[0]
            self.assertLess(body.index('mScenePublication.active()'), body.index('glClear('))
            self.assertLess(body.index('ticket.accept('), body.index('glReadPixels('))
            self.assertIn('CaptureState capture', body)
            self.assertIn('resetDrawOrders()', body)
            for axis in ['width', 'height']:
                saved = body.split('original_' + axis + ' = ', 1)[1].split(';', 1)[0]
                self.assertIn('gPipeline.mRT->' + axis, saved)
                self.assertNotIn('deferredScreen', saved)
            self.assertEqual(body.count('allocateScreenBuffer(original_width, original_height)'), 2)
        panorama = (VIEWER / 'llfloater360capture.cpp').read_text(encoding='utf-8')
        body = panorama.split('void LLFloater360Capture::capture360Images()')[1].split('\n}')[0]
        self.assertLess(body.index('simpleSnapshot('), body.index('writeDataURLHeader('))
        self.assertLess(body.index('freezeWorld(false)'), body.index('if (!complete)\n'))
        self.assertLess(body.index('if (!complete)\n'), body.index('encodeAndSave('))

    def test_scaled_screen(self):
        pipeline = (VIEWER / 'pipeline.cpp').read_text(encoding='utf-8')
        alloc = pipeline.split('bool LLPipeline::allocateScreenBufferInternal(')[1].split('\n}')[0]
        for field, axis in [('width', 'resX'), ('height', 'resY')]:
            remember = alloc.index('mRT->' + field + ' = ' + axis + ';')
            self.assertLess(remember, alloc.index(axis + ' /= res_mod;'))
            self.assertLess(remember, alloc.index(axis + ' * RenderResolutionMultiplier'))
        for scale in [1, .5, .75]:
            def allocate(size):
                return size, tuple(int(n * scale) for n in size)
            screen = initial = allocate((1921, 1081))
            for _ in range(6):
                saved = screen[0]
                screen = allocate((2048, 2048))
                screen = allocate(saved)
                self.assertEqual(screen, initial)


if __name__ == '__main__':
    unittest.main()
