# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay the private November face stream through the viewer tangent repair.

The corpus stays local. Verify the input and the complete output including
face order, indices, positions, UVs, handedness and packed skin weights.
Pass the original sample.bin as the sole argument.
"""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import mesh_submission


RAW = 'f38506d4168bd3e2f081b9df9d799e24c075804dceea342b1687f8649c186719'
REPAIRED = '6aad77ea3291cb4b5ecbdd351a785160bb7a09fc6488da39d6cae77769b62fdb'

DRIVER = r'''
#include <array>
#include <cstring>
#include <fstream>

int main()
{
    std::ifstream input("raw.bin", std::ios::binary);
    std::ofstream output("actual.bin", std::ios::binary);
    auto copy = [&](void* data, std::size_t n)
    {
        input.read(static_cast<char*>(data), n);
        assert(input);
        output.write(static_cast<char*>(data), n);
    };
    U32 header[13];
    copy(header, sizeof header);
    assert(header[0] == 20261120 && header[1] == 2000);
    unsigned repaired = 0, weighted = 0, changed = 0;
    for (U32 f = 0; f < header[1]; ++f)
    {
        U32 key[6];
        copy(key, sizeof key);
        const auto rigged = key[3];
        const auto vertices = key[4];
        const auto indices = key[5];
        const auto stride = (rigged ? 16 : 12) * sizeof(float);
        bool repairedFace = false;
        for (U32 i = 0; i < vertices; ++i)
        {
            std::array<float, 16> vertex{};
            input.read(reinterpret_cast<char*>(vertex.data()), stride);
            assert(input);
            if (!std::isfinite(vertex[6]) || !std::isfinite(vertex[7]) || !std::isfinite(vertex[8]))
            {
                LLVector4a normal, tangent;
                normal.set(vertex[3], vertex[4], vertex[5]);
                tangent.set(vertex[6], vertex[7], vertex[8]);
                normalizeMeshTangent(tangent, normal);
                std::memcpy(&vertex[6], tangent.getF32ptr(), 3 * sizeof(float));
                ++changed;
                repairedFace = true;
            }
            output.write(reinterpret_cast<const char*>(vertex.data()), stride);
        }
        std::vector<std::uint16_t> elements(indices);
        copy(elements.data(), elements.size() * sizeof(elements[0]));
        for (auto index : elements) assert(index < vertices);
        repaired += repairedFace;
        weighted += repairedFace && rigged;
    }
    assert(input.peek() == EOF && output);
    assert(repaired == 29 && weighted == 4 && changed == 101);
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sample', type=Path)
    path = parser.parse_args().sample
    if sha256(path.read_bytes()).hexdigest() != RAW:
        raise ValueError('Expected the original pinned November face stream')
    scratch = mesh_submission.SCRATCH
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='mesh-corpus-') as name:
        work = Path(name)
        mesh_submission.extract(work)
        fixture = (mesh_submission.HERE / 'mesh_submission.cpp').read_text(encoding='utf-8')
        source = work / 'replay.cpp'
        source.write_text(fixture[:fixture.index('struct Texture {')] + DRIVER, encoding='utf-8')
        shutil.copyfile(path, work / 'raw.bin')
        exe = work / 'replay.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            args = ['/nologo', '/std:c++17', '/O2', '/fp:precise', '/EHsc', '/W4', '/WX', '/Fe:' + str(exe)]
        else:
            args = ['-std=c++17', '-O2', '-ffp-contract=off', '-Wall', '-Wextra', '-Werror', '-o', exe]
        subprocess.run([cc, *args, source], cwd=work, env=env, check=True, timeout=90)
        subprocess.run([exe], cwd=work, env=env, check=True, timeout=60)
        if sha256((work / 'actual.bin').read_bytes()).hexdigest() != REPAIRED:
            raise ValueError('Replayed stream differs from the production reference')
        print('PASS 2,000 faces, 29 repairs including four rigged faces, 101 directions, full stream identical')


if __name__ == '__main__':
    main()
