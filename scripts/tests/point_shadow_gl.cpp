// SPDX-License-Identifier: GPL-3.0-or-later
// Private WGL/SDL fixture. The Python harness supplies the existing core context and replaces
// only viewer-specific mesh sourcing and the accounting layer with small test doubles.
#if defined(_WIN32)
#include "context_win32.h"
#define LL_WINDOWS 1
#else
#include "context_sdl.h"
#define LL_LINUX 1
#define LL_SDL2 1
#endif
#include <memory>
#include <set>
#include <map>
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <vector>
#include <string>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <chrono>
#include <fstream>

#define ENTRY_POINTS(X) \
    X(glGetStringi,PFNGLGETSTRINGIPROC) \
    X(glTextureStorage2D,PFNGLTEXTURESTORAGE2DPROC) \
    X(glTextureSubImage2D,PFNGLTEXTURESUBIMAGE2DPROC) \
    X(glGetInternalformativ,PFNGLGETINTERNALFORMATIVPROC) \
    X(glActiveTexture,PFNGLACTIVETEXTUREPROC) \
    X(glAttachShader,PFNGLATTACHSHADERPROC) \
    X(glBindAttribLocation,PFNGLBINDATTRIBLOCATIONPROC) \
    X(glBindBuffer,PFNGLBINDBUFFERPROC) \
    X(glBindBufferBase,PFNGLBINDBUFFERBASEPROC) \
    X(glBindBufferRange,PFNGLBINDBUFFERRANGEPROC) \
    X(glBindFramebuffer,PFNGLBINDFRAMEBUFFERPROC) \
    X(glBindSampler,PFNGLBINDSAMPLERPROC) \
    X(glBindTextureUnit,PFNGLBINDTEXTUREUNITPROC) \
    X(glBindVertexArray,PFNGLBINDVERTEXARRAYPROC) \
    X(glBlendEquationSeparatei,PFNGLBLENDEQUATIONSEPARATEIPROC) \
    X(glBlendEquationi,PFNGLBLENDEQUATIONIPROC) \
    X(glCheckNamedFramebufferStatus,PFNGLCHECKNAMEDFRAMEBUFFERSTATUSPROC) \
    X(glClearBufferfv,PFNGLCLEARBUFFERFVPROC) \
    X(glClearBufferuiv,PFNGLCLEARBUFFERUIVPROC) \
    X(glClearNamedBufferData,PFNGLCLEARNAMEDBUFFERDATAPROC) \
    X(glClearTexImage,PFNGLCLEARTEXIMAGEPROC) \
    X(glClearTexSubImage,PFNGLCLEARTEXSUBIMAGEPROC) \
    X(glColorMaski,PFNGLCOLORMASKIPROC) \
    X(glCompileShader,PFNGLCOMPILESHADERPROC) \
    X(glCreateBuffers,PFNGLCREATEBUFFERSPROC) \
    X(glCreateFramebuffers,PFNGLCREATEFRAMEBUFFERSPROC) \
    X(glCreateProgram,PFNGLCREATEPROGRAMPROC) \
    X(glCreateSamplers,PFNGLCREATESAMPLERSPROC) \
    X(glCreateShader,PFNGLCREATESHADERPROC) \
    X(glCreateTextures,PFNGLCREATETEXTURESPROC) \
    X(glCreateVertexArrays,PFNGLCREATEVERTEXARRAYSPROC) \
    X(glDeleteBuffers,PFNGLDELETEBUFFERSPROC) \
    X(glDeleteFramebuffers,PFNGLDELETEFRAMEBUFFERSPROC) \
    X(glDeleteProgram,PFNGLDELETEPROGRAMPROC) \
    X(glDeleteSamplers,PFNGLDELETESAMPLERSPROC) \
    X(glDeleteShader,PFNGLDELETESHADERPROC) \
    X(glDeleteVertexArrays,PFNGLDELETEVERTEXARRAYSPROC) \
    X(glDisablei,PFNGLDISABLEIPROC) \
    X(glDrawArraysInstanced,PFNGLDRAWARRAYSINSTANCEDPROC) \
    X(glDrawElementsInstanced,PFNGLDRAWELEMENTSINSTANCEDPROC) \
    X(glEnableVertexArrayAttrib,PFNGLENABLEVERTEXARRAYATTRIBPROC) \
    X(glEnablei,PFNGLENABLEIPROC) \
    X(glGetBooleani_v,PFNGLGETBOOLEANI_VPROC) \
    X(glGetInteger64i_v,PFNGLGETINTEGER64I_VPROC) \
    X(glGetIntegeri_v,PFNGLGETINTEGERI_VPROC) \
    X(glGetMultisamplefv,PFNGLGETMULTISAMPLEFVPROC) \
    X(glGetProgramInfoLog,PFNGLGETPROGRAMINFOLOGPROC) \
    X(glGetProgramiv,PFNGLGETPROGRAMIVPROC) \
    X(glGetShaderInfoLog,PFNGLGETSHADERINFOLOGPROC) \
    X(glGetShaderiv,PFNGLGETSHADERIVPROC) \
    X(glGetTextureSubImage,PFNGLGETTEXTURESUBIMAGEPROC) \
    X(glGetUniformfv,PFNGLGETUNIFORMFVPROC) \
    X(glGetUniformiv,PFNGLGETUNIFORMIVPROC) \
    X(glGetUniformLocation,PFNGLGETUNIFORMLOCATIONPROC) \
    X(glIsEnabledi,PFNGLISENABLEDIPROC) \
    X(glLinkProgram,PFNGLLINKPROGRAMPROC) \
    X(glMemoryBarrier,PFNGLMEMORYBARRIERPROC) \
    X(glMultiDrawElements,PFNGLMULTIDRAWELEMENTSPROC) \
    X(glNamedBufferData,PFNGLNAMEDBUFFERDATAPROC) \
    X(glNamedBufferStorage,PFNGLNAMEDBUFFERSTORAGEPROC) \
    X(glNamedBufferSubData,PFNGLNAMEDBUFFERSUBDATAPROC) \
    X(glNamedFramebufferDrawBuffer,PFNGLNAMEDFRAMEBUFFERDRAWBUFFERPROC) \
    X(glNamedFramebufferReadBuffer,PFNGLNAMEDFRAMEBUFFERREADBUFFERPROC) \
    X(glNamedFramebufferTexture,PFNGLNAMEDFRAMEBUFFERTEXTUREPROC) \
    X(glNamedFramebufferTextureLayer,PFNGLNAMEDFRAMEBUFFERTEXTURELAYERPROC) \
    X(glProgramUniform1f,PFNGLPROGRAMUNIFORM1FPROC) \
    X(glProgramUniform1i,PFNGLPROGRAMUNIFORM1IPROC) \
    X(glProgramUniform2f,PFNGLPROGRAMUNIFORM2FPROC) \
    X(glProgramUniform3fv,PFNGLPROGRAMUNIFORM3FVPROC) \
    X(glProgramUniform4fv,PFNGLPROGRAMUNIFORM4FVPROC) \
    X(glProgramUniformMatrix4fv,PFNGLPROGRAMUNIFORMMATRIX4FVPROC) \
    X(glProgramUniform4iv,PFNGLPROGRAMUNIFORM4IVPROC) \
    X(glSamplerParameteri,PFNGLSAMPLERPARAMETERIPROC) \
    X(glShaderSource,PFNGLSHADERSOURCEPROC) \
    X(glTextureParameteri,PFNGLTEXTUREPARAMETERIPROC) \
    X(glTextureStorage3D,PFNGLTEXTURESTORAGE3DPROC) \
    X(glTextureStorage3DMultisample,PFNGLTEXTURESTORAGE3DMULTISAMPLEPROC) \
    X(glUseProgram,PFNGLUSEPROGRAMPROC) \
    X(glVertexArrayAttribBinding,PFNGLVERTEXARRAYATTRIBBINDINGPROC) \
    X(glVertexArrayAttribFormat,PFNGLVERTEXARRAYATTRIBFORMATPROC) \
    X(glVertexArrayAttribIFormat,PFNGLVERTEXARRAYATTRIBIFORMATPROC) \
    X(glVertexArrayBindingDivisor,PFNGLVERTEXARRAYBINDINGDIVISORPROC) \
    X(glVertexArrayElementBuffer,PFNGLVERTEXARRAYELEMENTBUFFERPROC) \
    X(glVertexArrayVertexBuffer,PFNGLVERTEXARRAYVERTEXBUFFERPROC)

