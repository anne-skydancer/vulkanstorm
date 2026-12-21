# SPDX-License-Identifier: GPL-3.0-or-later
"""Check shared-context activation and queue lifetime against the checkout."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
TEMP = REPO/'.fixture-tmp'


def extract(work):
    def read(name):
        return (REPO/'indra'/name).read_text(encoding='utf-8-sig')

    def section(source, start, end=None):
        pos = source.index(start)
        stop = source.index(end, pos) if end else len(source)
        return source[:source.index('*/')+2]+'\n'+source[pos:stop]

    image = read('llrender/llimagegl.cpp')
    pool = read('llcommon/threadpool.cpp')
    # Reuse the standalone geometry test's private core context.
    context = (HERE / 'vertex_upload.cpp').read_text(encoding='utf-8-sig')
    sources = {
        'context': context[:context.index('} // namespace render::gl46')] + '}\n',
        'schedule': section(read('newview/llviewertexture.cpp'),
                            'void LLViewerFetchedTexture::scheduleCreateTexture()',
                            '// Call with 0,0 to turn this feature off.'),
        'singleton': section(read('llcommon/llsingleton.h'), 'template<class T>\nclass LLSimpleton', '#ifdef LL_WINDOWS'),
        'thread': section(read('llrender/llimagegl.h'), 'class LLImageGLThread :', '#endif // LL_LLIMAGEGL_H'),
        'start': section(pool, 'void LL::ThreadPoolBase::start()', 'if (!mAutomaticShutdown)')+'}\n',
        'join': section(pool, 'void LL::ThreadPoolBase::close()', 'void LL::ThreadPoolBase::run(const std::string&'),
        'windows': section(read('llwindow/llwindowwin32.cpp'), 'void LLWindowWin32::makeContextCurrent(',
                           'void LLWindowWin32::toggleVSync('),
        'sdl': section(read('llwindow/llwindowsdl2.cpp'), 'void* LLWindowSDL::createSharedContext()',
                       'void LLWindowSDL::toggleVSync('),
        'init': section(image, 'void LLImageGL::initClass(', 'void LLImageGL::allocateConversionBuffer('),
        'cleanup': section(image, 'void LLImageGL::cleanupClass(', 'S32 LLImageGL::dataFormatBits('),
        'worker': section(image, 'LLImageGLThread::LLImageGLThread('),
    }
    for name, text in sources.items():
        (work/(name+'.inc')).write_text(text, encoding='utf-8')
    for file, gate in [('llviewertexture', 'Textures'), ('llviewermedia', 'Media')]:
        read('newview/'+file+'.cpp').index('LLImageGLThread::sEnabled'+gate+' ? mMainQueue.lock() : nullptr')
    read('llrender/llvertexbuffer.cpp').index('#define ENABLE_GL_WORK_QUEUE 0')


def main():
    TEMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    inc = Path(env.get('RENDER_GL_INCLUDE', REPO/'build-vc180-64/packages/include')).resolve()
    common = REPO/'indra/llcommon'
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='upload-context-') as name:
        work = Path(name)
        extract(work)
        exe = work/'upload.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        msvc = Path(cc).stem.lower() in ('cl', 'clang-cl')
        if msvc:
            flags = ['/nologo','/std:c++17','/W4','/WX','/wd4191','/EHsc','/O2','/I'+name,
                     '/I'+str(common),'/external:I'+str(inc),'/external:W0','/Fe:'+str(exe)]
            libs = ['user32.lib','gdi32.lib','opengl32.lib']
        else:
            flags = ['-std=c++17','-Wall','-Wextra','-Werror','-Wno-cast-function-type','-O2',
                     '-I',name,'-I',common,'-isystem',str(inc),'-o',exe]
            libs = ['-luser32','-lgdi32','-lopengl32']
        def compile_run(source, extra):
            subprocess.run([cc, *flags, HERE/source, *extra], check=True, cwd=work, env=env)
            subprocess.run([exe], check=True, cwd=work, env=env, timeout=60)

        for thread_check in ('0', '1'):
            define = ('/D' if msvc else '-D') + 'LL_IMAGEGL_THREAD_CHECK=' + thread_check
            compile_run('upload_post.cpp', [define])
        if os.name == 'nt':
            compile_run('upload_context.cpp', libs)


if __name__ == '__main__':
    main()
