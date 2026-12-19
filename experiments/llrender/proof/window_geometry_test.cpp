// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../gl46/geometry_check.h"

namespace
{
using namespace render;
using namespace render::gl46;
void check(bool value) { if (!value) throw std::runtime_error("M5 geometry control failed"); }

// Test-only synchronous inspection of the actual GL command buffer and target.
// Nothing in the viewer reads back these bytes or waits for this inspection.
using Pixel=std::array<GLubyte,4>;
Context* context{};
PFNGLMULTIDRAWELEMENTSINDIRECTPROC indirectDraw{};
std::array<Pixel,256*144> pixels{};
std::array<arena::Indexed,live::Canary::drawBudget> commands{};
GLsizei draws{};
unsigned calls{};
void APIENTRY inspect(GLenum mode,GLenum type,const void* ptr,GLsizei count,GLsizei stride)
{
    indirectDraw(mode,type,ptr,count,stride);
    ++calls;
    draws=count;
    if (mode!=GL_TRIANGLES || type!=GL_UNSIGNED_INT || ptr || stride || count<=0 ||
        count>GLsizei(commands.size())) { draws=-1; return; }
    GLint buffer{},read{},draw{};
    glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&buffer);
    context->GetNamedBufferSubData(buffer,0,count*sizeof(commands[0]),commands.data());
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw);
    context->BindFramebuffer(GL_READ_FRAMEBUFFER,draw);
    glReadPixels(0,0,256,144,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    context->BindFramebuffer(GL_READ_FRAMEBUFFER,read);
}

