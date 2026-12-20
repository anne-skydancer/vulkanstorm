// SPDX-License-Identifier: GPL-3.0-or-later
// Run with skin_palette_wait.py. Script GL responses deterministically, including
// errors a real GL driver cannot inject on demand. No GPU or account is required.
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <set>
#include <vector>

#define LL_WINDOWS 1
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR
#define LL_WARNS_ONCE(key) std::cerr
#define LL_ENDL std::endl
#define llassert(expr) assert(expr)
using U32=std::uint32_t;
using S32=std::int32_t;
using U64=std::uint64_t;
using GLenum=U32;
using GLuint=U32;
using GLuint64=U64;
using GLbitfield=U32;
using GLsizeiptr=std::ptrdiff_t;
using GLfloat=float;
using F32=float;
using GLsync=U32*;
enum : U32
{
    GL_MAP_WRITE_BIT=2, GL_MAP_PERSISTENT_BIT=64, GL_MAP_COHERENT_BIT=128,
    GL_SHADER_STORAGE_BUFFER=0x90D2, GL_SYNC_GPU_COMMANDS_COMPLETE=0x9117,
    GL_ALREADY_SIGNALED=0x911A, GL_TIMEOUT_EXPIRED, GL_CONDITION_SATISFIED, GL_WAIT_FAILED
};
struct { F32 mGLVersion=4.6f; } gGLManager;
constexpr S32 slice=1024*1024; // vec4s

// Keep the full shared mapping live so an early write is visible to the test.
std::vector<F32> backing;
std::set<GLsync> pending;
std::vector<U32> polled;
GLuint buffer{}, binding{}, allocations{}, serial{};
GLenum result=GL_ALREADY_SIGNALED;
bool failFence{}, failMap{};
auto glCreateBuffers=+[](int count, GLuint* out) {
    assert(count==1 && !buffer);
    *out=buffer=++allocations;
};
auto glNamedBufferStorage=+[](GLuint id, GLsizeiptr size, const void* src, GLbitfield flags) {
    assert(id==buffer && !src && size==3*slice*16);
    assert(flags==(GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT|GL_MAP_COHERENT_BIT));
    backing.assign(size/sizeof(F32), -1.f);
};
auto glMapNamedBufferRange=+[](GLuint id, GLsizeiptr start, GLsizeiptr size, GLbitfield) -> void* {
    assert(id==buffer && start==0 && size==3*slice*16);
    return failMap ? nullptr : backing.data();
};
auto glUnmapNamedBuffer=+[](GLuint id) { assert(id==buffer && !binding); };
auto glDeleteBuffers=+[](int count, const GLuint* ids) {
    assert(count==1 && *ids==buffer && !binding);
    buffer=0;
    backing.clear();
};
auto glBindBufferBase=+[](GLenum target, GLuint index, GLuint id) {
    assert(target==GL_SHADER_STORAGE_BUFFER && index==0 && (!id || id==buffer));
    binding=id;
};
auto glFenceSync=+[](GLenum condition, GLbitfield flags) -> GLsync {
    assert(condition==GL_SYNC_GPU_COMMANDS_COMPLETE && !flags && pending.size()<3);
    if (failFence) return nullptr;
    auto sync=new U32(++serial);
    pending.insert(sync);
    return sync;
};
auto glClientWaitSync=+[](GLsync sync, GLbitfield flags, GLuint64 timeout) {
    assert(pending.count(sync) && !flags && !timeout);
    polled.push_back(*sync);
    return result;
};
auto glDeleteSync=+[](GLsync sync) {
    const auto erased=pending.erase(sync);
    assert(erased==1);
    delete sync;
};

struct LLMeshSkinInfo { U64 mHash=7; };
struct LLVOAvatar
{
    struct MatrixPaletteCache
    {
        std::vector<int> mMatrixPalette;
        std::vector<F32> mGLMp;
        mutable U64 mSSBOEpoch=0;
        mutable S32 mSSBOOffset=-1;
    } cache;
    const MatrixPaletteCache& updateSkinInfoMatrixPalette(const LLMeshSkinInfo*) { return cache; }
    // LLVOAvatar::updateSkinInfoMatrixPalette invalidates the offset each new pose.
    void pose(U32 frame, U32 count=4)
    {
        cache.mSSBOEpoch=0;
        cache.mSSBOOffset=-1;
        cache.mMatrixPalette.resize(count);
        cache.mGLMp.resize(12*count);
        for (U32 i=0;i<12*count;++i) cache.mGLMp[i]=F32(frame*2048+i);
    }
};
struct LLShaderMgr { enum { SKIN_PALETTE_OFFSET=1 }; };
struct LLViewerShaderMgr { enum { AVATAR_MATRIX=2 }; };
struct LLGLSLShader
{
    enum { SSBO_SKIN_PALETTE=0 };
    inline static LLGLSLShader* sCurBoundShaderPtr{};
    S32 offset=-2;
    std::vector<F32> matrices;
    unsigned uniformCalls{};
    void uniform1i(U32 key, S32 value)
    {
        assert(key==LLShaderMgr::SKIN_PALETTE_OFFSET);
        offset=value;
    }
    void uniformMatrix3x4fv(U32 key, U32 count, bool transpose, const GLfloat* values)
    {
        assert(key==LLViewerShaderMgr::AVATAR_MATRIX && offset==-1 && !transpose);
        matrices.assign(values, values+12*count);
        ++uniformCalls;
    }
    void check(const LLVOAvatar& avatar, S32 expected) const
    {
        assert(offset==expected);
        const auto& pose=avatar.cache.mGLMp;
        if (offset<0) assert(matrices==pose);
        else
        {
            assert(buffer && binding==buffer && 4*offset+pose.size()<=backing.size());
            assert(std::equal(pose.begin(),pose.end(),backing.begin()+4*offset));
        }
    }
};
namespace llshadowreuse
{
    struct Draw
    {
        inline static Draw* current{};
        const void* palette{};
        LLGLSLShader* shader{};
    };
}
struct LLRenderPass
{
    static bool uploadMatrixPalette(LLVOAvatar*, const LLMeshSkinInfo*);
    static bool uploadMatrixPalette(LLVOAvatar*, const LLMeshSkinInfo*, const LLVOAvatar*&, U64&, bool&);
    static bool uploadMatrixPalette(LLVOAvatar*, const LLMeshSkinInfo*, const LLVOAvatar*&, U64&,
                                    const LLGLSLShader*&, bool&);
};
#include "llskinpalettessbo.cpp"
#include "caller.inc"

