// SPDX-License-Identifier: GPL-3.0-or-later
// Borrowed cascade and private depth comparison in an isolated GL 4.6 debug context.
#include "../gl46/context_win32.h"
#include "../gl46/sun_check.h"
#include "generated/sun_depth.inl"
#include <limits>

namespace
{
using namespace render;
using namespace render::gl46;
using sun::Batch;
using sun::Face;

void check(bool value,const char* message)
{
    if (!value) throw std::runtime_error(message);
}

template<class T> T proc(const char* label)
{
    auto fn=reinterpret_cast<T>(wglGetProcAddress(label));
    check(fn!=nullptr,label);
    return fn;
}

// Bind a nonzero program and separate read/draw FBOs. Leave the host in
// a state where an accidental scissor, depth mask or discard hides the test.
struct Host
{
    Context& gl;
    GLuint program{}, vao{}, buffers[2]{}, fbos[2]{}, images[2]{}, samplers[2]{};
    GLint alignment{};
    Handle shader{};
    explicit Host(Context& context,Device& device):gl(context)
    {
        shader=device.program(sun_shader::screen,sun_shader::depthOnly,[&](GLuint name){program=name;});
        gl.UseProgram(program);
        gl.CreateVertexArrays(1,&vao);
        gl.BindVertexArray(vao);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&alignment);
        gl.CreateBuffers(2,buffers);
        for (auto buffer:buffers) gl.NamedBufferStorage(buffer,alignment+128,nullptr,0);
        gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,buffers[0],alignment,96);
        gl.BindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[1]);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,buffers[1]);
        gl.CreateFramebuffers(2,fbos);
        gl.CreateTextures(GL_TEXTURE_2D,2,images);
        proc<PFNGLCREATESAMPLERSPROC>("glCreateSamplers")(2,samplers);
        for (GLuint i=0;i<2;++i)
        {
            gl.TextureStorage2D(images[i],1,GL_RGBA8,8,8);
            gl.NamedFramebufferTexture(fbos[i],GL_COLOR_ATTACHMENT0,images[i],0);
            check(gl.CheckNamedFramebufferStatus(fbos[i],GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,
                  "incomplete host target");
            gl.BindTextureUnit(i+1,images[i]);
            gl.BindSampler(i+1,samplers[i]);
        }
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbos[0]);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER,fbos[1]);
        gl.ActiveTexture(GL_TEXTURE5);
        glViewport(11,5,21,17);
        glScissor(0,0,0,0);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        auto disable=proc<PFNGLDISABLEIPROC>("glDisablei");
        disable(GL_BLEND,1);
        disable(GL_SCISSOR_TEST,1);
        glEnable(GL_RASTERIZER_DISCARD);
        glColorMask(GL_FALSE,GL_TRUE,GL_FALSE,GL_FALSE);
        glDisable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
        glFrontFace(GL_CW);
        glPolygonMode(GL_FRONT_AND_BACK,GL_LINE);
        gl.ClipControl(GL_UPPER_LEFT,GL_ZERO_TO_ONE);
        glDepthRange(.75,.25);
        glDisable(GL_DEPTH_CLAMP);
        glDisable(GL_DEPTH_TEST);
        glDepthFunc(GL_GEQUAL);
        glDepthMask(GL_FALSE);
    }

    void verify(bool live=false) const
    {
        const auto bound=[](GLenum key){
            GLint value{};
            glGetIntegerv(key,&value);
            return GLuint(value);
        };
        const auto indexed=[&](GLenum key,GLuint slot){
            GLint value{};
            gl.GetIntegeri_v(key,slot,&value);
            return GLuint(value);
        };
        check(bound(GL_CURRENT_PROGRAM)==program && bound(GL_VERTEX_ARRAY_BINDING)==vao,"host shader or VAO");
        check(bound(GL_DRAW_FRAMEBUFFER_BINDING)==fbos[0] && bound(GL_READ_FRAMEBUFFER_BINDING)==fbos[1],
              "host framebuffers");
        check(bound(GL_ACTIVE_TEXTURE)==GL_TEXTURE5,"active texture");
        for (GLuint i=0;i<2;++i)
            check(indexed(GL_TEXTURE_BINDING_2D,i+1)==images[i] && indexed(GL_SAMPLER_BINDING,i+1)==samplers[i],
                  "host texture and sampler");
        auto get64=proc<PFNGLGETINTEGER64I_VPROC>("glGetInteger64i_v");
        GLint64 start{},size{};
        get64(GL_SHADER_STORAGE_BUFFER_START,0,&start);
        get64(GL_SHADER_STORAGE_BUFFER_SIZE,0,&size);
        check(indexed(GL_SHADER_STORAGE_BUFFER_BINDING,0)==buffers[0] && start==alignment && size==96,
              "indexed SSBO range");
        check(bound(GL_SHADER_STORAGE_BUFFER_BINDING)==buffers[1] &&
              bound(GL_DRAW_INDIRECT_BUFFER_BINDING)==buffers[1],"generic and indirect bindings");
        GLint v[4]{};
        glGetIntegerv(GL_VIEWPORT,v);
        if (live) check(v[0]==0 && v[1]==0 && v[2]==8 && v[3]==8,"live viewport");
        else check(v[0]==11 && v[1]==5 && v[2]==21 && v[3]==17,"host viewport");
        auto enabled=proc<PFNGLISENABLEDIPROC>("glIsEnabledi");
        for (auto flag:{GL_BLEND,GL_SCISSOR_TEST})
            check(enabled(flag,0) && !enabled(flag,1),"host indexed capability");
        GLboolean rgba[4]{};
        glGetBooleanv(GL_COLOR_WRITEMASK,rgba);
        check(bool(rgba[0])==live && rgba[1] && bool(rgba[2])==live && bool(rgba[3])==live,"host colour mask");
        check(bool(glIsEnabled(GL_DEPTH_TEST))==live && !glIsEnabled(GL_DEPTH_CLAMP) && !glIsEnabled(GL_CULL_FACE)
              && bool(glIsEnabled(GL_RASTERIZER_DISCARD))!=live,"host raster tests");
        check(bound(GL_DEPTH_FUNC)==GL_GEQUAL && bool(bound(GL_DEPTH_WRITEMASK))==live,"host depth state");
        GLdouble range[2]{};
        glGetDoublev(GL_DEPTH_RANGE,range);
        check(bound(GL_CLIP_ORIGIN)==GL_UPPER_LEFT && bound(GL_CLIP_DEPTH_MODE)==GL_ZERO_TO_ONE &&
              range[0]==.75 && range[1]==.25,"host clip and depth range");
        GLint mode[2]{};
        glGetIntegerv(GL_POLYGON_MODE,mode);
        check(bound(GL_CULL_FACE_MODE)==GL_FRONT && bound(GL_FRONT_FACE)==GL_CW &&
              mode[0]==(live?GL_FILL:GL_LINE),"host polygon state");
        check(!gl.errors && glGetError()==GL_NO_ERROR,"driver error");
    }

    void close(Device& device,bool failed=false)
    {
        gl.UseProgram(0);
        if (!failed) device.retire(shader);
        gl.DeleteFramebuffers(2,fbos);
        glDeleteTextures(2,images);
        proc<PFNGLDELETESAMPLERSPROC>("glDeleteSamplers")(2,samplers);
        gl.DeleteBuffers(2,buffers);
        gl.DeleteVertexArrays(1,&vao);
    }
};

