// SPDX-License-Identifier: GPL-3.0-or-later
#include "device.h"
#include <array>
#include <cmath>
#include <thread>

#define APIS(X) \
 X(CREATETEXTURES,CreateTextures) X(TEXTURESTORAGE2D,TextureStorage2D) X(TEXTUREPARAMETERI,TextureParameteri) \
 X(GETTEXTURELEVELPARAMETERIV,GetTextureLevelParameteriv) X(COPYIMAGESUBDATA,CopyImageSubData) \
 X(CREATEFRAMEBUFFERS,CreateFramebuffers) X(DELETEFRAMEBUFFERS,DeleteFramebuffers) \
 X(NAMEDFRAMEBUFFERTEXTURE,NamedFramebufferTexture) X(NAMEDFRAMEBUFFERDRAWBUFFER,NamedFramebufferDrawBuffer) \
 X(NAMEDFRAMEBUFFERREADBUFFER,NamedFramebufferReadBuffer) X(CHECKNAMEDFRAMEBUFFERSTATUS,CheckNamedFramebufferStatus) \
 X(GETNAMEDFRAMEBUFFERATTACHMENTPARAMETERIV,GetNamedFramebufferAttachmentParameteriv) \
 X(BINDFRAMEBUFFER,BindFramebuffer) X(CLEARTEXIMAGE,ClearTexImage) X(GETQUERYIV,GetQueryiv) \
 X(ISENABLEDI,IsEnabledi) X(GETBOOLEANI_V,GetBooleani_v) X(GETINTEGERI_V,GetIntegeri_v) \
 X(COLORMASKI,ColorMaski) X(ENABLEI,Enablei) X(DISABLEI,Disablei) X(BLENDEQUATIONSEPARATEI,BlendEquationSeparatei) \
 X(PROGRAMUNIFORM2F,ProgramUniform2f) X(BEGINQUERY,BeginQuery) X(ENDQUERY,EndQuery) \
 X(CREATEPROGRAM,CreateProgram) X(CREATESHADER,CreateShader) X(SHADERSOURCE,ShaderSource) \
 X(COMPILESHADER,CompileShader) X(ATTACHSHADER,AttachShader) X(LINKPROGRAM,LinkProgram) \
 X(DELETESHADER,DeleteShader) X(GETPROGRAMIV,GetProgramiv) X(DELETEPROGRAM,DeleteProgram) \
 X(CREATESAMPLERS,CreateSamplers) X(DELETESAMPLERS,DeleteSamplers) X(SAMPLERPARAMETERI,SamplerParameteri) \
 X(BINDSAMPLER,BindSampler) X(BINDTEXTUREUNIT,BindTextureUnit) X(ACTIVETEXTURE,ActiveTexture) \
 X(CREATEBUFFERS,CreateBuffers) X(DELETEBUFFERS,DeleteBuffers) X(NAMEDBUFFERSTORAGE,NamedBufferStorage) \
 X(NAMEDBUFFERSUBDATA,NamedBufferSubData) X(GETNAMEDBUFFERSUBDATA,GetNamedBufferSubData) \
 X(BINDBUFFER,BindBuffer) X(BINDBUFFERRANGE,BindBufferRange) X(BINDBUFFERBASE,BindBufferBase) \
 X(GETINTEGER64I_V,GetInteger64i_v) X(DISPATCHCOMPUTE,DispatchCompute) X(MEMORYBARRIER,MemoryBarrier) \
 X(USEPROGRAM,UseProgram) X(FENCESYNC,FenceSync) X(DELETESYNC,DeleteSync) X(CLIENTWAITSYNC,ClientWaitSync)
#define DECL(type,func) static PFNGL##type##PROC gl##func;
APIS(DECL)
#undef DECL
#include "../../../indra/newview/render_extract/whole_avatar.h"
#include "../../../indra/newview/render_extract/whole_gpu.h"
using namespace render_extract;

