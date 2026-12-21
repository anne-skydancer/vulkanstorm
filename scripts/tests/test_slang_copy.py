# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual screen program selection at startup, failure and shader reload."""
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
namespace LLShaderMgr { enum { DIFFUSE_MAP, DEFERRED_DEPTH, DEFERRED_DIFFUSE, DEFERRED_EMISSIVE }; }
namespace LLRender { bool sGLCoreProfile = true; }
struct { float mGLVersion = 4.6f; } gGLManager;
struct LLGLSLShader
{
    std::string mName;
    std::vector<std::pair<std::string, unsigned>> mShaderFiles;
    struct { bool attachNothing = false; } mFeatures;
    int mShaderLevel = 0, attempts = 0, position = 0, mActiveTextureChannels = 0;
    int units[4] = {-1, -1, -1, -1};
    bool generated_ok = true, original_ok = true, copy_depth = false;
    void clearPermutations() { copy_depth = false; }
    void addPermutation(std::string key, std::string value) {
        assert(key == "COPY_DEPTH" && value == "1");
        copy_depth = true;
    }
    int getAttribLocation(int) { return position; }
    int getTextureChannel(int unit) { assert(unit >= 0 && unit < 4); return units[unit]; }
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
        assert(mShaderLevel == 2);
        return original_ok;
    }
};
'''

CHECKS = r'''
void exercise(const llscreen::Program& program, std::string entry, std::string base, int first,
              int second = -1, bool depth = false) {
    LLGLSLShader shader;
    const int count = second < 0 ? 1 : 2;
    shader.mActiveTextureChannels = count;
    shader.units[first] = 0;
    if (second >= 0) shader.units[second] = 1;
    auto check = [&](bool generated, int attempts) {
        shader.attempts = 0;
        assert(loadScreenShader(shader, 2, program));
        assert(shader.attempts == attempts && shader.mFeatures.attachNothing == generated);
        assert(shader.copy_depth == (depth && !generated));
        if (generated) {
            assert(shader.mShaderFiles[1].first == "slang/" + entry + ".glsl");
        } else {
            assert(shader.mShaderFiles[0].first == "interface/" + base + "V.glsl");
            assert(shader.mShaderFiles[1].first == "interface/" + base + "F.glsl");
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
    shader.units[first] = -1;
    check(false, 2);
    shader.units[first] = 0;
    shader.mActiveTextureChannels = count + 1;
    check(false, 2);
    shader.mActiveTextureChannels = count;
    if (second >= 0) {
        shader.units[second] = -1;
        check(false, 2);
        shader.units[second] = 0;
        check(false, 2);
        shader.units[first] = 1;
        check(true, 1); // the viewer can remap both units
    } else if (entry == "copyColor") {
        shader.units[first] = 1;
        check(false, 2); // downsampling always binds unit zero
    }
    shader.generated_ok = shader.original_ok = false;
    assert(!loadScreenShader(shader, 2, program));
}
int main() {
    using namespace LLShaderMgr;
    exercise(llscreen::copyColor, "copyColor", "copy", DIFFUSE_MAP);
    exercise(llscreen::copyDepth, "copyDepth", "copy", DIFFUSE_MAP, DEFERRED_DEPTH, true);
    exercise(llscreen::glowCombine, "glowCombine", "glowcombine", DEFERRED_DIFFUSE, DEFERRED_EMISSIVE);
    exercise(llscreen::glowLuma, "glowLuma", "glowcombineFXAA", DEFERRED_DIFFUSE);
}
'''


class ScreenProgramTest(unittest.TestCase):
    def test_reload_and_fallback(self):
        manager = (VIEWER / 'llviewershadermgr.cpp').read_text(encoding='utf-8-sig')
        start = manager.index('static bool loadScreenShader(')
        code = manager[start:manager.index('bool LLViewerShaderMgr::loadShadersInterface()', start)]
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'select.cpp'
            path.write_text(STUBS + '#include "llslangscreen.inl"\n' + code + CHECKS, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, path, '-o', exe],
                           check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=30, capture_output=True)


if __name__ == '__main__':
    unittest.main()
