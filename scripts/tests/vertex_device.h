// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by the standalone vertex_upload WGL fixture. The wrappers
// count real driver calls so a scalar fallback cannot masquerade as MDI.
#pragma once

static U32 multi{}, scalar{};
static void glMultiDrawElementsIndirect(GLenum mode, GLenum type, const void* offset,
                                        GLsizei count, GLsizei stride)
{
    ++multi;
    api->MultiDrawElementsIndirect(mode,type,offset,count,stride);
}
static void glDrawElementsBaseVertex(GLenum mode, GLsizei n, GLenum type,
                                     const void* offset, GLint base)
{
    ++scalar;
    api->DrawElementsBaseVertex(mode,n,type,offset,base);
}
#define glClientWaitSync api->ClientWaitSync
#define glCreateBuffers api->CreateBuffers
#define glDeleteBuffers api->DeleteBuffers
#define glDeleteSync api->DeleteSync
#define glFenceSync api->FenceSync
#define glGetNamedBufferParameteri64v api->GetNamedBufferParameteri64v
#define glMapNamedBufferRange api->MapNamedBufferRange
#define glNamedBufferStorage api->NamedBufferStorage
#include "../../indra/llrender/llgeometrygl.h"

namespace device_test
{
using namespace llgeometry::gl46;
using Pixel = std::array<U8,4>;
using Image = std::array<Pixel,64>;
static Device* owner{};
static constexpr U32 layout = VB::MAP_VERTEX | VB::MAP_COLOR | VB::MAP_TEXTURE_INDEX;
static constexpr U64 pageBytes = 32768 * 20 + 512 * 1024;

static Image pixels()
{
    Image out{};
    glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,out.data());
    check(glGetError()==GL_NO_ERROR && !api->errors);
    return out;
}

static std::array<GLuint,9> bindings()
{
    return {state(GL_VERTEX_ARRAY_BINDING), state(GL_ARRAY_BUFFER_BINDING),
            state(GL_ELEMENT_ARRAY_BUFFER_BINDING), state(GL_DRAW_INDIRECT_BUFFER_BINDING),
            state(GL_DRAW_FRAMEBUFFER_BINDING), state(GL_CURRENT_PROGRAM),
            state(GL_PRIMITIVE_RESTART_INDEX), glIsEnabled(GL_PRIMITIVE_RESTART),
            glIsEnabled(GL_PRIMITIVE_RESTART_FIXED_INDEX)};
}

template<class Index>
void upload(VB& v, bool pooled)
{
    v.mNumVerts=v.mNumIndices=v.mSize=v.mIndicesSize=0;
    v.mTypeMask=layout;
    // The local stream starts three elements into each range. The second
    // half uses programmable primitive restart, including consecutive markers.
    const Index items[]={0,0,0, 0,1,2, 17,17,17, 0,1,2,
                         0,0,0, 3,4,5, 17,17,17, 3,4,5};
    const U32 count=U32(sizeof items/2);
    check(pooled ? v.allocateVolume(6,count) : v.allocateBuffer(6,count));
    check(bool(v.volume())==pooled);
    LLVector4a p[]={{{-1,-1,0,0}},{{0,-1,0,0}},{{-1,1,0,0}},
                    {{1,1,0,0}},{{0,1,0,0}},{{1,-1,0,0}}};
    const U32 unit=37;
    for (auto& vertex:p) std::memcpy(&vertex.xyzw[3],&unit,4);
    v.setPositionData(p,0,6);
    const Pixel colors[]={{255,0,100,255},{255,0,100,255},{255,0,100,255},
                          {0,255,100,255},{0,255,100,255},{0,255,100,255}};
    std::memcpy(v.mapVertexBuffer(VB::TYPE_COLOR,0,6),colors,sizeof colors);
    v.unmapBuffer();
    v.setIndexData(items);
    check(v.getNumIndices()==24);
}