#if LL_WINDOWS
#define DECLARE(name,type) static type name;
ENTRY_POINTS(DECLARE)
#undef DECLARE
#endif

using U32=std::uint32_t;
using U64=std::uint64_t;
using LLVector3=std::array<float,3>;
class LLViewerTexture { public: GLuint name; };
struct LLTimer { static double getTotalSeconds() { return 0.; } };
struct LLFrameTimer { static U32 getFrameCount() { return 1; } };
#define LL_WARNS(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define LL_ENDL std::endl
#define LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE(name)
#define LL_PROFILE_GPU_ZONE(name)
#include "llproxyshape.h"
#include "llproxyworn.h"
#include "lllamptransmission.h"

namespace llproxy
{
struct Geometry
{
    Positions positions;
    Indices indices;
    WornStream worn;

    void clear() { positions.clear(); indices.clear(); worn.begin(); }
    void begin() { clear(); }
    bool append(const Positions& tri)
    {
        if (tri.size()!=3) return false;
        for (const Point& p:tri)
        {
            indices.push_back(U32(positions.size()));
            positions.push_back(p);
        }
        return true;
    }
};
}
static std::vector<GLsizei> draws;
static void recordDraw(GLenum mode,GLint first,GLsizei count,GLsizei instances)
{
    draws.push_back(instances);
    glDrawArraysInstanced(mode,first,count,instances);
}
#define glDrawArraysInstanced recordDraw
#include "llproxypass.h"
#undef glDrawArraysInstanced

