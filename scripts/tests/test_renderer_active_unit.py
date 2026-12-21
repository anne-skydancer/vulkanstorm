# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep active-unit elision independent of texture lifetime and sampling state."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
TEMP = ROOT / '.fixture-tmp'

HOST = r'''
#include <cassert>
using S32 = int;
constexpr int GL_TEXTURE0 = 8, sGLTextureType[] = {7};
#define LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE(name)
struct State { unsigned mCurrTextureUnitIndex{}; bool mDirty{}; };
thread_local State gGL;
int active = 0, selections = 0, binds = 0, address = 0, filter = 0;
int images[2]{};
void glActiveTexture(int index) { active = index - GL_TEXTURE0; ++selections; }
void glBindTexture(int target, int name) { assert(target == 7); images[active] = name; ++binds; }
struct LLImageGL {
    int name, updates = 0, mAddressMode = 5, mFilterOption = 3;
    bool mHasMipMaps = true, mTexOptionsDirty = true;
    int getTexName() { return name; }
    int getTarget() { return 0; }
    void forceUpdateBindStats() { ++updates; }
};
struct LLTexture {
    LLImageGL image;
    int used = 0, forced = 0;
    LLImageGL* getGLTexture() { return &image; }
    void setActive() { ++used; }
    void forceImmediateUpdate() { ++forced; }
    void bindDefaultImage(int index);
};
struct LLTexUnit {
    int mIndex, mCurrTexture = 0, mCurrTexType = 0;
    bool mHasMipMaps = false;
    void bindFast(LLTexture*);
    void setTextureAddressModeFast(int x, int) { address += x; }
    void setTextureFilteringOptionFast(int x, int) { filter += x; }
} units[] = {{0}, {1}};
void LLTexture::bindDefaultImage(int index) { units[index].mCurrTexture = 77; }
'''
CHECKS = r'''
int main() {
    LLTexture a{{32}}, b{{42}}, empty{{0}};
    units[0].bindFast(&a);
    assert(selections == 0 && address == 5 && filter == 3 && units[0].mHasMipMaps);
    images[0] = 0; // delete, followed by driver reuse of the same name
    units[0].bindFast(&a);
    assert(images[0] == 32 && binds == 2 && selections == 0 && a.used == 2);
    assert(address == 5 && filter == 3);
    units[1].bindFast(&b);
    units[0].bindFast(&a);
    assert(images[0] == 32 && images[1] == 42 && selections == 2 && active == 0);
    active = 1;
    gGL.mDirty = true;
    a.image.mTexOptionsDirty = true;
    units[0].bindFast(&a);
    assert(active == 0 && selections == 3 && address == 15 && filter == 9);
    gGL.mDirty = false;
    units[0].bindFast(&empty);
    assert(images[0] == 77 && empty.forced == 1 && empty.image.updates == 1 && binds == 6);
}
'''


class ActiveUnits(unittest.TestCase):
    def test_exact_fast_binds(self):
        cpp = (ROOT / 'indra/llrender/llrender.cpp').read_text(encoding='utf-8-sig')
        body = cpp[cpp.index('void LLTexUnit::bindFast('):cpp.index('bool LLTexUnit::bind(LLTexture*')]
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as folder:
            source = Path(folder) / 'active.cpp'
            source.write_text(HOST + body + CHECKS, encoding='utf-8')
            exe = source.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', source, '-o', exe],
                           env=env, check=True, timeout=120)
            subprocess.run([exe], check=True, env=env, timeout=30)


if __name__ == '__main__':
    unittest.main()
