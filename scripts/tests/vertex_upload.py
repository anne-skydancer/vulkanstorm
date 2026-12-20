# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise viewer geometry uploads, device admission and submission on a private WGL context."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
TEMP = REPO/'.fixture-tmp'


def extract(work):
    base = REPO/'indra/llrender'
    header = (base/'llvertexbuffer.h').read_text(encoding='utf-8-sig')
    source = (base/'llvertexbuffer.cpp').read_text(encoding='utf-8-sig')

    # Use the complete production implementation below its viewer includes.
    # vertex_owner.h supplies the viewer globals and real WGL dispatch.
    owner = (base/'llgeometrydevice.cpp').read_text(encoding='utf-8-sig')
    (work/'device.inc').write_text(owner[owner.index('namespace llgeometry\n{'):], encoding='utf-8')

    def write(name, text, sections):
        body = text[:text.index('*/')+2]+'\n'
        for start, stop in sections:
            pos = text.index(start)
            body += text[pos:text.index(stop, pos)]+'\n'
        (work/name).write_text(body, encoding='utf-8')

    write('layout.inc', header, [
        ('struct ElementSource', '// Display owner only'),
        ('const llmesh::Volume* volume()', '// map for data access'),
        ('struct MappedRegion', 'LLVertexBuffer(const LLVertexBuffer&'),
        ('enum AttributeType {', '\nprotected:'),
    ])
    write('viewer.inc', source, [
        ('U32 nhpo2(U32 v)', '//which power of 2'),
        ('class LLVBOPool', '// VBO Pool for Apple GPUs'),
        ('namespace { inline bool has_gl46_vao(); }', 'void LLVertexBufferData::drawWithMatrix'),
        ('// Only the admitted display thread', '//static\nvoid LLVertexBuffer::drawArrays('),
        ('void llmesh::discardBindings(', '//static\nvoid LLVertexBuffer::cleanupClass'),
        ('struct CompareMappedRegion', '#define ENABLE_GL_WORK_QUEUE'),
        ('const U32 LLVertexBuffer::sTypeSize[', 'static const std::string vb_type_name'),
        ('void LLVertexBuffer::drawRangeFast(', 'void LLVertexBuffer::draw(U32 mode'),
        ('U32 LLVertexBuffer::calcOffsets(', '//static\nU32 LLVertexBuffer::calcVertexSize'),
        ('U32 LLVertexBuffer::calcVertexSize(', '// protected, use unref()'),
        ('void LLVertexBuffer::genBuffer(', 'namespace\n{\n// Ranges are inclusive.'),
        ('static std::vector<LLVertexBuffer*> sMappedBuffers;', '//static\nU32 LLVertexBuffer::calcOffsets'),
        ('namespace\n{\n// Ranges are inclusive.', 'template <class T,LLVertexBuffer::AttributeType'),
        ('void LLVertexBuffer::setBuffer()', 'void LLVertexBuffer::setPositionData(const LLVector4a* data)'),
        ('void LLVertexBuffer::setIndexData(const U16* data)', 'void LLVertexBuffer::setNormalData(const LLVector4a* data, U32 offset'),
    ])


def main():
    TEMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    inc = Path(env.get('RENDER_GL_INCLUDE', REPO/'build-vc180-64/packages/include')).resolve()
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='vertex-upload-') as name:
        work = Path(name)
        extract(work)
        exe = work/'upload.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo','/std:c++17','/W4','/WX','/wd4191','/wd4296','/EHsc','/O2','/I'+name,
                     '/external:I'+str(inc),'/external:W0','/Fe:'+str(exe)]
            libs = ['user32.lib','gdi32.lib','opengl32.lib']
        else:
            flags = ['-std=c++17','-Wall','-Wextra','-Werror','-Wno-cast-function-type','-Wno-type-limits','-O2',
                     '-I',name,'-isystem',str(inc),'-o',exe]
            libs = ['-luser32','-lgdi32','-lopengl32']
        subprocess.run([cc,*flags,HERE/'vertex_upload.cpp',*libs], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=60)


if __name__ == '__main__':
    main()