namespace
{
using namespace llproxy;
void require(bool ok,const char* msg)
{
    if (!ok) throw std::runtime_error(msg);
}

auto state(bool includeWorn=false)
{
    std::vector<GLint64> out;
    auto read=[&](GLenum key,int n=1) {
        GLint x[4]{};
        glGetIntegerv(key,x);
        out.insert(out.end(),x,x+n);
    };
    for (auto k:{GL_DRAW_FRAMEBUFFER_BINDING, GL_READ_FRAMEBUFFER_BINDING, GL_VERTEX_ARRAY_BINDING,
                 GL_CURRENT_PROGRAM, GL_DEPTH_FUNC, GL_DEPTH_WRITEMASK, GL_UNIFORM_BUFFER_BINDING,
                 GL_ACTIVE_TEXTURE, GL_POLYGON_OFFSET_FILL}) read(k);
    read(GL_VIEWPORT,4);
    read(GL_SCISSOR_BOX,4);
    GLdouble z[2]{};
    glGetDoublev(GL_DEPTH_RANGE,z);
    for (double d:z) out.push_back(std::bit_cast<GLint64>(d));
    for (GLenum key:GLState::switches) out.push_back(glIsEnabled(key));
    for (auto k:{GL_UNIFORM_BUFFER_BINDING,GL_UNIFORM_BUFFER_START,GL_UNIFORM_BUFFER_SIZE})
    {
        GLint64 a=0;
        glGetInteger64i_v(k,0,&a);
        out.push_back(a);
    }
    out.push_back(glIsEnabledi(GL_BLEND,0));
    for (GLenum key:{GL_BLEND_EQUATION_RGB,GL_BLEND_EQUATION_ALPHA})
    {
        GLint eq=0;
        glGetIntegeri_v(key,0,&eq);
        out.push_back(eq);
    }
    GLboolean mask[4]{};
    glGetBooleani_v(GL_COLOR_WRITEMASK,0,mask);
    out.insert(out.end(),mask,mask+4);
    GLint active=0;
    glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    for (GLuint i:{1u,2u,3u,4u,5u,6u,7u,8u,9u,10u,11u,12u,23u})
    {
        // The packet fixture intentionally switches the projector cookie on
        // unit 3. Check all eleven units around the isolated caster instead.
        if (!includeWorn && i<11) continue;
        GLint a=0;
        glGetIntegeri_v(GL_SAMPLER_BINDING,i,&a);
        out.push_back(a);
        glActiveTexture(GL_TEXTURE0+i);
        read(GL_TEXTURE_BINDING_2D);
        read(GL_TEXTURE_BINDING_2D_MULTISAMPLE_ARRAY);
        read(GL_TEXTURE_BINDING_2D_ARRAY);
    }
    glActiveTexture(active);
    require(!glGetError(),"state inspection");
    return out;
}

void adversarial(Device& g)
{
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,g.faces[3]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,g.faces[2]);
    glBindVertexArray(g.vao[0]);
    glUseProgram(g.caster);
    glDepthRange(.25,.75);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_GEQUAL);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glDisable(GL_MULTISAMPLE);
    glEnable(GL_SAMPLE_MASK);
    glEnable(GL_SAMPLE_COVERAGE);
    glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glEnable(GL_STENCIL_TEST);
    glEnablei(GL_BLEND,0);
    glBlendEquationSeparatei(0,GL_MIN,GL_MAX);
    glColorMaski(0,GL_TRUE,GL_FALSE,GL_FALSE,GL_TRUE);
    glViewport(12,13,121,161);
    glScissor(0,1,2,3);
    glDisable(GL_SCISSOR_TEST);
    GLuint samplers[3],textures[3],buffers[2];
    glCreateSamplers(3,samplers);
    glCreateTextures(GL_TEXTURE_2D,1,textures);
    glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,1,textures+1);
    glCreateTextures(GL_TEXTURE_2D_ARRAY,1,textures+2);
    for (int i=0;i<3;i++)
    {
        glBindTextureUnit(i==2?23:11+i,textures[i]);
        glBindSampler(i==2?23:11+i,samplers[i]);
    }
    glActiveTexture(GL_TEXTURE3);
    glCreateBuffers(2,buffers);
    GLint align=0;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&align);
    glNamedBufferData(buffers[0],align+128,nullptr,GL_STATIC_DRAW);
    glBindBufferRange(GL_UNIFORM_BUFFER,0,buffers[0],align,128);
    glBindBuffer(GL_UNIFORM_BUFFER,buffers[1]);
    require(!glGetError(),"setup");
}