constexpr sun::Matrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
Face quad(float x)
{
    Face f;
    f.key={{1,2,3},0,7};
    f.indices=f.reference={0,1,2,2,3,0};
    f.positions={-.5f,-.5f,0,1, .5f,-.5f,0,1, .5f,.5f,0,1, -.5f,.5f,0,1};
    f.state={identity,identity};
    f.state.relative[12]=x;
    f.state.relative[14]=3576.f;
    f.state.clip[14]=-3576.f;
    f.baked=f.positions;
    for (unsigned i=0;i<4;++i)
    {
        f.baked[i*4]+=x;
        f.baked[i*4+2]=3576.f;
    }
    return f;
}

constexpr sun::Matrix obliqueClip{.835f,-.322f,.1613f,0, .537f,.52f,-.22f,0, 0,.4123f,.1439f,0,
                                 0,-.4123f*3576.f,-.1439f*3576.f,1};

// Compare the actual live link (with a white fragment output) to the
// unqualified baked reference over a whole oblique, depth-only cascade.
void obliqueLive(Context& gl)
{
    Device device(gl,96u<<20,1u<<20,true);
    SunCheck pass(device,wglGetProcAddress);
    Batch b{1,2,512,512,{quad(0)}};
    auto& face=b.faces.front();
    face.state.clip=obliqueClip;
    GLuint target{},depth{},vao{},buffers[2]{},program{};
    gl.CreateFramebuffers(1,&target);
    gl.CreateTextures(GL_TEXTURE_2D,1,&depth);
    gl.TextureStorage2D(depth,1,GL_DEPTH_COMPONENT24,b.width,b.height);
    gl.NamedFramebufferTexture(target,GL_DEPTH_ATTACHMENT,depth,0);
    gl.NamedFramebufferDrawBuffer(target,GL_NONE);
    gl.NamedFramebufferReadBuffer(target,GL_NONE);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,target);
    glViewport(0,0,b.width,b.height);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_DEPTH_CLAMP);
    glEnable(GL_CULL_FACE);
    const auto reference=device.program(R"(#version 460
layout(location=0) in vec3 position;
layout(location=0) uniform mat4 mvp;
void main(){ gl_Position=mvp*vec4(position.xyz,1.0); }
)",sun_shader::depthOnly,[&](GLuint p){program=p;});
    gl.CreateBuffers(2,buffers);
    gl.NamedBufferStorage(buffers[0],face.baked.size()*sizeof(float),face.baked.data(),0);
    gl.NamedBufferStorage(buffers[1],face.reference.size()*sizeof(GLushort),face.reference.data(),0);
    gl.CreateVertexArrays(1,&vao);
    gl.EnableVertexArrayAttrib(vao,0);
    gl.VertexArrayAttribFormat(vao,0,4,GL_FLOAT,GL_FALSE,0);
    gl.VertexArrayAttribBinding(vao,0,0);
    gl.VertexArrayVertexBuffer(vao,0,buffers[0],0,16);
    gl.VertexArrayElementBuffer(vao,buffers[1]);
    gl.BindVertexArray(vao);
    gl.UseProgram(program);
    gl.ProgramUniformMatrix4fv(program,0,1,GL_FALSE,obliqueClip.data());
    const auto read=[&]{
        std::vector<GLuint> data(b.width*b.height);
        gl.GetTextureImage(depth,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,GLsizei(data.size()*sizeof(GLuint)),data.data());
        return data;
    };
    glClear(GL_DEPTH_BUFFER_BIT);
    glDrawElements(GL_TRIANGLES,GLsizei(face.reference.size()),GL_UNSIGNED_SHORT,nullptr);
    const auto expected=read();
    check(std::count_if(expected.begin(),expected.end(),[](GLuint z){ return z!=0xffffffffu; })>20000,
          "oblique reference empty");
    glClear(GL_DEPTH_BUFFER_BIT);
    check(pass.drawLive(b) && !pass.liveFailed() && !pass.close(),"oblique live submission");
    check(read()==expected,"oblique live D24 mismatch");
    gl.UseProgram(0);
    device.retire(reference);
    gl.DeleteVertexArrays(1,&vao);
    gl.DeleteBuffers(2,buffers);
    gl.DeleteFramebuffers(1,&target);
    glDeleteTextures(1,&depth);
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR,"oblique live driver error");
}

