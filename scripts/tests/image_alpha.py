# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the checkout's LLImageGL alpha and publication methods without a GL context.

The fixture supplies texture storage, upload success and the display handoff.
Driver uploads, fences and the viewer's work queue still need an integration run.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
TEMP = ROOT / '.fixture-tmp'


def extract(work):
    base = ROOT / 'indra/llrender/llimagegl'
    header = base.with_suffix('.h').read_text(encoding='utf-8-sig')
    source = base.with_suffix('.cpp').read_text(encoding='utf-8-sig')

    def single_line(prefix):
        matches = [line for line in header.splitlines() if line.strip().startswith(prefix)]
        if len(matches) != 1:
            raise ValueError(f'Expected one LLImageGL declaration for {prefix}')
        return matches[0]

    def method(signature):
        # LLImageGL definitions end with a closing brace in column one.
        start = source.index('\n' + signature) + 1
        return source[start:source.index('\n}', start) + 2]

    methods = [
        'AlphaCoverage analyzeAlpha(', 'void publishAlphaCoverage(',
        'AlphaCoverage publishedAlphaCoverage(', 'bool hasKnownAlphaCoverage(',
        'bool isFullyTransparent(', 'bool setImage(const U8*', 'void syncTexName(',
        'bool setSubImageFromFrameBuffer(', 'void destroyGLTexture(',
    ]
    members = ['enum class AlphaCoverage ', 'std::atomic<U64> mPublishedAlpha',
               'std::atomic<U64> mContentRevision',
               'void invalidateAlphaCoverage(', 'void setDiscardLevel(', 'void setTexName(']
    declarations = [single_line(item) for item in members + methods]
    definitions = []
    for item in methods:
        result, signature = item.split(' ', 1)
        if result == 'AlphaCoverage':
            result = 'LLImageGL::AlphaCoverage'
        definitions.append(method(f'{result} LLImageGL::{signature}'))
    for name, text, parts in [('members', header, declarations), ('methods', source, definitions)]:
        notice = text[:text.index('*/') + 2]
        (work / f'{name}.inc').write_text('\n'.join([notice, *parts]), encoding='utf-8')


