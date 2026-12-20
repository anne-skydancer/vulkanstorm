# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual copy program selection at startup, failure and shader reload."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'
STUBS = r'''
#include <cassert>
#include <iostream>
#include <string>
#include <utility>
#include <vector>
#define LL_WARNS(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define LL_ENDL std::endl
using S32 = int;
enum { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
namespace LLVertexBuffer { enum { TYPE_VERTEX }; }
namespace LLShaderMgr { enum { DIFFUSE_MAP, DEFERRED_DEPTH }; }
namespace LLRender { bool sGLCoreProfile = true; }
struct { float mGLVersion = 4.6f; } gGLManager;
struct LLGLSLShader
{
    std::string mName;
    std::vector<std::pair<std::string, unsigned>> mShaderFiles;
    struct { bool attachNothing = false; } mFeatures;
    int mShaderLevel = 0, attempts = 0, position = 0, diffuse = 0, depth = -1;
    bool generated_ok = true, original_ok = true, copy_depth = false;
    void clearPermutations() { copy_depth = false; }
    void addPermutation(std::string key, std::string value) {
        assert(key == "COPY_DEPTH" && value == "1");
        copy_depth = true;
    }
    int getAttribLocation(int) { return position; }
    int getTextureChannel(int unit) { return unit == LLShaderMgr::DIFFUSE_MAP ? diffuse : depth; }
    bool createShader() {
        ++attempts;
        assert(mShaderFiles.size() == 2 && mShaderFiles[0].second == GL_VERTEX_SHADER &&
               mShaderFiles[1].second == GL_FRAGMENT_SHADER);
        if (mFeatures.attachNothing) {
            assert(mShaderLevel == 1 && !copy_depth);
            assert(mShaderFiles[0].first == "slang/copyVertex.glsl");
            if (!generated_ok) mShaderLevel = 0; // the linker's last retry
            return generated_ok;
        }
        assert(mShaderLevel == 2 && mShaderFiles[0].first == "interface/copyV.glsl" &&
               mShaderFiles[1].first == "interface/copyF.glsl");
        return original_ok;
    }
};
'''

CHECKS = r'''
int main() {
    for (bool depth : {false, true}) {
        LLGLSLShader shader;
        shader.depth = depth ? 1 : -1;
        auto check = [&](bool generated, int attempts) {
            shader.attempts = 0;
            assert(loadCopyShader(shader, 2, depth));
            assert(shader.attempts == attempts && shader.mFeatures.attachNothing == generated);
            assert(shader.copy_depth == (depth && !generated));
            if (generated) {
                assert(shader.mShaderFiles[1].first == (depth ? "slang/copyDepth.glsl" : "slang/copyColor.glsl"));
            }
        };
        LLRender::sGLCoreProfile = false;
        check(false, 1);
        LLRender::sGLCoreProfile = true;
        gGLManager.mGLVersion = 4.5f;
        check(false, 1);
        gGLManager.mGLVersion = 4.6f;
        check(true, 1);
        shader.generated_ok = false;
        check(false, 2);
        shader.generated_ok = true;
        check(true, 1);
        shader.position = -1;
        check(false, 2);
        shader.position = 0;
        shader.diffuse = -1;
        check(false, 2);
        shader.diffuse = 1;
        check(false, 2); // missing unit zero or aliasing depth
        if (depth) {
            shader.depth = 0;
            check(true, 1);
            shader.depth = -1;
            check(false, 2);
        }
        shader.generated_ok = shader.original_ok = false;
        assert(!loadCopyShader(shader, 2, depth));
    }
}
'''


class CopyProgramTest(unittest.TestCase):
    def test_reload_and_fallback(self):
        manager = (VIEWER / 'llviewershadermgr.cpp').read_text(encoding='utf-8-sig')
        start = manager.index('static bool loadCopyShader(')
        code = manager[start:manager.index('bool LLViewerShaderMgr::loadShadersInterface()', start)]
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'select.cpp'
            path.write_text(STUBS + code + CHECKS, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', path, '-o', exe],
                           check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=30, capture_output=True)


if __name__ == '__main__':
    unittest.main()