// Fill all three budgets simultaneously. A narrow, disjoint strip at the
// very end of each stream makes a truncated upload or draw count observable.
void fillBudget(Batch& b)
{
    constexpr unsigned vertices=Batch::maxVertices/Batch::maxFaces;
    constexpr unsigned indices=Batch::maxIndices/Batch::maxFaces;
    constexpr float scale=2.f/Batch::maxFaces;
    b.faces.clear();
    for (unsigned i=0;i<Batch::maxFaces;++i)
    {
        float x=(i+.5f)*scale-1.f;
        auto f=quad(x);
        f.key.asset[1]=std::uint8_t(i+10);
        f.state.relative[0]=scale;
        for (unsigned j=0;j<4;++j) f.baked[4*j]=f.positions[4*j]*scale+x;
        f.positions.insert(f.positions.begin(),4*(vertices-4),0.f);
        f.baked.insert(f.baked.begin(),4*(vertices-4),0.f);
        for (unsigned j=3;j<4*(vertices-4);j+=4) f.positions[j]=f.baked[j]=1.f;
        for (auto& index:f.indices) index=std::uint16_t(index+vertices-4);
        f.indices.insert(f.indices.begin(),indices-6,0);
        f.reference=f.indices;
        b.faces.push_back(std::move(f));
    }
}