constexpr live::Matrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
void addQuad(live::Inputs& scene, float x, unsigned channel)
{
    const auto id=live::Index(scene.draws.size());
    scene.matrices.push_back(identity);
    scene.matrices.back()[12]=3576.f+x;
    scene.buffers.push_back({4,6,1,2,true});
    auto& d=scene.draws.emplace_back();
    d.buffer=d.model=id;
    d.range={0,6};
    d.high=3;
    d.staticWorld=true;
    d.material.base={0,0,0,1};
    d.material.base[channel]=1;
    const std::array<live::Vec4,4> positions{{{-1,-1,0,42},{1,-1,0,42},{1,1,0,42},{-1,1,0,42}}};
    constexpr std::array<std::uint16_t,6> first{0,1,2,2,3,0},second{0,1,3,1,2,3};
    check(scene.geometry.emplace_back().capture(id,d,std::as_bytes(std::span(positions)),id==1 ? second : first));
}
void run(Context& gl, bool coherent)
{
    calls=0;
    context=&gl;
    indirectDraw=gl.MultiDrawElementsIndirect;
    gl.MultiDrawElementsIndirect=inspect;
    Device device(gl,12u<<20,1u<<20,coherent);
    GeometryCheck pass(device,wglGetProcAddress);
    live::Inputs scene;
    scene.view=scene.projection=identity;
    scene.view[12]=-3576.f;
    scene.projection[0]=scene.projection[5]=.5f;
    check(!pass.submit(scene));
    auto reject=[&] {
        try { pass.submit(scene); check(false); }
        catch (const std::invalid_argument&) {}
    };
    addQuad(scene,-1,0);
    addQuad(scene,1,1);
    addQuad(scene,0,2);
    scene.geometry.front().indices[1]=4;
    reject();
    scene.geometry.front().indices[1]=1;
    scene.draws[0].rigged=true;
    reject();
    scene.draws[0].rigged=false;
    auto disable=reinterpret_cast<PFNGLDISABLEIPROC>(wglGetProcAddress("glDisablei"));
    auto isEnabled=reinterpret_cast<PFNGLISENABLEDIPROC>(wglGetProcAddress("glIsEnabledi"));
    auto get64=reinterpret_cast<PFNGLGETINTEGER64I_VPROC>(wglGetProcAddress("glGetInteger64i_v"));
    glViewport(11,5,21,17);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glEnable(GL_RASTERIZER_DISCARD);
    glEnable(GL_CULL_FACE);
    glScissor(0,0,0,0);
    glColorMask(GL_FALSE,GL_TRUE,GL_FALSE,GL_FALSE);
    disable(GL_BLEND,1);
    disable(GL_SCISSOR_TEST,1);
    GLuint original{},buffers[2]{};
    gl.CreateVertexArrays(1,&original);
    gl.BindVertexArray(original);
    GLint align{};
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&align);
    gl.CreateBuffers(2,buffers);
    for (auto buf:buffers) gl.NamedBufferStorage(buf,align+128,nullptr,0);
    gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,buffers[0],align,96);
    gl.BindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[1]);
    gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,buffers[1]);
    auto renderBatch=[&] {
        ++scene.display;
        auto receipt=device.nextReceipt();
        check(pass.submit(scene) && !pass.submit(scene));
        device.wait(receipt);
        auto result=pass.collect();
        check(result && result->display==scene.display && !pass.collect());
        check(calls==scene.display && draws==GLsizei(scene.geometry.size()));
        for (GLuint i=0;i<GLuint(draws);++i)
            check(commands[i].instanceCount==1 && commands[i].baseInstance==i+1);
        return *result;
    };
    for (unsigned frame=1;frame<=6;++frame)
    {
        const bool visible=frame%2!=0;
        scene.view[12]=visible ? -3576.f : -3586.f;
        scene.draws[0].material.base[1]=frame>=3 ? 1.f : 0.f;
        const auto result=renderBatch();
        check(result.ranges==3 && result.sources==3 && result.indices==18 &&
              result.samples==(visible ? 3*128*72 : 0) && result.meshBytes==(frame==1 ? 176 : 0) &&
              result.hits==(frame==1 ? 0 : 3) && result.shared==(frame==1 ? 1 : 0));
        for (int i=0;i<3;++i)
            check(commands[i].baseVertex==(i==1 ? 4 : 0) && commands[i].firstIndex==(i==1 ? 6u : 0u));
        for (unsigned y=0;y<144;++y) for (unsigned x=0;x<256;++x)
        {
            Pixel expected{};
            if (visible && y>=36 && y<108)
            {
                expected[3]=255;
                expected[x<64 ? 0 : x>=192 ? 1 : 2]=255;
                if (frame>=3 && x<64) expected[1]=255;
            }
            check(pixels[y*256+x]==expected);
        }
        GLint view[4]{},vao{},drawFbo{},indexed{},generic{},indirect{};
        GLint64 start{},size{};
        GLboolean rgba[4]{};
        glGetIntegerv(GL_VIEWPORT,view);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFbo);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&indirect);
        gl.GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,0,&indexed);
        get64(GL_SHADER_STORAGE_BUFFER_START,0,&start);
        get64(GL_SHADER_STORAGE_BUFFER_SIZE,0,&size);
        glGetBooleanv(GL_COLOR_WRITEMASK,rgba);
        check(!rgba[0] && rgba[1] && !rgba[2] && !rgba[3]);
        check(GLuint(indexed)==buffers[0] && start==align && size==96);
        check(GLuint(indirect)==buffers[1] && GLuint(generic)==buffers[1]);
        check(view[0]==11 && view[1]==5 && view[2]==21 && view[3]==17 && GLuint(vao)==original && !drawFbo);
        check(glIsEnabled(GL_RASTERIZER_DISCARD) && glIsEnabled(GL_CULL_FACE));
        for (auto flag:{GL_BLEND,GL_SCISSOR_TEST}) check(isEnabled(flag,0) && !isEnabled(flag,1));
    }
    scene.geometry[2].positions[0][0]=-.5f;
    auto changed=renderBatch();
    check(changed.hits==2 && changed.meshBytes==88 && commands[2].baseVertex==8);
    using Limit=live::Canary;
    while (scene.draws.size()<Limit::drawBudget) addQuad(scene,0,2);
    check(renderBatch().hits==Limit::drawBudget);
    addQuad(scene,0,2);
    reject();
    scene.geometry.resize(8);
    for (unsigned i=0;i<8;++i)
    {
        scene.buffers[i]={Limit::maxVertices,Limit::maxIndices,1,2,true};
        scene.draws[i].high=Limit::maxVertices-1;
        scene.draws[i].range.count=Limit::maxIndices;
        scene.geometry[i].positions.resize(Limit::maxVertices);
        scene.geometry[i].indices.resize(Limit::maxIndices);
    }
    for (unsigned frame=0;frame<4;++frame)
    {
        for (unsigned i=0;i<8;++i) scene.geometry[i].positions[0][0]=float(10+8*frame+i);
        const auto full=renderBatch();
        check(full.meshBytes==917504 && full.compacted==(frame==2));
    }
    check(pass.submit(scene));
    check(pass.close()->hits==8);
    gl.MultiDrawElementsIndirect=indirectDraw;
    gl.DeleteVertexArrays(1,&original);
    gl.DeleteBuffers(2,buffers);
    check(device.counters().retirements==6);
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR);
}
}

int main()
{
    try
    {
        for (bool coherent : {true,false})
        {
            Context gl;
            run(gl,coherent);
        }
        std::cout << "PASS M5 one MDI across 64 sources, per-pixel tint and transforms, 176/0/88 mesh bytes, "
                     "state restoration, maximum upload, compaction, both mappings\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
