# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the actual M5 window request and admission branches on hidden WGL windows."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
TEMP = REPO/'.fixture-tmp/m01'


def extract(work):
    def read(name):
        return (REPO/'indra'/name).read_text(encoding='utf-8-sig')

    def section(source, start, end):
        pos = source.index(start)
        text = source[pos:source.index(end, pos)]
        if source.startswith('/*'):
            return source[:source.index('*/')+2]+'\n'+text
        return source.splitlines()[0]+'\n'+text

    def ordered(code, *markers):
        pos = 0
        for marker in markers:
            pos = code.index(marker, pos)+len(marker)

    display = read('newview/render_extract/m5_display.cpp')
    viewer = read('newview/llviewerwindow.cpp')
    platform = read('llwindow/llwindowwin32.cpp')
    manager = read('llwindow/llwindow.cpp')
    ordered(viewer, 'render_extract::m5::select(', 'M5 GL admission rejected before window creation.',
            'LLWindowManager::createWindow(this,', 'render_extract::m5::open();',
            'LLViewerShaderMgr::instance()->setShaders();', 'LLVertexBuffer::initClass(',
            'LLImageGL::initClass(', 'void LLViewerWindow::stopGL()', 'render_extract::m5::close();',
            'void LLViewerWindow::restoreGL(', 'render_extract::m5::open();', 'gPipeline.restoreGL();')
    ordered(manager, 'mFlags(flags)', 'LLWindowManager::createWindow(', 'new LLWindowWin32(callbacks,',
            'title, name, x, y, width, height, flags,')
    ordered(platform, 'LLWindow(callbacks, fullscreen, flags)', 'if (!switchContext(',
            'bool LLWindowWin32::switchContext(', 'SafeCreateContext(', 'gGLManager.initWGL();',
            'M5 GL admission rejected. WGL_ARB_create_context', 'No verified single-sample pixel format',
            'pixel_format = pixel_formats[cur_format];', 'wglDeleteContext (mhRC)',
            'if (!SetPixelFormat(mhDC, pixel_format, &pfd))',
            'mhRC = (HGLRC) createSharedContext();', 'if (!wglMakeCurrent(mhDC, mhRC))',
            'llwindow::WindowProfile::inspect(mhRC, mhDC)', 'if (!gGLManager.initGL())',
            'LL_PROFILER_GPU_CONTEXT;', 'mWindowThread->glReady();')
    ordered(display, 'struct BorrowedWindow', 'llwindow::WindowProfile::inspect(context,dc)', 'load(lookup);')

    flags = re.search(r'p\.title, p\.name, p\.x, p\.y, p\.width, p\.height, ([^,]+),', viewer)[1]
    headers = {
        'selector': section(display, 'void select(const std::string& executable)', 'bool active()'),
        'preflight': section(viewer, 'render_extract::m5::select(', 'mWindow = LLWindowManager::createWindow(')
                     + 'return '+flags+';\n',
        'bootstrap': section(platform, 'const bool require_core = (mFlags & llwindow::requireGL46Core)',
                             'if (wglChoosePixelFormatARB &&'),
        'pixel': section(platform, 'GLint attrib_list[256];', 'if (mhDC != 0)'),
        'admit': section(platform, 'mhRC = 0;\n    if (wglCreateContextAttribsARB)', 'if (!gGLManager.initGL())'),
        'create': section(platform, 'void* LLWindowWin32::createSharedContext()', 'void LLWindowWin32::makeContextCurrent('),
    }
    for name, text in headers.items():
        (work/(name+'.inc')).write_text(text, encoding='utf-8')


def main():
    TEMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    inc = Path(env.get('RENDER_GL_INCLUDE', REPO/'build-vc180-m1/packages/include')).resolve()
    common = REPO/'indra/llcommon'
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='window-admission-') as name:
        work = Path(name)
        extract(work)
        exe = work/'admission.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo','/std:c++17','/W4','/WX','/wd4191','/EHsc','/O2','/I'+name,
                     '/I'+str(common),'/external:I'+str(inc),'/external:W0','/Fe:'+str(exe)]
            libs = ['user32.lib','gdi32.lib','opengl32.lib']
        else:
            flags = ['-std=c++17','-Wall','-Wextra','-Werror','-Wno-cast-function-type','-O2',
                     '-I',name,'-I',common,'-isystem',str(inc),'-o',exe]
            libs = ['-luser32','-lgdi32','-lopengl32']
        subprocess.run([cc,*flags,HERE/'window_admission.cpp',*libs], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=60)


if __name__ == '__main__':
    main()