// Force one nonblocking busy result regardless of how quickly this GPU
// finishes. A positive timeout fails the test instead of silently waiting.
GLenum APIENTRY busy(GLsync,GLbitfield,GLuint64 timeout)
{
    return timeout ? GL_WAIT_FAILED : GL_TIMEOUT_EXPIRED;
}
GLsync APIENTRY noFence(GLenum,GLbitfield) { return nullptr; }

void runLive(Context& gl,bool coherent,bool failFence=false)
{
    Device device(gl,96u<<20,1u<<20,coherent);
    SunCheck pass(device,wglGetProcAddress);
    Host host(gl,device);
    GLuint depth{};
    gl.CreateTextures(GL_TEXTURE_2D,1,&depth);
    gl.TextureStorage2D(depth,1,GL_DEPTH_COMPONENT24,8,8);
    gl.NamedFramebufferTexture(host.fbos[0],GL_DEPTH_ATTACHMENT,depth,0);
    glViewport(0,0,8,8);
    glScissor(0,0,8,8);
    glDisable(GL_RASTERIZER_DISCARD);
    glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    const GLfloat clear=.125f,black[4]{};
    gl.ClearNamedFramebufferfv(host.fbos[0],GL_COLOR,0,black);
    gl.ClearNamedFramebufferfv(host.fbos[0],GL_DEPTH,0,&clear);
    glScissor(1,1,6,6);
    host.verify(true);

    // Both placements share a stream. The host uses ZERO_TO_ONE, a reversed
    // [.75,.25] depth range, GEQUAL and a scissor narrower than the quads.
    Batch b{1,1,8,8,{quad(-.5f),quad(.5f)}};
    for (auto& f:b.faces) { f.baked.clear(); f.reference.clear(); }
    b.faces[0].state.relative[14]+=.25f;
    b.faces[1].state.relative[14]+=.75f;
    auto verifyPixels=[&](float right){
        host.verify(true);
        GLfloat z[64]{};
        GLubyte rgba[256]{};
        gl.GetTextureImage(depth,0,GL_DEPTH_COMPONENT,GL_FLOAT,sizeof(z),z);
        gl.GetTextureImage(host.images[0],0,GL_RGBA,GL_UNSIGNED_BYTE,sizeof(rgba),rgba);
        for (int i=0;i<64;++i)
        {
            const auto x=i%8,y=i/8;
            const bool hit=x>0 && x<7 && y>=2 && y<6;
            const float expected=hit ? (x<4 ? .625f : right) : clear;
            check(std::abs(z[i]-expected)<.000001f,"live D24 placement or scissor");
            for (int c=0;c<4;++c)
                check(rgba[4*i+c]==(hit?255:0),"live white or untouched background");
        }
    };
    auto bad=b;
    bad.faces[1].positions[0]+=.25f;
    check(pass.readyLive() && !pass.drawLive(bad),"conflicting live geometry");
    bad=b;
    bad.faces.back().indices[2]=4;
    check(!pass.drawLive(bad),"invalid live index");
    bad=b;
    bad.faces.back().state.clip[5]=std::numeric_limits<float>::infinity();
    check(!pass.drawLive(bad),"invalid live matrix");
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    check(!pass.drawLive(b),"live draw on default framebuffer");
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,host.fbos[0]);
    check(!device.counters().uploads && device.nextReceipt().serial==1,"invalid live batch submitted");
    const auto receipt=device.nextReceipt();
    auto fence=gl.FenceSync;
    if (failFence) gl.FenceSync=noFence;
    check(pass.drawLive(b),"missing live draw or replay after failed fence");
    gl.FenceSync=fence;
    if (failFence)
    {
        check(pass.liveFailed() && !pass.readyLive() && !pass.drawLive(b),"unsafe reuse after lost fence");
        verifyPixels(.375f);
        glDeleteTextures(1,&depth);
        host.close(device,true);
        return; // Failed device is discarded with its context.
    }

    const auto first=device.counters();
    check(!pass.liveFailed() && first.uploads==4 &&
          first.bytes==64+12+2*sizeof(arena::Indexed)+3*sizeof(sun::State),
          "live pass duplicated geometry or uploaded a reference stream");
    auto wait=gl.ClientWaitSync;
    gl.ClientWaitSync=busy;
    Batch comparison{2,0,8,8,{quad(-.5f),quad(.5f)}};
    check(!pass.readyLive() && !pass.drawLive(b) && !pass.submit(comparison) &&
          !pass.collect() && !device.counters().waits,"pending live work blocked or was replaced");
    gl.ClientWaitSync=wait;
    device.wait(receipt);
    check(pass.readyLive() && !pass.collect(),"live result reported as comparison");
    verifyPixels(.375f);

    // Exercise live -> comparison -> live without losing a private result.
    const auto reference=device.nextReceipt();
    check(pass.submit(comparison),"private pass after live");
    device.wait(reference);
    check(!pass.readyLive() && !pass.drawLive(b),"uncollected comparison overwritten");
    auto r=pass.collect();
    check(r && !r->changed && r->samples==32 && !r->uploads && r->hits==2,"shared sun geometry");
    verifyPixels(.375f);

    // The host rejects the new left depth and accepts the nearer right side.
    // This also catches an illicit clear between submissions.
    const auto before=device.counters().uploads;
    ++b.display;
    b.faces[0].state.relative[14]+=.25f;
    b.faces[1].state.relative[14]-=.75f;
    check(pass.drawLive(b) && !pass.liveFailed() && device.counters().uploads==before+2,
          "live placement update reuploaded geometry");
    check(!pass.close(),"pending live close reported query result");
    verifyPixels(.75f);
    glDeleteTextures(1,&depth);
    host.close(device);
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR,"GL error on live close");
}