namespace
{
constexpr unsigned displays=12;

// Two self strips along opposite screen edges. An unrelated opaque surface
// covers a slice of the left strip, including its forward surface. The first
// display has no self, the second is full to the corners. The last resizes.
unsigned expected(unsigned frame, unsigned x, unsigned y, unsigned w, unsigned h)
{
    if (frame==1) return 0;
    if (frame==2) return 1;
    if (x>=6 && x<12) return 0;
    const bool body=x<18;
    const bool alpha=(body && y<h/2) || x>=w-18;
    return unsigned(body)+2*unsigned(alpha);
}

void checkFile()
{
    std::ifstream input("whole.bin",std::ios::binary);
    char magic[8]{};
    input.read(magic,sizeof(magic));
    require(std::string(magic,8)==std::string("M1WA\1\0\0\0",8),"binary signature");
    for (unsigned frame=1;frame<=displays;++frame)
    {
        WholeHeader row;
        input.read(reinterpret_cast<char*>(&row),sizeof(row));
        const unsigned w=frame==displays ? 1280 : 67, h=frame==displays ? 800 : 35;
        require(input && row.display==frame && row.frame==100+frame && row.width==w && row.height==h &&
                row.pixels<=w*h && row.outside==w*h-row.pixels && row.measured==1 &&
                row.ambient==row.outside*(frame%2 ? 64 : 192),"header or outside control");
        std::vector<unsigned> flags(w*h,0);
        for (unsigned i=0;i<row.pixels;++i)
        {
            std::uint32_t r[4]{};
            input.read(reinterpret_cast<char*>(r),sizeof(r));
            const auto x=r[0]&65535, y=(r[0]>>16)&16383;
            require(input && x<w && y<h && !flags[y*w+x] && (r[0]>>30),"duplicate, empty or off-screen pixel");
            flags[y*w+x]=r[0]>>30;
            // Independent IEEE binary16 values for pre, post, live, fresh,
            // final and the maximum surviving forward alpha.
            const unsigned last=(frame%2 ? 0x3400u : 0x3a00u) | ((r[0]&0x80000000u) ? 0x38000000u : 0u);
            require(r[1]==0x38002c00u && r[2]==0x34003000u && r[3]==last,"wrong packed light values");
        }
        for (unsigned y=0;y<h;++y)
            for (unsigned x=0;x<w;++x)
                require(flags[y*w+x]==expected(frame,x,y,w,h),"wrong self footprint");
    }
    require(input.peek()==std::char_traits<char>::eof(),"trailing records");
}

void roundtrip(Device& d)
{
    std::ofstream("lamp.frag") << R"(#version 460 core
layout(location=0) uniform vec2 params;
layout(binding=3) uniform sampler2D lamp;
layout(location=0) out vec4 colour;
void main() {
    colour=params.y<0. ? texelFetch(lamp,ivec2(0),0) : vec4(.25,.25,.25,params.y);
})";
    const GLuint program=d.link({{GL_VERTEX_SHADER,"quad.vert"},{GL_FRAGMENT_SHADER,"lamp.frag"}});
    glUseProgram(program);
    auto clear=[](GLuint name,float value){
        const float rgba[4]{value,value,value,1.f};
        glClearTexImage(name,0,GL_RGBA,GL_FLOAT,rgba);
    };
    GLuint lamp=0, fresh=0, sampler=0, ssbo[2]{};
    whole_detail::allocate(lamp,GL_RGBA16F,1,1);
    whole_detail::allocate(fresh,GL_RGBA16F,1,1);
    clear(lamp,.125f);
    clear(fresh,.25f);
    glBindTextureUnit(3,lamp);
    glActiveTexture(GL_TEXTURE5);
    glCreateSamplers(1,&sampler);
    glBindSampler(4,sampler);
    glCreateBuffers(2,ssbo);
    glNamedBufferStorage(ssbo[0],16384,nullptr,0);
    glNamedBufferStorage(ssbo[1],1024,nullptr,0);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER,8,ssbo[0],4096,1024);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,ssbo[1]);
    std::ofstream file("whole.bin",std::ios::binary);
    file.write("M1WA\1\0\0\0",8);
    WholeGpu gpu;
    GLuint colour=0, depth=0, fbo=0;
    glCreateFramebuffers(1,&fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
    for (unsigned frame=1;frame<=displays;++frame)
    {
        const int w=frame==displays ? 1280 : 67, h=frame==displays ? 800 : 35;
        if (frame==1 || frame==displays)
        {
            if (depth) glDeleteTextures(1,&depth);
            if (colour) glDeleteTextures(1,&colour);
            whole_detail::allocate(depth,GL_DEPTH_COMPONENT24,w,h);
            whole_detail::allocate(colour,GL_RGBA16F,w,h);
            glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,depth,0);
            glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,colour,0);
            require(glCheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"screen FBO");
        }
        glViewport(0,0,w,h);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LEQUAL);
        glDisablei(GL_BLEND,0);
        glColorMaski(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        glBlendEquationSeparatei(0,GL_FUNC_ADD,GL_FUNC_ADD);
        glEnable(GL_SCISSOR_TEST);
        const float farDepth=1;
        glClearTexImage(depth,0,GL_DEPTH_COMPONENT,GL_FLOAT,&farDepth);
        require(wholeBegin(w,h,depth),"collector start");
        auto draw=[&](bool self,int x,int width,int height,float z,float a){
            glScissor(x,0,width,height);
            glProgramUniform2f(program,0,z,a);
            wholeDraw(self,[]{glDrawArrays(GL_TRIANGLES,0,3);});
        };
        if (frame>1) draw(true,0,frame==2 ? w : 18,h,.5f,1.f);
        if (frame>2) draw(false,6,6,h,.125f,1.f);
        wholeEndOpaque();
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        clear(colour,.0625f);
        require(gpu.prepare(w,h,colour),"compute compile or allocation");
        glProgramUniform2f(program,0,.1f,-1.f);
        require(gpu.compare(3,lamp,fresh,[]{glDrawArrays(GL_TRIANGLES,0,3);}),"lamp pair");
        clear(colour,.5f);
        gpu.post(colour);
        wholeBeginAlpha();
        if (frame>2)
        {
            glEnable(GL_SCISSOR_TEST);
            draw(true,0,18,h/2,.375f,.5f);
            draw(true,w-18,18,h,.375f,.5f);
            glDisable(GL_SCISSOR_TEST);
        }
        wholeEndAlpha();
        clear(colour,frame%2 ? .25f : .75f);
        WholeHeader row;
        row.display=frame;
        row.frame=frame+100;
        row.opaque=wholeOpaqueDraws();
        row.alpha=wholeAlphaDraws();
        row.measured=row.candidates=row.refreshed=1;
        row.facing=1.f;
        row.lowX=row.highX=3;
        row.lowY=1;
        row.highY=float(h-1);
        row.span=6;
        gpu.submit(file,row,colour,wholeSceneDepth(),wholeOpaqueDepth(),wholeAlphaCoverage());
        GLint current=0,active=0,tex=0,bound=0,base=0,generic=0,target=0;
        GLint64 start=0,bytes=0;
        glGetIntegerv(GL_CURRENT_PROGRAM,&current);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
        glGetIntegeri_v(GL_TEXTURE_BINDING_2D,3,&tex);
        glGetIntegeri_v(GL_SAMPLER_BINDING,4,&bound);
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,8,&base);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,8,&start);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,8,&bytes);
        require(GLuint(current)==program && active==GL_TEXTURE5 && GLuint(tex)==lamp && GLuint(bound)==sampler &&
                GLuint(target)==fbo && GLuint(base)==ssbo[0] && GLuint(generic)==ssbo[1] &&
                start==4096 && bytes==1024,"compute state leak");
    }
    gpu.drain(true);
    gpu.release();
    wholeRelease();
    file.close();
    require(file.good(),"trace output");
    checkFile();
    std::cout << "PASS. " << displays << " linked compute displays, lamp pair, pixel flags, edge coverage, resize and whole.bin readback.\n";
}
}

