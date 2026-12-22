// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by vertex_upload.cpp after the real vertex and device methods.
// Stub the viewer's state cache, targets and matrix sync. FBO attachments,
// dispatch, submission, synchronization and draw output use the driver.
#pragma once
#include "../../indra/llrender/llgeometrydevice.h"
#define glGetIntegeri_v api->GetIntegeri_v
#define glGetInteger64i_v api->GetInteger64i_v
#define glBindBuffersBase api->BindBuffersBase
#define glBindBuffersRange api->BindBuffersRange
#define glProgramUniform1i api->ProgramUniform1i
#include "../../indra/llrender/llpalettebuffer.h"
#include "core_image_formats.h"
#define glBindFramebuffer api->BindFramebuffer
#define glCreateTextures api->CreateTextures
#define glTextureStorage2D api->TextureStorage2D
#define glTextureParameteri api->TextureParameteri
#define glCreateFramebuffers api->CreateFramebuffers
#define glNamedFramebufferTexture api->NamedFramebufferTexture
#define glNamedFramebufferDrawBuffers api->NamedFramebufferDrawBuffers
#define glCheckNamedFramebufferStatus api->CheckNamedFramebufferStatus
#define glDeleteFramebuffers api->DeleteFramebuffers
#define glBlitNamedFramebuffer api->BlitNamedFramebuffer
#define glEnablei api->Enablei
#define glDisablei api->Disablei
#include "../../indra/llrender/llwindowgl.h"
#undef glCreateTextures
#undef glTextureStorage2D
#undef glTextureParameteri
#undef glCreateFramebuffers
#undef glNamedFramebufferTexture
#undef glNamedFramebufferDrawBuffers
#undef glCheckNamedFramebufferStatus
#undef glDeleteFramebuffers
#undef glBlitNamedFramebuffer
#undef glEnablei
#undef glDisablei

#define LL_WARNS(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define glGetFramebufferAttachmentParameteriv api->GetFramebufferAttachmentParameteriv
#define glGetGraphicsResetStatus api->GetGraphicsResetStatus
#define glBindBuffer api->BindBuffer
#define glDrawElementsBaseVertex api->DrawElementsBaseVertex
#define glMultiDrawElementsIndirect api->MultiDrawElementsIndirect
#undef llassert
#define llassert(...) ((void)0)
class LLRenderTarget
{
public:
    inline static U32 sCurFBO{},sCurResX{},sCurResY{};
    inline static LLRenderTarget* current{};
    static LLRenderTarget* getCurrentBoundTarget() {return current;}
    GLuint depth{},colors[4]{};
    U32 n{3};
    GLuint getDepth() const {return depth;}
    GLuint getTexture(U32 i) const {return colors[i];}
    U32 getNumTextures() const {return n;}
    U32 getWidth() const {return 8;}
    U32 getHeight() const {return 8;}
};
static struct { U32 syncs{}; void syncMatrices() {++syncs;} } gGL;
#include "device.inc"
#undef glGetIntegeri_v
#undef glGetInteger64i_v
#undef glBindBuffersBase
#undef glBindBuffersRange
#undef glProgramUniform1i
#undef glBindFramebuffer
#undef glBindBuffer
#undef glDrawElementsBaseVertex
#undef glMultiDrawElementsIndirect
#undef llassert
#define llassert check
#undef LL_INFOS
#undef LL_WARNS
#undef glGetGraphicsResetStatus
#undef glGetFramebufferAttachmentParameteriv