void wornMasks(Device& g)
{
    require(g.masked!=0,"worn lighting stage unavailable");
    const auto prior=state(true);
    const View v{{0,0,0},{1,0,0},{0,1,0},{0,0,-1},.05f,10.f,1,1};
    const auto texels=WornStream::slots+1;
    GLuint textures[texels]{};
    glCreateTextures(GL_TEXTURE_2D,texels,textures);
    for (auto texture:textures)
    {
        glTextureStorage2D(texture,1,GL_RGBA8,2,1);
        glTextureParameteri(texture,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTextureParameteri(texture,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        const GLubyte clear[4]{};
        glClearTexImage(texture,0,GL_RGBA,GL_UNSIGNED_BYTE,clear);
    }
    const auto write=[&](GLuint texture,GLubyte a,GLubyte b) {
        const GLubyte data[8]={0,0,0,a,0,0,0,b};
        glTextureSubImage2D(texture,0,0,0,2,1,GL_RGBA,GL_UNSIGNED_BYTE,data);
    };
    const auto run=[&](unsigned faces,float cutoff,int left,int right) {
        Positions xyz;
        Indices ids;
        WornStream stream;
        for (unsigned i=0;i<=faces;i++)
        {
            const float z=i==faces ? -3.f : -2.f;
            const auto first=Index(xyz.size());
            xyz.insert(xyz.end(),{{-2,-2,z},{2,-2,z},{0,2,z}});
            if (i<faces)
                stream.append(first,3,ids.size(),WornSurface{textures[i],cutoff},
                              [](size_t j){ return UV{float(j==0 ? 0 : j==1 ? 1 : .5),.5f}; });
            ids.insert(ids.end(),{first,first+1,first+2});
        }
        const GLsizei counts[]={GLsizei(faces*3),3};
        const void* offsets[]={nullptr,reinterpret_cast<void*>(faces*3*sizeof(Index))};
        g.upload(xyz,ids,&stream);
        {
            ScopedState guard(&stream);
            for (int layer=0;layer<2;layer++)
                g.draw(v,layer,{0,0,pitch,pitch},2,counts,offsets,&guard.bindings);
        }
        require(state(true)==prior,"wearer changed GL state");
        for (int layer=0;layer<2;layer++)
        for (int x:{208,336})
        {
            U32 word=0;
            glGetTextureSubImage(g.output,0,x,272,layer,1,1,1,GL_RED_INTEGER,GL_UNSIGNED_INT,sizeof(word),&word);
            require((word>>24)==8 && std::abs(int(word&4095)-(x==208 ? left : right))<=1,
                    "incorrect shadow through worn mask");
        }
    };
    // Opaque garment behind the mask stays present inside a hole.
    write(textures[0],0,255);
    run(1,.5f,1229,819);
    write(textures[0],13,12);
    run(1,.05f,819,1229);
    write(textures[0],0,0);
    run(1,.05f,1229,1229);
    write(textures[texels-1],255,0);
    run(texels,.5f,819,1229);
    write(textures[texels-1],0,0);
    write(textures[texels-2],0,255);
    run(texels,.5f,1229,819);
    glDeleteTextures(texels,textures);
    require(!glGetError() && state(true)==prior,"worn texture lifetime");
    std::cout<<"Worn mask, blend, replacement, binding rollover and opaque fallback passed\n";
}

void compare(Device& g, bool crossing, bool high)
{
    const float z=high ? 3576.f : 0.f;
    View v{{0,0,z},{1,0,0},{0,1,0},{0,0,-1},.05f,10.f,.95f,1.15f};
    Positions points{{-8,-8,z-1},{8,-8,z-1},{0,8,z-1}, // poison at offset zero
                     {-.7f,-.5f,z-2},{.2f,-.5f,z-2},{-.2f,.45f,z-2},
                     {.14f,-.1f,z-1.6f},{.9f,-.05f,z-2.1f},{.4f,.7f,z-1.9f}};
    if (crossing) points[8]={.01f,.03f,z+.015f};
    Indices indices={0,1,2,3,4,5,0,1,2,6,7,8};
    g.upload(points,indices);
    Rect rect;
    for (unsigned base:{3u,6u})
    {
        Range range{};
        for (int k=0;k<3;++k)
        {
            auto [lo,hi]=std::minmax({points[base][k],points[base+1][k],points[base+2][k]});
            range.center[k]=(lo+hi)*.5f;
            range.extent[k]=(hi-lo)*.5f+.002f;
        }
        require(rect.include(range,v),"lost visible object");
    }
    const GLsizei counts[]={3,3};
    const void* offsets[]={reinterpret_cast<void*>(3*sizeof(Index)),reinterpret_cast<void*>(9*sizeof(Index))};
    const auto prior=state();
    constexpr U32 poison=0xdeadbeef;
    glClearTexImage(g.output,0,GL_RED_INTEGER,GL_UNSIGNED_INT,&poison);
    const auto area=rect.padded(6);
    U32 work=0;
    {
        ScopedState guard;
        g.draw(v,1,{0,0,pitch,pitch},2,counts,offsets);
        work=g.draw(v,4,rect,2,counts,offsets);
    }
    require(prior==state(),"state restoration");
    require(work==U32((area[2]-area[0])*(area[3]-area[1])) && work<pitch*pitch,"wrong support");
    std::vector<U32> dense(pitch*pitch),cropped(dense.size());
    auto read=[&](int layer,std::vector<U32>& data) {
        glGetTextureSubImage(g.output,0,0,0,layer,pitch,pitch,1,GL_RED_INTEGER,GL_UNSIGNED_INT,
                             GLsizei(data.size()*sizeof(U32)),data.data());
    };
    read(1,dense);
    read(4,cropped);
    unsigned touched=0,partial=0,left=0,right=0;
    for (int y=0;y<pitch;y++) for (int x=0;x<pitch;x++)
    {
        const auto i=y*pitch+x;
        const bool inside=x>=area[0] && x<area[2] && y>=area[1] && y<area[3];
        require(inside ? dense[i]==cropped[i] : !dense[i] && cropped[i]==poison,"support mismatch");
        const auto votes=((dense[i]>>24)&15)+(dense[i]>>28);
        require(votes<=8,"vote overflow");
        if (votes)
        {
            ++touched;
            partial+=votes<8;
            left+=x<230;
            right+=x>320;
        }
    }
    require(left && right && partial && touched<pitch*pitch/2,"offset or sample control");
    std::cout<<"crossing="<<crossing<<" elevated="<<high<<" resolved="<<work<<" touched="<<touched
             <<" partial="<<partial<<"\n";
}

void publication(Pass& subject)
{
    // The tiny linked consumer retains all six bounds and the validity
    // switch. It exercises the real prepare, publish, reset and restore.
    const GLuint program=Device::link(source::screen,
        "#version 460\nuniform ivec4 proxyBounds[6]; uniform float proxyFar;\n"
        "layout(location=0) out vec4 testColour;\n"
        "void main(){testColour=vec4(proxyBounds[int(gl_FragCoord.x)%6])*proxyFar;}\n");
    require(program!=0,"consumer program");
    const GLint farLoc=glGetUniformLocation(program,"proxyFar");
    const auto distance=[&]() {
        GLfloat v=-1;
        glGetUniformfv(program,farLoc,&v);
        return v;
    };
    const auto prior=state();
    const Positions left{{-.7f,-.5f,-2},{-.1f,-.5f,-2},{-.2f,.45f,-2}};
    const Positions right{{.1f,-.5f,-2},{.7f,-.5f,-2},{.2f,.45f,-2}};
    struct Caster { const Positions* avatar; bool own; };
    const Caster casters[]={{&left,false},{&right,true}};
    const View front{{0,0,0},{1,0,0},{0,1,0},{0,0,-1},.05f,10.f,1,1};
    View views[6]={front,front,front,front,front,front};
    views[3].front={0,0,1};
    subject.prepare(1,casters);
    require(subject.ranges.size()==2 && subject.ranges[0].center[0]>0.f &&
            subject.ranges[1].offset==reinterpret_cast<void*>(3*sizeof(Index)),"prepare offsets");
    subject.reset(program);
    subject.publish(program,views,(1u<<2)|(1u<<3)|(1u<<5));
    require(distance()==10.f,"wrong visible face set");
    for (int i=0;i<6;++i)
    {
        std::array<GLint,4> reported{},expected{};
        const auto key="proxyBounds["+std::to_string(i)+"]";
        glGetUniformiv(program,glGetUniformLocation(program,key.c_str()),reported.data());
        if (i==2 || i==5)
        {
            Rect combined;
            for (auto& obj:subject.ranges) require(combined.include(obj,front),"lost range");
            expected=combined.padded(3);
        }
        require(reported==expected,"incorrect published bounds");
    }
    subject.reset(program);
    subject.publish(program,views,1u<<3);
    require(distance()==0.f,"stale empty publication");
    subject.frame=0;
    subject.publish(program,views,1u);
    require(distance()==0.f,"stale frame reused");
    subject.restore();
    require(state()==prior,"publish leaked GL state");
    glDeleteProgram(program);
}
#include "lamp_packet_gl.inl"
#include "projector_lens_gl.inl"
}

struct { int mGLMaxTextureSize=8192, mVRAM=768; } gGLManager;
constexpr int LL_NUM_TEXTURE_LAYERS=1;
struct LLTexUnit
{
    enum Type { TT_TEXTURE };
    U32 id=0;
    void bindManual(Type,GLuint name) { glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,id=name); }
    void unbind(Type t) { bindManual(t,0); }
    U32 getCurrTexture() const { return id; }
    Type getCurrType() const { return TT_TEXTURE; }
};
struct {
    LLTexUnit unit;
    LLTexUnit* getTexUnit(int) { return &unit; }
    void flush() {}
} gGL;
namespace LLImageGLMemory
{
    static std::map<U32,U64> counts;
    void free_tex_image(U32 id)
    {
        if (!counts.erase(id)) throw std::runtime_error("unbalanced image release");
    }
    void alloc_tex_image_exact(U32 width,U32 height,U32 format,U32 count)
    {
        const auto id=gGL.unit.id;
        if (!id || format!=GL_R32F || !counts.emplace(id,U64(width)*height*4*count).second)
            throw std::runtime_error("wrong image charge");
    }
}
#include "llpointshadowcache.h"