static void reject(VB& v)
{
    Source source{};
    Command cmd{};
    const auto valid=[&](U32 mask,U64 epoch,U32 start,U32 end,U32 count,U32 offset) {
        return describe(source,cmd,v,mask,epoch,start,end,count,offset);
    };
    check(!valid(0,42,0,2,3,3));
    check(!valid(layout|VB::MAP_NORMAL,42,0,2,3,3));
    check(!valid(layout,42,0,6,3,3));
    check(!valid(layout,42,3,2,3,3));
    check(!valid(layout,42,0,2,2,3));
    check(!valid(layout,42,0,2,3,~0u));
    check(!valid(layout,42,0,2,3,22));
    check(!valid(layout,42,0,2,0,0));
    v.mMapped=true;
    check(!valid(layout,42,0,2,3,3));
    v.mMapped=false;
    const auto stride=v.mIndicesStride;
    v.mIndicesStride=stride==2 ? 4 : 2;
    check(!valid(layout,42,0,2,3,3));
    v.mIndicesStride=stride;
    if (v.volume())
    {
        check(!valid(layout,43,0,2,3,3));
        ++v.mVolume->indexOffset;
        check(!valid(layout,42,0,2,3,3));
        --v.mVolume->indexOffset;
    }
}

template<class Index>
void render(bool pooled)
{
    Device d(42,pageBytes);
    owner=&d;
    d.supply.allocate=Device::allocate;
    d.supply.detach=[](U32 name) noexcept {return owner->detach(name);};
    d.supply.acquire=[](llmesh::Region& r,U32 mask,U32 stride,U32 n,U32 bytes) noexcept {
        return owner->acquire(r,mask,stride,n,bytes);
    };
    d.supply.release=[](const llmesh::Region& r) noexcept {owner->release(r);};
    check(d.open() && d.begin());
    llmesh::active=&d.supply;
    std::thread worker([] { if (llmesh::active || has_gl46_vao()) std::abort(); });
    worker.join();
    LLDefaultVBOPool pool;
    sVBOPool=&pool;
    VB one,other;
    llmesh::Region pad{};
    if (pooled) check(d.acquire(pad,layout,20,16,64));
    upload<Index>(one,pooled);
    if (pooled) upload<Index>(other,true);
    auto& two=pooled ? other : one;
    check(one.mGLBuffer==two.mGLBuffer && one.mGLIndices==two.mGLIndices);
    if (pooled)
    {
        check(one.volume()->baseVertex && one.volume()->indexOffset);
        check(two.volume()->baseVertex!=one.volume()->baseVertex);
        check(two.volume()->indexOffset!=one.volume()->indexOffset);
    }
    reject(one);
    one.setBuffer();
    const auto host=VB::boundVertexArray();
    const auto stateBefore=bindings();
    for (U32 count:{3u,9u})
    {
        if (count==9) glEnable(GL_PRIMITIVE_RESTART);
        else glDisable(GL_PRIMITIVE_RESTART);
        api->PrimitiveRestartIndex(17);
        const auto expectedState=bindings();
        Command cmd[2]{};
        Source src{},second{};
        check(describe(src,cmd[0],one,layout,42,0,2,count,3));
        check(describe(second,cmd[1],two,layout,42,3,5,count,15));
        check(cmd[0].firstIndex==3+(pooled ? one.volume()->indexOffset/sizeof(Index) : 0));
        check(cmd[1].firstIndex==15+(pooled ? two.volume()->indexOffset/sizeof(Index) : 0));
        glClear(GL_COLOR_BUFFER_BIT);
        one.setBuffer();
        one.drawRangeFast(0,0,2,count,3);
        two.setBuffer();
        two.drawRangeFast(0,3,5,count,15);
        const auto reference=pixels();
        int red=0,green=0;
        for (auto p:reference)
        {
            if (p[3]==0) continue;
            check(p[3]==37 && p[2]==(count==9 ? 101 : 100));
            red+=p[0]==255;
            green+=p[1]==255;
        }
        check(red && green && bindings()==expectedState);
        glClear(GL_COLOR_BUFFER_BIT);
        const auto scalarBefore=scalar, multiBefore=multi;
        check(d.issue(one,src,cmd,1,host));
        check(d.issue(two,second,cmd+1,1,host));
        check(scalar==scalarBefore+2 && bindings()==expectedState && pixels()==reference);
        glClear(GL_COLOR_BUFFER_BIT);
        check(d.issue(one,src,cmd,2,host));
        check(multi==multiBefore+1 && bindings()==expectedState && pixels()==reference);
        if (count==9)
        {
            // Withhold end-of-display fences. The fourth begin must
            // decline the busy ring slice and draw both commands once.
            for (int i=0;i<3;++i)
            {
                check(d.begin());
                glClear(GL_COLOR_BUFFER_BIT);
                check(d.issue(one,src,cmd,2,host));
                check(bindings()==expectedState && pixels()==reference);
            }
            check(multi==multiBefore+3 && scalar==scalarBefore+4);
            check(d.end());
            glFinish();
            check(d.begin() && d.supply.completed==1);
            glClear(GL_COLOR_BUFFER_BIT);
            check(d.issue(one,src,cmd,2,host));
            check(bindings()==expectedState && pixels()==reference && multi==multiBefore+4);
        }
    }
    glDisable(GL_PRIMITIVE_RESTART);
    api->PrimitiveRestartIndex(stateBefore[6]);
    check(bindings()==stateBefore);
    if (!pooled)
    {
        // Complete the device draw, then borrow the same buffer for a
        // host-only draw. The pool must wait for this later use.
        check(d.end());
        glFinish();
        check(d.begin() && d.supply.completed==2);
        one.setBuffer();
        one.drawRangeFast(0,0,2,3,3);
    }
    one.destroyGLBuffer();
    one.destroyGLIndices();
    if (pooled)
    {
        other.destroyGLBuffer();
        other.destroyGLIndices();
        d.release(pad);
        llmesh::Region all{};
        check(!d.acquire(all,layout,20,32768,524288));
        check(d.end());
        glFinish();
        check(d.begin() && d.supply.completed==2);
        check(d.acquire(all,layout,20,32768,524288));
        check(all.vertices==pad.vertices && all.indices==pad.indices && all.token!=pad.token);
        d.release(all);
    }
    else
    {
        const auto& retired=pool.mVBOPool.begin()->second.front().mReceipt;
        check(retired.epoch==42 && retired.serial==3);
        check(llmesh::oldestReady(pool.mVBOPool.begin()->second)==pool.mVBOPool.begin()->second.end());
        check(d.end());
        glFinish();
        check(d.begin() && d.supply.completed==3);
        check(llmesh::oldestReady(pool.mVBOPool.begin()->second)!=pool.mVBOPool.begin()->second.end());
    }
    llmesh::restoreBindings();
    llmesh::active=nullptr;
    d.close();
    check(!api->errors && glGetError()==GL_NO_ERROR);
    owner=nullptr;
    sVBOPool=nullptr;
}

