# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the checkout's vertex uploads and draw binding against a hidden WGL context."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
TEMP = REPO/'.fixture-tmp/m01'


def extract(work):
    base = REPO/'indra/llrender'
    header = (base/'llvertexbuffer.h').read_text(encoding='utf-8-sig')
    source = (base/'llvertexbuffer.cpp').read_text(encoding='utf-8-sig')

    def write(name, text, sections):
        body = text[:text.index('*/')+2]+'\n'
        for start, stop in sections:
            pos = text.index(start)
            body += text[pos:text.index(stop, pos)]+'\n'
        (work/name).write_text(body, encoding='utf-8')

    write('layout.inc', header, [
        ('struct MappedRegion', 'LLVertexBuffer(const LLVertexBuffer&'),
        ('enum AttributeType {', '\nprotected:'),
    ])
    write('viewer.inc', source, [
        ('namespace\n{\n    llriggedrevision::detail::Table<>', '//Next Highest Power'),
        ('struct CompareMappedRegion', '#define ENABLE_GL_WORK_QUEUE'),
        ('const U32 LLVertexBuffer::sTypeSize[', 'static const std::string vb_type_name'),
        ('void LLVertexBuffer::drawRangeFast(', '// <Vulkanstorm> OpenGL 4.6 Multi-Draw Indirect'),
        ('U32 LLVertexBuffer::calcOffsets(', '//static\nU32 LLVertexBuffer::calcVertexSize'),
        ('U64 LLVertexBuffer::publishedRevision()', 'bool LLVertexBuffer::createGLBuffer('),
        ('static std::vector<LLVertexBuffer*> sMappedBuffers;', '//static\nU32 LLVertexBuffer::calcOffsets'),
        ('namespace\n{\n// Ranges are inclusive.', 'template <class T,LLVertexBuffer::AttributeType'),
        ('void LLVertexBuffer::setBuffer()', 'void LLVertexBuffer::setPositionData(const LLVector4a* data)'),
        ('void LLVertexBuffer::setIndexData(const U16* data)', 'void LLVertexBuffer::setNormalData(const LLVector4a* data, U32 offset'),
    ])


def main():
    TEMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    inc = Path(env.get('RENDER_GL_INCLUDE', REPO/'build-vc180-m1/packages/include')).resolve()
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='vertex-upload-') as name:
        work = Path(name)
        extract(work)
        exe = work/'upload.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo','/std:c++17','/W4','/WX','/wd4191','/EHsc','/O2','/I'+name,
                     '/external:I'+str(inc),'/external:W0','/Fe:'+str(exe)]
            libs = ['user32.lib','gdi32.lib','opengl32.lib']
        else:
            flags = ['-std=c++17','-Wall','-Wextra','-Werror','-Wno-cast-function-type','-O2',
                     '-I',name,'-isystem',str(inc),'-o',exe]
            libs = ['-luser32','-lgdi32','-lopengl32']
        subprocess.run([cc,*flags,HERE/'vertex_upload.cpp',*libs], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=60)


if __name__ == '__main__':
    main()