using Ring=LLSkinPaletteSSBO;
LLMeshSkinInfo skin;
LLGLSLShader mainPass, shadow;
LLVOAvatar avatar;

void draw(LLVOAvatar& a, S32 offset)
{
    LLGLSLShader::sCurBoundShaderPtr=&mainPass;
    const auto before=mainPass.uniformCalls;
    assert(LLRenderPass::uploadMatrixPalette(&a,&skin));
    mainPass.check(a,offset);
    assert(mainPass.uniformCalls==before+(offset<0));
}

void release()
{
    Ring::releaseGL();
    assert(!buffer && !binding && pending.empty() && backing.empty());
}

void firstThree()
{
    for (S32 i=0;i<3;++i)
    {
        avatar.pose(i+1);
        draw(avatar,i*slice);
        draw(avatar,i*slice);
        Ring::endFrame();
    }
    assert(pending.size()==3);
}

void busy()
{
    firstThree();
    const auto old=backing;
    result=GL_TIMEOUT_EXPIRED;
    for (U32 frame=4;frame<=5;++frame)
    {
        avatar.pose(frame);
        draw(avatar,-1);
        const LLVOAvatar* last=nullptr;
        U64 hash=0;
        bool skip=false;
        const LLGLSLShader* lastProgram=nullptr;
        llshadowreuse::Draw active;
        llshadowreuse::Draw::current=&active;
        // A second pass using the same avatar but another program still
        // needs this frame's uniform palette. Adjacent draws share it.
        for (auto program : {&mainPass,&shadow})
        {
            LLGLSLShader::sCurBoundShaderPtr=program;
            const auto before=program->uniformCalls;
            for (int j=0;j<20;++j)
                assert(LLRenderPass::uploadMatrixPalette(&avatar,&skin,last,hash,lastProgram,skip));
            program->check(avatar,-1);
            assert(active.palette==&avatar.cache && active.shader==program);
            assert(program->uniformCalls==before+1);
        }
        llshadowreuse::Draw::current=nullptr;
        Ring::endFrame();
        assert(pending.size()==3 && polled.size()==frame-3 && polled.back()==1);
        assert(backing==old);
    }
    for (auto status : {GL_CONDITION_SATISFIED, GL_ALREADY_SIGNALED})
    {
        result=status;
        avatar.pose(6+U32(polled.size()));
        draw(avatar,status==GL_CONDITION_SATISFIED ? 0 : slice);
        Ring::endFrame();
    }
    assert((polled==std::vector<U32>{1,1,1,2}));
    release();
}

void failure()
{
    firstThree();
    const auto old=backing;
    const auto polls=polled.size();
    result=GL_WAIT_FAILED;
    for (int i=0;i<5;++i)
    {
        avatar.pose(i+9);
        draw(avatar,-1);
        Ring::endFrame();
    }
    assert(polled.size()==polls+1 && backing==old && pending.size()==3);
    release();
    result=GL_ALREADY_SIGNALED;
    draw(avatar,0);
    failFence=true;
    Ring::endFrame();
    failFence=false;
    avatar.pose(15);
    draw(avatar,-1);
    Ring::endFrame();
    draw(avatar,-1);
    assert(backing[0]==13*2048 && pending.empty());
    release();
    draw(avatar,0);
    const auto epoch=avatar.cache.mSSBOEpoch;
    release();
    draw(avatar,0);
    assert(epoch!=avatar.cache.mSSBOEpoch);
    release();
}

void capacity()
{
    LLVOAvatar other;
    avatar.pose(1,110);
    draw(avatar,0);
    constexpr auto count=slice/(110*3);
    for (int i=1;i<count;++i)
    {
        other.pose(i+1,110);
        draw(other,i*330);
    }
    other.pose(count+1,110);
    draw(other,-1);
    draw(avatar,0);
    Ring::endFrame();
    draw(other,slice);
    Ring::endFrame();
    release();
}

int main()
{
    Ring::endFrame();
    busy();
    failure();
    capacity();
    failMap=true;
    draw(avatar,-1);
    failMap=false;
    const auto attempts=allocations;
    draw(avatar,-1);
    assert(allocations==attempts);
    release();
    draw(avatar,0);
    release();
    std::cout << "PASS skin palette uploads, zero-time polling, current-pose fallback, recovery, "
                 "null fence, failed wait, capacity and GL reset\n";
}