static void fences()
{
    Timeline t;
    for (int i=0;i<10;++i) check(t.seal());
    check(t.completed()==0 && t.next()==9);
    glFinish();
    check(t.poll() && t.completed()==8);
    check(t.seal() && t.next()==10);
    glFinish();
    check(t.poll() && t.completed()==9);
    t.close();

    Device storage(42,pageBytes);
    GeometryArena<Device> pool(storage,pageBytes);
    llmesh::Region a{},b{};
    check(!pool.acquire(a,0,layout,20,1,2));
    check(!pool.acquire(a,42,layout,3,1,2));
    check(pool.acquire(a,42,layout,20,32768,524288));
    check(!pool.retire(a,43,7));
    check(!pool.retire(a,42,0));
    check(pool.retire(a,42,7));
    check(!pool.retire(a,42,8));
    pool.reclaim(6);
    check(!pool.acquire(b,42,layout,20,1,2));
    pool.reclaim(7);
    check(pool.acquire(b,42,layout,20,1,2));
    check(a.vertices==b.vertices && b.token!=a.token && !pool.retire(a,42,8));
    pool.close();
    check(!pool.bytes());
    storage.close();
}

static void run(LLGLSLShader& shader)
{
    fences();
    shader.mAttributeMask=layout;
    const auto host=VB::boundVertexArray();
    const auto indirect=Device::allocate(64);
    check(indirect);
    api->BindBuffer(GL_DRAW_INDIRECT_BUFFER,indirect);
    for (bool pooled:{false,true})
    {
        render<U16>(pooled);
        render<U32>(pooled);
        check(VB::boundVertexArray()==host && state(GL_VERTEX_ARRAY_BINDING)==host);
    }
    api->BindBuffer(GL_DRAW_INDIRECT_BUFFER,0);
    api->DeleteBuffers(1,&indirect);
    std::cout << "Device U16/U32 dedicated+arena scalar and MDI pixels, primitive IDs, restart, "
                 "fence pressure, busy fallback, restored bindings and retirement passed\n";
}
}