void run(Context& gl,bool coherent)
{
    Device device(gl,96u<<20,1u<<20,coherent);
    SunCheck pass(device,wglGetProcAddress);
    Host host(gl,device);
    Batch b{1,0,256,128,{}};
    check(!pass.submit(b) && !pass.collect(),"empty sun batch");
    b.faces={quad(-.5f),quad(.5f)};
    auto invalid=[&](Batch bad){
        try { pass.submit(bad); }
        catch (const std::invalid_argument&) { host.verify(); return; }
        throw std::runtime_error("invalid sun batch accepted");
    };
    {
        auto bad=b;
        bad.faces.back().indices[4]=4;
        invalid(bad);
        bad=b;
        bad.faces[0].reference[2]=4;
        invalid(bad);
        bad=b;
        bad.faces[0].baked.pop_back();
        invalid(bad);
        bad=b;
        bad.faces.resize(Batch::maxFaces+1,b.faces[0]);
        invalid(bad);
    }
    GLuint query{};
    gl.GenQueries(1,&query);
    proc<PFNGLBEGINQUERYPROC>("glBeginQuery")(GL_SAMPLES_PASSED,query);
    check(!pass.submit(b),"overwrote active host query");
    proc<PFNGLENDQUERYPROC>("glEndQuery")(GL_SAMPLES_PASSED);
    gl.DeleteQueries(1,&query);
    host.verify();

    auto draw=[&](unsigned covered,unsigned changed){
        ++b.display;
        auto receipt=device.nextReceipt();
        check(pass.submit(b) && !pass.submit(b),"submit or outstanding result guard");
        host.verify();
        device.wait(receipt);
        auto r=pass.collect();
        check(r && !pass.collect() && r->display==b.display && r->cascade==b.cascade &&
              r->faces==b.faces.size(),"sun receipt identity");
        if (r->samples!=covered || r->changed!=changed)
        {
            std::cerr << "display " << b.display << " covered " << r->samples << '/' << covered
                      << " changed " << r->changed << '/' << changed << '\n';
            throw std::runtime_error("unexpected D24 result");
        }
        host.verify();
        return *r;
    };

    // Adjacent quads share a local stream. Only their placements differ.
    auto quarter=b.width*b.height/4;
    auto first=draw(2*quarter,0);
    check(first.uploads==1 && first.hits==1,"one mesh for two placements");
    auto reused=draw(2*quarter,0);
    check(!reused.uploads && reused.hits==2,"unchanged positions reuploaded");

    // Axis-aligned quads with power-of-two coefficients hid a large
    // depth discrepancy at oblique sun angles on the viewer driver.
    {
        Batch oblique{++b.display,2,512,512,{quad(0)}};
        auto& f=oblique.faces.front();
        f.state.clip=obliqueClip;
        auto receipt=device.nextReceipt();
        check(pass.submit(oblique),"oblique sun submit");
        device.wait(receipt);
        auto r=pass.collect();
        check(r && r->samples>20000 && !r->changed,"oblique sun comparison");
        host.verify();
    }

    // Same silhouette, wrong depth on one half.
    b.faces[1].state.relative[14]+=.125f;
    draw(2*quarter,quarter);
    b.faces[1]=quad(.5f);
    // Bad reference winding must leave clear depth on that side only.
    b.faces[0].reference={0,2,1,2,0,3};
    draw(quarter,quarter);
    b.faces[0]=quad(-.5f);
    // Near clamp passes at zero. Far clamp equals clear depth and fails LESS.
    b.faces[0].state.clip[14]=-3578.f;
    b.faces[1].state.clip[14]=-3574.f;
    draw(quarter,0);
    for (auto& f:b.faces) f.state.clip[12]=4.f;
    draw(0,0);

    // Nonzero base vertex and first index for a different local stream.
    // 2^-23 in clip Z is one code at this depth in the D24 target.
    b.width=128; b.height=64; b.cascade=1;
    quarter=b.width*b.height/4;
    b.faces={quad(-.5f),quad(.5f)};
    auto& right=b.faces[1];
    ++right.key.face;
    right.state.relative[14]=right.state.clip[14]=0;
    for (unsigned i=0;i<4;++i)
    {
        right.positions[i*4+2]=.25f+0x1p-23f;
        right.baked[i*4+2]=.25f;
    }
    draw(2*quarter,quarter);
    for (unsigned i=0;i<4;++i) right.baked[i*4+2]=right.positions[i*4+2];
    draw(2*quarter,0);

    fillBudget(b);
    {
        auto bad=b;
        bad.faces.back().positions.insert(bad.faces.back().positions.end(),{0,0,0,1});
        bad.faces.back().baked.insert(bad.faces.back().baked.end(),{0,0,0,1});
        invalid(bad);
        bad=b;
        bad.faces.back().indices.insert(bad.faces.back().indices.end(),3,0);
        bad.faces.back().reference=bad.faces.back().indices;
        invalid(bad);
    }
    auto full=draw(2*quarter,0);
    check(full.uploads==Batch::maxFaces && !full.hits && full.indices==Batch::maxIndices,"full batch upload");
    ++b.display;
    check(pass.submit(b),"final submission");
    auto last=pass.close();
    check(last && last->display==b.display && last->changed==0 && last->samples==2*quarter &&
          !last->uploads && last->hits==Batch::maxFaces,
          "pending comparison at close");
    host.verify();
    host.close(device);
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR,"GL error on close");
}
}

int main()
{
    try
    {
        {
            Context gl;
            obliqueLive(gl);
        }
        for (bool coherent:{true,false})
        {
            Context gl;
            run(gl,coherent);
            runLive(gl,coherent);
        }
        {
            Context gl;
            runLive(gl,true,true);
        }
        std::cout << "PASS M5 solid sun D24, one-code difference, depth clamp, culling, shared placements, "
                     "resize, full batch, borrowed D24 + white, busy and lost fences, state restoration, both mappings\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