FIXTURE = r"""// SPDX-License-Identifier: GPL-3.0-or-later
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <thread>
#include <utility>
#include <vector>

#define LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE ((void)0)
#define llassert assert
using U8=std::uint8_t;
using S32=std::int32_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
using S64Bytes=std::int64_t;
using GLubyte=U8;
using LLGLuint=U32;
using GLuint=U32;
enum { GL_RGBA=1, GL_SRGB_ALPHA, GL_RGBA8, GL_SRGB8_ALPHA8, GL_TEXTURE_2D, GL_UNSIGNED_BYTE };
const auto display=std::this_thread::get_id();
bool on_main_thread() { return std::this_thread::get_id()==display; }
void stop_glerror() {}
void glCopyTexSubImage2D(int,int,int,int,int,int,int,int) {}
struct BindStub
{
    BindStub* getTexUnit(int) { return this; }
    bool bind(void*,bool,bool) { return true; }
} gGL;

struct LLImageGL
{
    #include "members.inc"
    bool sSkipAnalyzeAlpha=false, mNeedsAlphaAndPickMask=true, mIsMask=false;
    bool sCompressTextures=false, mAllowCompression=true, mExternalTexture=false;
    int mAlphaStride=4, mAlphaOffset=3, mComponents=4, mCurrentDiscardLevel=1;
    int mFormatType=GL_UNSIGNED_BYTE, mFormatPrimary=GL_RGBA, mFormatInternal=GL_RGBA8;
    int mTarget=GL_TEXTURE_2D;
    LLGLuint mTexName=0;
    S64Bytes mTextureMemory=0;
    bool mGLTextureCreated=false, uploadSucceeds=true;
    static void deleteTextures(int,const LLGLuint*) {}
    void checkActiveThread() {}
    bool uploadImage(const U8* data,bool,S32,AlphaCoverage& result)
    {
        result=analyzeAlpha(data,2,2);
        return uploadSucceeds;
    }
};
#include "methods.inc"

int main()
{
    using C=LLImageGL::AlphaCoverage;
    LLImageGL image;
    const auto unknown=[&] { assert(!image.hasKnownAlphaCoverage() && !image.isFullyTransparent()); };
    unknown();
    for (const auto& dims : {std::pair{1u,1u}, {1u,8u}, {8u,1u}, {2u,2u}, {8u,16u}})
    {
        std::vector<U8> raw(4*dims.first*dims.second,255);
        const auto scan=[&] { return image.analyzeAlpha(raw.data(),dims.first,dims.second); };
        assert(scan()==C::HasNonzero && image.mIsMask);
        for (unsigned i=3;i<raw.size();i+=4) raw[i]=0;
        assert(scan()==C::AllZero && image.mIsMask);
        for (unsigned i=3;i<raw.size();i+=4)
        {
            for (unsigned a=1;a<256;++a)
            {
                raw[i]=U8(a);
                assert(scan()==C::HasNonzero);
            }
            raw[i]=0;
        }
    }
    // Each of 2^24 pixels contributes 128 twice. The legacy U32 sum wraps to zero.
    std::vector<U8> wrapped(4096u*4096u*4u,128);
    assert(image.analyzeAlpha(wrapped.data(),4096,4096)==C::HasNonzero);

    U8 raw[16]{};
    const auto scan=[&] { return image.analyzeAlpha(raw,2,2); };
    const auto name=std::numeric_limits<LLGLuint>::max();
    image.setTexName(name);
    image.publishAlphaCoverage(name,scan());
    assert(image.isFullyTransparent() && image.hasKnownAlphaCoverage());
    C next=C::Unknown;
    std::thread worker([&] {
        image.mCurrentDiscardLevel=0;
        raw[15]=1;
        next=scan();
        raw[15]=0;
    });
    for (int i=0;i<10000;++i) assert(image.isFullyTransparent());
    worker.join();
    assert(image.isFullyTransparent());
    image.syncTexName(3);
    unknown();
    image.publishAlphaCoverage(3,next);
    assert(image.hasKnownAlphaCoverage() && !image.isFullyTransparent());
    image.publishAlphaCoverage(4,C::AllZero);
    unknown();
    image.publishAlphaCoverage(3,C::AllZero);
    image.mTexName=6;
    unknown();
    image.setTexName(3);
    unknown();

    const auto fill=[&] { assert(image.setImage(raw,false,3) && image.isFullyTransparent()); };
    fill();
    image.setDiscardLevel(1);
    unknown();
    fill();
    assert(image.setSubImageFromFrameBuffer(0,0,0,0,1,1));
    unknown();
    fill();
    image.uploadSucceeds=false;
    assert(!image.setImage(raw));
    unknown();
    image.uploadSucceeds=true;
    assert(image.setImage(raw,false,4));
    unknown();
    fill();
    image.destroyGLTexture();
    unknown();
    image.publishAlphaCoverage(0,C::AllZero);
    unknown();

    assert(image.analyzeAlpha(nullptr,2,2)==C::Unknown);
    assert(image.analyzeAlpha(raw,0,1)==C::Unknown);
    for (bool* flag : {&image.sSkipAnalyzeAlpha,&image.sCompressTextures,&image.mExternalTexture})
    {
        *flag=true;
        assert(scan()==C::Unknown);
        *flag=false;
    }
    image.mNeedsAlphaAndPickMask=false;
    assert(scan()==C::Unknown);
    image.mNeedsAlphaAndPickMask=true;
    image.mComponents=3;
    assert(scan()==C::Unknown);
    image.mComponents=4;
    image.mFormatPrimary=GL_SRGB_ALPHA;
    image.mFormatInternal=GL_SRGB8_ALPHA8;
    assert(scan()==C::AllZero);
    image.mFormatInternal=0;
    assert(scan()==C::Unknown);
    std::cout << "LLImageGL alpha coverage and publication PASS\n";
}
"""


def main():
    compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or shutil.which('clang++')
    if not compiler:
        raise SystemExit('A C++17 compiler is required')
    TEMP.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='image-alpha-') as name:
        work = Path(name)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        extract(work)
        (work / 'test.cpp').write_text(FIXTURE, encoding='utf-8')
        exe = work / ('test.exe' if os.name == 'nt' else 'test')
        if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
            args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/O2', 'test.cpp', '/Fe:' + str(exe)]
        else:
            args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-pedantic',
                    '-O2', '-pthread', 'test.cpp', '-o', exe]
        subprocess.run([compiler, *args], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=60)


if __name__ == '__main__':
    main()