static void testPages(bool sparse)
{
    llshadowpages::Atlas atlas;
    if (sparse && !atlas.sparse(3*llshadowpages::slab))
    {
        std::cout << "Sparse depth unsupported here, exercised dense atlas only\n";
        return;
    }
    if (!atlas.init(sparse)) throw std::runtime_error("point depth allocation");
    llshadowpages::Group faces;
    if (!atlas.take(faces)) throw std::runtime_error("atomic cube request");
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,atlas.fbo);
    glEnable(GL_SCISSOR_TEST);
    for (U32 i=0;i<6;++i)
    {
        const auto r=faces[i];
        glScissor(r.x,r.y,r.size,r.size);
        float value=float(i+1)/8;
        glClearBufferfv(GL_DEPTH,0,&value);
    }
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    for (U32 i=0;i<6;++i)
    {
        const auto r=faces[i];
        for (auto offset : {0,16,271,527,543})
        {
            float value=0;
            glGetTextureSubImage(atlas.depth,0,r.x+offset,r.y+offset,0,1,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,sizeof(value),&value);
            if (value!=float(i+1)/8) throw std::runtime_error("depth page alias");
        }
        if (!atlas.table->give(r)) throw std::runtime_error("page release");
    }
    atlas.trim();
    if (sparse && atlas.committed) throw std::runtime_error("unmap");
    atlas.release();
    if (glGetError() || !LLImageGLMemory::counts.empty()) throw std::runtime_error("page lifetime");
    std::cout << (sparse ? "Sparse" : "Dense") << " six-face depth readback and lifetime passed\n";
}