namespace owner_test
{
using namespace llgeometry;
template<class Index>
void drawtest(LLGLSLShader& shader, LLRenderTarget& rt)
{
    check(active() && inGBuffer() && !canSubmitSun(rt));
    VB v,t,d;
    device_test::upload<Index>(v,true);
    device_test::upload<Index>(t,true);
    device_test::upload<Index>(d,false);
    Draw pair[2]={{&v,0,2,3,3},{&t,3,5,3,15}};
    check(t.volume()->baseVertex && t.volume()->indexOffset);
    v.setBuffer();
    glClear(GL_COLOR_BUFFER_BIT);
    v.drawRangeFast(0,0,2,3,3);
    t.setBuffer();
    t.drawRangeFast(0,3,5,3,15);
    const auto expected=device_test::pixels();
    int red=0,green=0;
    for (const auto& p:expected)
    {
        if (!p[3]) continue;
        check(p[2]==100 && p[3]==37);
        red+=p[0]==255;
        green+=p[1]==255;
    }
    check(red && green);
    const auto bindings=device_test::bindings();
    glClear(GL_COLOR_BUFFER_BIT);
    const auto before=gGL.syncs, multiBefore=multi, scalarBefore=scalar;
    {
        Display nested(false);
        check(!active() && !inGBuffer() && !submit(pair[0]) && !submitBatch(pair,2));
    }
    check(active() && inGBuffer());
    LLRenderTarget::current=nullptr;
    check(!inGBuffer());
    LLRenderTarget::current=&rt;
    check(inGBuffer());
    check(!submitBatch(nullptr,2) && !submitBatch(pair,0) && !submitBatch(pair,65));
    check(!submitBatch(pair,2,VB::MAP_VERTEX));
    const auto savedShader=LLGLSLShader::sCurBoundShader;
    LLGLSLShader::sCurBoundShader=0;
    check(!submitBatch(pair,2));
    LLGLSLShader::sCurBoundShader=savedShader;
    pair[1].offset=22;
    check(!submitBatch(pair,2));
    pair[1].offset=15;
    pair[1].buffer=&d;
    check(!submitBatch(pair,2));
    pair[1].buffer=&t;
    const auto epoch=t.mVolume->epoch;
    t.mVolume->epoch=epoch+1;
    check(!submitBatch(pair,2));
    t.mVolume->epoch=epoch;
    check(device_test::pixels()==device_test::Image{} && bindings==device_test::bindings());
    check(gGL.syncs==before && multi==multiBefore && scalar==scalarBefore);
    check(submitBatch(pair,2,shader.mAttributeMask));
    check(multi==multiBefore+1 && scalar==scalarBefore && gGL.syncs==before+1);
    check(device_test::pixels()==expected && bindings==device_test::bindings());
    glClear(GL_COLOR_BUFFER_BIT);
    check(submit({&d,0,2,3,3}) && submit({&d,3,5,3,15}));
    check(multi==multiBefore+1 && scalar==scalarBefore+2 && gGL.syncs==before+3);
    check(device_test::pixels()==expected && bindings==device_test::bindings());
    for (auto vbuf : {&v,&t,&d}) { vbuf->destroyGLBuffer(); vbuf->destroyGLIndices(); }
    std::cout<<"Owner/Display/GBuffer "<<rt.n<<" MRT U"<<8*sizeof(Index)
        <<" 8x8 red="<<red<<" green="<<green<<" / batch and dedicated scalar match host, declines clean\n";
}

static void sunDepth(LLRenderTarget& rt)
{
    LLRenderTarget other = rt;
    check(canSubmitSun(rt) && !canSubmitSun(other));
    { Display nested(false); check(!canSubmitSun(rt)); }
    --rt.sCurResY;
    check(!canSubmitSun(rt));
    ++rt.sCurResY;
    const GLuint depth = rt.depth;
    rt.depth = 0;
    check(!canSubmitSun(rt));
    rt.depth = depth;

    VB a,b;
    device_test::upload<U16>(a,true);
    device_test::upload<U16>(b,true);
    check(b.volume()->baseVertex && b.volume()->indexOffset);
    Draw pair[2]={{&a,0,2,3,3},{&b,3,5,3,15}};
    auto readDepth = [] {
        std::array<float,64> values{};
        glReadPixels(0,0,8,8,GL_DEPTH_COMPONENT,GL_FLOAT,values.data());
        return values;
    };
    glEnable(GL_DEPTH_TEST);
    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
    glClear(GL_DEPTH_BUFFER_BIT);
    a.setBuffer();
    a.drawRangeFast(0,0,2,3,3);
    b.setBuffer();
    b.drawRangeFast(0,3,5,3,15);
    const auto host = readDepth();
    const auto covered = std::count_if(host.begin(),host.end(),[](float z) { return z < 1.f; });
    check(covered > 0 && covered < 64);
    const auto bindings = device_test::bindings();
    const auto before = multi;
    glClear(GL_DEPTH_BUFFER_BIT);
    check(canSubmitSun(rt) && submitBatch(pair,2));
    check(multi == before+1 && readDepth() == host && device_test::bindings() == bindings);
    glDisable(GL_DEPTH_TEST);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    for (auto vbuf : {&a,&b}) { vbuf->destroyGLBuffer(); vbuf->destroyGLIndices(); }
    std::cout << "Solid shadow depth: " << covered << " covered, host and MDI match\n";
}

static void run(LLGLSLShader& shader,GLuint program,GLuint fbo,GLuint target)
{
    const auto host=VB::boundVertexArray();
    LLDefaultVBOPool pool;
    sVBOPool=&pool;
    // Admission may not mistake an offscreen render target for a drawable.
    api->BindFramebuffer(GL_FRAMEBUFFER,fbo);
    initialize();
    check(!owner && !llmesh::active);
    api->BindFramebuffer(GL_FRAMEBUFFER,0);
    checkCoreImages();
    // The WGL context stays at 4.6. Advertise a lower cap and a missing
    // dispatch entry separately before the positive admission control.
    gGLManager.mGLVersion=4.5f;
    check(!supportsDisplayPalette());
    initialize();
    check(!owner && !llmesh::active);
    gGLManager.mGLVersion=4.6f;
    auto saved=glNamedBufferSubData;
    glNamedBufferSubData=nullptr;
    initialize();
    check(!owner && !llmesh::active);
    glNamedBufferSubData=reinterpret_cast<PFNGLNAMEDBUFFERSUBDATAPROC>(std::uintptr_t(1));
    initialize();
    check(!owner && !llmesh::active);
    glNamedBufferSubData=saved;
    // A missing pose entry disables only the ring. Geometry and uniform
    // skinning remain available on an otherwise admitted device.
    auto uniform=api->ProgramUniform1i;
    api->ProgramUniform1i=nullptr;
    check(!supportsDisplayPalette());
    initialize();
    check(available());
    {
        Display display(false);
        float data[12]{};
        check(active() && !uploadPalette(data,data,1).buffer);
    }
    shutdown();
    api->ProgramUniform1i=uniform;
    check(supportsDisplayPalette());
    // Presentation symbols are optional. Missing one must not disable
    // geometry or change the native framebuffer.
    auto blit=api->BlitNamedFramebuffer;
    api->BlitNamedFramebuffer=nullptr;
    initialize();
    check(available() && acquireWindow(8,8) && !llrender::windowFramebuffer && prepareSwap());
    shutdown();
    api->BlitNamedFramebuffer=blit;
    initialize();
    check(owner && llmesh::active && available() && !active());
    const auto epoch=llmesh::active->epoch;
    std::thread worker([] { initialize(); if (llgeometry::owner || llmesh::active) std::abort(); shutdown(); });
    worker.join();
    check(owner && llmesh::active->epoch==epoch);
    check(!acquireWindow(0,8) && !acquireWindow(8,0));
    check(acquireWindow(8,8));
    const GLuint window=llrender::windowFramebuffer;
    check(window && window==LLRenderTarget::sCurFBO && window==state(GL_DRAW_FRAMEBUFFER_BINDING));
    check(acquireWindow(8,8) && llrender::windowFramebuffer==window);
    api->BindFramebuffer(GL_READ_FRAMEBUFFER,fbo);
    check(!prepareSwap());
    api->BindFramebuffer(GL_READ_FRAMEBUFFER,window);
    glClearColor(17.f/255.f,119.f/255.f,221.f/255.f,1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glScissor(0,0,1,1);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_FRAMEBUFFER_SRGB);
    check(prepareSwap() && glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_FRAMEBUFFER_SRGB));
    check(state(GL_DRAW_FRAMEBUFFER_BINDING)==window && state(GL_READ_FRAMEBUFFER_BINDING)==window);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_FRAMEBUFFER_SRGB);
    api->BindFramebuffer(GL_READ_FRAMEBUFFER,0);
    glReadBuffer(GL_BACK);
    unsigned char pixel[4]{};
    glReadPixels(7,7,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
    check(pixel[0]==17 && pixel[1]==119 && pixel[2]==221);
    glClearColor(0,0,0,0);
    api->BindFramebuffer(GL_FRAMEBUFFER,window);
    check(acquireWindow(7,8) && llrender::windowFramebuffer && llrender::windowFramebuffer!=window);
    check(!api->IsFramebuffer(window));
    check(acquireWindow(UINT32_MAX,8) && !llrender::windowFramebuffer && !state(GL_DRAW_FRAMEBUFFER_BINDING));
    check(acquireWindow(7,8) && llrender::windowFramebuffer);
    api->BindFramebuffer(GL_FRAMEBUFFER,fbo);
    shader.mProgramObject=LLGLSLShader::sCurBoundShader=program;
    {
        Display snapshot(true);
        check(!active() && !inGBuffer());
        Display nested(false);
        check(!active());
    }
    LLRenderTarget rt;
    rt.current=&rt;
    rt.sCurFBO=fbo;
    check(!acquireWindow(8,8) && !prepareSwap());
    rt.sCurResX=rt.sCurResY=8;
    rt.colors[0]=target;
    api->CreateTextures(GL_TEXTURE_2D,1,&rt.depth);
    api->TextureStorage2D(rt.depth,1,GL_DEPTH_COMPONENT32F,8,8);
    api->NamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,rt.depth,0);
    api->CreateTextures(GL_TEXTURE_2D,3,rt.colors+1);
    for (int i=1;i<4;++i)
    {
        api->TextureStorage2D(rt.colors[i],1,GL_RGBA8,8,8);
        api->NamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0+i,rt.colors[i],0);
    }
    const GLenum route[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1,GL_COLOR_ATTACHMENT2,GL_COLOR_ATTACHMENT3};
    check(api->CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    GLuint prior{};
    api->CreateBuffers(1, &prior);
    api->NamedBufferStorage(prior, 8192, nullptr, 0);
    GLintptr start = 4096;
    GLsizeiptr length = 2048;
    api->BindBuffersRange(GL_SHADER_STORAGE_BUFFER,7,1,&prior,&start,&length);
    auto boundPalette = [] {
        GLint name{};
        api->GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,7,&name);
        return GLuint(name);
    };
    {
        Display normal(false);
        check(active() && !inGBuffer());
        float data[12]{};
        const auto firstPose = uploadPalette(data,data,1);
        check(firstPose.buffer && firstPose.buffer == boundPalette());
        {
            Display nested(false);
            check(!uploadPalette(data,data,1).buffer);
        }
        check(boundPalette() == firstPose.buffer);
        // Reject two targets, incomplete routing, mismatched viewport
        // and swapped attachment metadata before accepting three targets.
        rt.n=2;
        { GBuffer bad(rt); check(!inGBuffer()); }
        rt.n=3;
        { GBuffer bad(rt); check(!inGBuffer()); }
        api->NamedFramebufferDrawBuffers(fbo,3,route);
        glViewport(0,0,7,8);
        { GBuffer bad(rt); check(!inGBuffer()); }
        glViewport(0,0,8,8);
        std::swap(rt.colors[1],rt.colors[2]);
        { GBuffer bad(rt); check(!inGBuffer()); }
        std::swap(rt.colors[1],rt.colors[2]);
        { GBuffer pass(rt); drawtest<U16>(shader,rt); }
        check(!inGBuffer() && active());
        rt.n=4;
        api->NamedFramebufferDrawBuffers(fbo,4,route);
        { GBuffer pass(rt); drawtest<U32>(shader,rt); }
        check(!inGBuffer() && active());
        sunDepth(rt);
    }
    check(!active() && !inGBuffer() && !canSubmitSun(rt));
    GLint64 offset{}, bytes{};
    api->GetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,7,&offset);
    api->GetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,7,&bytes);
    check(boundPalette() == prior && offset == start && bytes == length);
    api->DeleteBuffers(1, &prior);
    glFinish();
    { Display normal(false); check(active() && llmesh::active->completed==1); }
    shutdown();
    check(!owner && !llmesh::active && VB::boundVertexArray()==host);
    check(!llrender::windowFramebuffer && !state(GL_DRAW_FRAMEBUFFER_BINDING));
    LLRenderTarget::current=nullptr;
    LLRenderTarget::sCurFBO=0;
    initialize();
    check(owner && llmesh::active && llmesh::active->epoch!=epoch);
    shutdown();
    shutdown();
    api->BindFramebuffer(GL_FRAMEBUFFER,fbo);
    api->NamedFramebufferDrawBuffers(fbo,1,route);
    glDeleteTextures(1,&rt.depth);
    glDeleteTextures(3,rt.colors+1);
    LLRenderTarget::current=nullptr;
    LLRenderTarget::sCurFBO=0;
    sVBOPool=nullptr;
    check(!api->errors && glGetError()==GL_NO_ERROR);
    std::cout<<"PASS admission, window color/resize/clip/sRGB/fallback, 3/4 MRT, shutdown+epoch\n";
}
} // namespace owner_test
