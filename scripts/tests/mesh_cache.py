# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's mesh cache operations and run them against temporary files."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
INDRA = REPO / 'indra'


def extract(work):
    def sections(filename, *ranges):
        path = INDRA / filename
        source = path.read_text(encoding='utf-8-sig')
        result = source[:source.index('*/') + 2] + '\n'
        for first, stop in ranges:
            start = source.index(first)
            end = source.index(stop, start)
            line = source.count('\n', 0, start) + 1
            result += f'#line {line} "{path.as_posix()}"\n' + source[start:end] + '\n'
        return result

    header = 'newview/llmeshrepository.h'
    source = 'newview/llmeshrepository.cpp'
    model = sections('llprimitive/llmodel.h', ('        LOD_IMPOSTOR = 0,', '\n    };'))
    defs = sections(source, ('constexpr U32 CACHE_PREAMBLE_VERSION', '\n\n'),
                    ('constexpr S32 MAX_MESH_VERSION', '\n'))
    fields = sections(header, ('    enum EDiskCacheFlags', '    // <FS:Ansariel> DAE export'))
    interface = sections(header, ('    typedef std::unordered_map<LLUUID, LLMeshHeader>', '\n\n'),
                         ('// Mesh cache operations', '// End mesh cache operations'))
    methods = sections(source, ('namespace mesh_cache', 'LLMeshRepoThread::LLMeshRepoThread()'))
    # LLFileSystem::read returns true even for short reads. Use the actual path and byte counts.
    reads = sections('llfilesystem/llfilesystem.cpp',
                     ('bool LLFileSystem::read(', 'bool LLFileSystem::eof('),
                     ('bool LLFileSystem::seek(', 'S32 LLFileSystem::getSize('))
    for name, body in [('model', model), ('definitions', defs), ('fields', fields), ('interface', interface),
                       ('methods', methods), ('reads', reads)]:
        (work / f'{name}.inc').write_text(body, encoding='utf-8')


def main():
    scratch = REPO / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='mesh-cache-') as name:
        work = Path(name)
        extract(work)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        exe = work / 'mesh_cache.exe'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX', '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-pthread', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'mesh_cache.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=45)


if __name__ == '__main__':
    main()