int main()
try
{
    render::gl46::Context gl;
#if LL_WINDOWS
#define LOAD(name,type) name=reinterpret_cast<type>(wglGetProcAddress(#name)); require(name!=nullptr,#name);
#else
#define LOAD(name,type) require(SDL_GL_GetProcAddress(#name)!=nullptr,#name);
#endif
    ENTRY_POINTS(LOAD)
#undef LOAD
    std::cout << glGetString(GL_RENDERER) << " / " << glGetString(GL_VERSION) << std::endl;
    testPages(false);
    testPages(true);
    llproxy::Pass pass;
    require(pass.startup(),"proxy startup");
    adversarial(pass.gpu);
    const auto prior=state();
    require(pass.gpu.check() && prior==state(),"startup under previous state");
    wornMasks(pass.gpu);
    for (bool crossing:{false,true}) for (bool high:{false,true}) compare(pass.gpu,crossing,high);
    testProjectorLens(pass.gpu);
    pass.bind();
    require(prior!=state(),"inactive publication");
    pass.restore();
    require(prior==state(),"publication leaked binding");
    publication(pass);
    testPackets(pass);
    pass.release();
    require(!glGetError() && !gl.errors,"GL diagnostics");
    std::cout<<"PASS 4.6 core, proxy shader "<<llproxy::source::version<<"\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<"\n";
    return 1;
}