int main() try
{
    Device d;
#define LOAD(type,func) gl##func = reinterpret_cast<PFNGL##type##PROC>(wglGetProcAddress("gl" #func)); require(gl##func != nullptr, "gl" #func);
    APIS(LOAD)
#undef LOAD
    std::ofstream("quad.vert") << R"(#version 460 core
layout(location=0) uniform vec2 params;
void main() {
    vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    gl_Position=vec4(p*2.-1.,params.x*2.-1.,1.);
})";
    std::ofstream("quad.frag") << R"(#version 460 core
layout(location=0) uniform vec2 params;
layout(location=0) out vec4 colour;
void main() {
    if (gl_FragCoord.x<1. || params.y<0.) discard;
    colour=vec4(0.25,0.5,1.0,params.y);
})";
    const GLuint program=d.link({{GL_VERTEX_SHADER,"quad.vert"},{GL_FRAGMENT_SHADER,"quad.frag"}});
    d.UseProgram(program);
    GLuint vao=0;
    d.CreateVertexArrays(1,&vao);
    d.BindVertexArray(vao);
    constexpr int n=16;
    GLuint live=0, depth=0, colour=0;
    whole_detail::allocate(depth,GL_DEPTH_COMPONENT24,n,n);
    whole_detail::allocate(colour,GL_RGBA16F,n,n);
    glCreateFramebuffers(1,&live);
    glNamedFramebufferTexture(live,GL_COLOR_ATTACHMENT0,colour,0);
    glNamedFramebufferTexture(live,GL_DEPTH_ATTACHMENT,depth,0);
    require(glCheckNamedFramebufferStatus(live,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"live FBO");
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,live);
    glViewport(0,0,n,n);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    const float farDepth=1;
    glClearTexImage(depth,0,GL_DEPTH_COMPONENT,GL_FLOAT,&farDepth);
    glClearTexImage(colour,0,GL_RGBA,GL_FLOAT,nullptr);
    auto readDepth=[&](GLuint name) {
        std::array<float,n*n> z{};
        d.GetTextureImage(name,0,GL_DEPTH_COMPONENT,GL_FLOAT,sizeof(z),z.data());
        return z;
    };
    auto readColour=[&](GLuint name) {
        std::array<float,n*n*4> rgba{};
        d.GetTextureImage(name,0,GL_RGBA,GL_FLOAT,sizeof(rgba),rgba.data());
        return rgba;
    };
    unsigned calls=0;
    auto submit=[&](bool self,float z,float a) {
        glProgramUniform2f(program,0,z,a);
        wholeDraw(self,[&]{++calls; glDrawArrays(GL_TRIANGLES,0,3);});
    };
    submit(true,.5f,-1.f);
    require(calls==1 && !wholeActive(),"inactive draw");
    require(!wholeBegin(n,n,colour) && !wholeBegin(n,n-1,depth),"bad source");
    require(wholeBegin(n,n,depth) && wholeActive(),"begin");
    bool isolated=false;
    std::thread([&]{ isolated=!wholeActive(); wholeRelease(); }).join();
    require(isolated && wholeActive(),"thread isolation");
    glEnable(GL_SCISSOR_TEST);
    glScissor(0,0,8,n);
    submit(false,.25f,1.f);
    glDisable(GL_SCISSOR_TEST);
    submit(true,.75f,1.f);
    submit(true,.5f,1.f);
    submit(true,.125f,-1.f);
    require(calls==8 && wholeOpaqueDraws()==3,"opaque submissions");
    GLuint query=0;
    d.GenQueries(1,&query);
    glBeginQuery(GL_SAMPLES_PASSED,query);
    submit(true,.75f,-1.f);
    glEndQuery(GL_SAMPLES_PASSED);
    d.DeleteQueries(1,&query);
    require(calls==9,"query replay");
    wholeEndOpaque();
    require(!wholeActive() && wholeSceneDepth() && wholeOpaqueDepth(),"opaque names");
    const auto scene=readDepth(wholeSceneDepth()), self=readDepth(wholeOpaqueDepth());
    require(scene==readDepth(depth),"snapshot");
    int visible=0;
    for (int i=0;i<n*n;++i)
    {
        if (self[i]<1.f && scene[i]==self[i]) ++visible;
        if (i%n==0) require(self[i]==1.f && scene[i]==1.f,"fragment discard");
        else if (i%n<8) require(scene[i]<self[i],"non-self occluder");
    }
    require(visible==n*8,"visible mask");
    glClearTexImage(depth,0,GL_DEPTH_COMPONENT,GL_FLOAT,&farDepth);
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisablei(GL_BLEND,0);
    glEnablei(GL_BLEND,1);
    glBlendEquationSeparatei(0,GL_FUNC_ADD,GL_FUNC_REVERSE_SUBTRACT);
    glColorMaski(0,GL_FALSE,GL_TRUE,GL_FALSE,GL_FALSE);
    glColorMaski(1,GL_TRUE,GL_FALSE,GL_TRUE,GL_FALSE);
    wholeBeginAlpha();
    submit(true,.375f,.5f);
    submit(true,.18f,0.f);
    submit(true,.36f,.25f);
    submit(false,.10f,1.f);
    require(wholeAlphaDraws()==3 && calls==16,"alpha submissions");
    glColorMaski(0,GL_FALSE,GL_FALSE,GL_FALSE,GL_TRUE);
    submit(true,.10f,1.f);
    require(wholeAlphaDraws()==3 && calls==17,"glow changed coverage");
    glColorMaski(0,GL_FALSE,GL_TRUE,GL_FALSE,GL_FALSE);
    GLint draw=0, read=0, test=0, rgb=0, alpha=0;
    GLboolean write=GL_TRUE, mask[4]{}, mask1[4]{};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
    glGetIntegerv(GL_DEPTH_FUNC,&test);
    glGetBooleanv(GL_DEPTH_WRITEMASK,&write);
    glGetBooleani_v(GL_COLOR_WRITEMASK,0,mask);
    glGetBooleani_v(GL_COLOR_WRITEMASK,1,mask1);
    glGetIntegeri_v(GL_BLEND_EQUATION_RGB,0,&rgb);
    glGetIntegeri_v(GL_BLEND_EQUATION_ALPHA,0,&alpha);
    require(GLuint(draw)==live && !read && !glIsEnabled(GL_DEPTH_TEST) && !write && test==GL_GREATER,"live depth state");
    require(!glIsEnabledi(GL_BLEND,0) && glIsEnabledi(GL_BLEND,1) && rgb==GL_FUNC_ADD &&
            alpha==GL_FUNC_REVERSE_SUBTRACT && !mask[0] && mask[1] && !mask[2] && !mask[3] &&
            mask1[0] && !mask1[1] && mask1[2] && !mask1[3],"blend or colour mask leaked");
    wholeEndAlpha();
    require(wholeAlphaCoverage() && !wholeActive(),"alpha name");
    const auto coverage=readColour(wholeAlphaCoverage());
    for (int i=0;i<n*n;++i)
        require(coverage[4*i+3]==(i%n>=8 ? .5f : 0.f),"alpha test, occlusion or nearest transparent hole");
    require(scene==readDepth(wholeSceneDepth()) && readDepth(depth)[9]==1.f,"depth pollution");
    glEnable(GL_SCISSOR_TEST);
    glScissor(0,0,1,1);
    require(wholeBegin(n,n,depth),"reuse");
    wholeEndOpaque();
    wholeBeginAlpha();
    wholeEndAlpha();
    require(readDepth(wholeOpaqueDepth())[9]==1.f && readColour(wholeAlphaCoverage())[4*9+3]==0.f,"stale frame");
    // Let the original draw do nothing, then exercise the diagnostic call
    // with an enabled blend state and a callback that fails after drawing.
    const auto liveColour=readColour(colour);
    const auto liveDepth=readDepth(depth);
    glDisable(GL_SCISSOR_TEST);
    glEnablei(GL_BLEND,0);
    glBlendFunc(GL_ZERO,GL_ZERO);
    require(wholeBegin(n,n,depth),"exception control");
    wholeEndOpaque();
    wholeBeginAlpha();
    int invocations=0;
    try
    {
        wholeDraw(true,[&]{
            if (++invocations==1) return;
            glProgramUniform2f(program,0,.4f,.75f);
            glDrawArrays(GL_TRIANGLES,0,3);
            throw 1;
        });
    }
    catch (int) {}
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw);
    require(invocations==2 && GLuint(draw)==live && wholeActive() && glIsEnabledi(GL_BLEND,0),
            "exception restoration");
    wholeEndAlpha();
    require(readColour(wholeAlphaCoverage())[4*9+3]==.75f &&
            liveDepth==readDepth(depth) && liveColour==readColour(colour),"private writes");
    GLuint resized=0;
    whole_detail::allocate(resized,GL_DEPTH_COMPONENT24,n*2,n);
    require(wholeBegin(n*2,n,resized),"resize");
    wholeRelease();
    wholeRelease();
    require(!wholeActive() && !wholeOpaqueDepth() && !wholeAlphaCoverage() &&
            glIsTexture(depth) && glIsTexture(resized),"ownership");
    roundtrip(d);
    require(d.errors==0 && glGetError()==GL_NO_ERROR,"GL errors");
    std::cout << "PASS. Opaque D24 identity, hidden self rejection, alpha coverage, GL state, resize and release.\n";
    return 0;
}
catch(const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
