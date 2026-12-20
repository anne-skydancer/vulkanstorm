// SPDX-License-Identifier: GPL-3.0-or-later
// From the repo root, set TEMP and TMP to .fixture-tmp/m01, then:
// g++ -std=c++20 -O2 -Wall -Wextra -Werror -Wno-cast-function-type -Iindra/newview experiments/llrender/proof/proxy_pass_test.cpp -lopengl32 -lgdi32 -luser32 -o "$env:TEMP/proxy_pass_test.exe"
#include "../gl46/context_win32.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <chrono>
#include <fstream>

#define ENTRY_POINTS(X) \
    X(glActiveTexture,PFNGLACTIVETEXTUREPROC) \
    X(glAttachShader,PFNGLATTACHSHADERPROC) \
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
    X(glClearTexImage,PFNGLCLEARTEXIMAGEPROC) \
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
    X(glMultiDrawElements,PFNGLMULTIDRAWELEMENTSPROC) \
    X(glNamedBufferData,PFNGLNAMEDBUFFERDATAPROC) \
    X(glNamedBufferStorage,PFNGLNAMEDBUFFERSTORAGEPROC) \
    X(glNamedFramebufferDrawBuffer,PFNGLNAMEDFRAMEBUFFERDRAWBUFFERPROC) \
    X(glNamedFramebufferReadBuffer,PFNGLNAMEDFRAMEBUFFERREADBUFFERPROC) \
    X(glNamedFramebufferTexture,PFNGLNAMEDFRAMEBUFFERTEXTUREPROC) \
    X(glNamedFramebufferTextureLayer,PFNGLNAMEDFRAMEBUFFERTEXTURELAYERPROC) \
    X(glProgramUniform1f,PFNGLPROGRAMUNIFORM1FPROC) \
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

#define DECLARE(name,type) static type name;
ENTRY_POINTS(DECLARE)
#undef DECLARE

using U32=std::uint32_t;
using U64=std::uint64_t;
using LLVector3=std::array<float,3>;
struct LLTimer { static double getTotalSeconds() { return 0.; } };
struct LLFrameTimer { static U32 getFrameCount() { return 1; } };
#define LL_WARNS(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define LL_ENDL std::endl
#define LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE(name)
#define LL_PROFILE_GPU_ZONE(name)
#define LLPROXY_GEOMETRY_FIXTURE
#include "llproxygeometry.h"

namespace llproxy
{
struct Geometry
{
    Positions positions;
    Indices indices;
    struct
    {
        U32 bodies,parts,fallbacks,skipped,deferred,builds,hits,triangles,fitted,fittedTriangles;
        U32 self,visibleMask,classicMask,substituteMask,wornFaces,hiddenFaces,unfittedFaces,emptySelf;
        U32 transparentMask,unverifiedMask;
    } stats{};
    void clear() { positions.clear(); indices.clear(); }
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
#include "llproxypass.h"

namespace
{
using namespace llproxy;
void require(bool ok,const char* msg)
{
    if (!ok) throw std::runtime_error(msg);
}

auto state()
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
    for (GLenum key:llcomposite::GLState::switches) out.push_back(glIsEnabled(key));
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
    for (GLuint i:{11u,12u,23u})
    {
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
    const GLuint program=llcomposite::Device::link(source::screen,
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
    require(subject.ranges.size()==2 && subject.ranges[0].own &&
            subject.ranges[1].offset==reinterpret_cast<void*>(3*sizeof(Index)),"prepare offsets");
    subject.reset(program);
    subject.publish(program,views,(1u<<2)|(1u<<3)|(1u<<5));
    require(distance()==10.f && subject.meter.submitted==4 && subject.meter.own==2 &&
            subject.meter.faces==2 && subject.meter.lights==1,"wrong visible face set");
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
    require(distance()==0.f && subject.meter.lights==1,"stale empty publication");
    subject.frame=0;
    subject.publish(program,views,1u);
    require(distance()==0.f && subject.meter.misses==1,"stale frame reused");
    subject.restore();
    require(state()==prior,"publish leaked GL state");
    glDeleteProgram(program);
}
}

static void bench(render::gl46::Context& gl,const char* path)
{
    using namespace llproxy;
    std::ifstream input(path,std::ios::binary);
    auto read=[&](void* data,size_t n) {
        require(bool(input.read(static_cast<char*>(data),n)),"short crowd input");
    };
    auto number=[&](U32 high) {
        U32 value;
        read(&value,4);
        require(value && value<=high,"crowd size");
        return value;
    };
    Pass subject;
    require(subject.startup(),"crowd startup");
    const U32 people=number(60);
    require(people==60,"incomplete crowd");
    auto& p=subject.model.positions;
    auto& t=subject.model.indices;
    for (U32 j=0;j<people;j++)
    {
        const auto nv=number(100000),nt=number(60000);
        const U32 base=U32(p.size()),start=U32(t.size());
        p.resize(base+nv); t.resize(start+nt*3);
        read(p.data()+base,nv*sizeof(Point));
        read(t.data()+start,nt*3*sizeof(Index));
        for (size_t i=start;i<t.size();i++) { require(t[i]<nv,"index"); t[i]+=base; }
        Range& r=subject.ranges.emplace_back();
        for (int k=0;k<3;k++)
        {
            float lo=p[base][k],hi=lo;
            for (size_t i=base;i<p.size();i++)
            {
                lo=std::min(lo,p[i][k]); hi=std::max(hi,p[i][k]);
            }
            r.center[k]=(lo+hi)*.5f;
            r.extent[k]=(hi-lo)*.5f+.002f;
        }
        r.count=GLsizei(nt*3);
        r.offset=reinterpret_cast<void*>(start*sizeof(Index));
        r.own=j==25;
    }
    subject.gpu.upload(p,t);
    subject.available=true;
    subject.frame=1;
    struct Lamp { View v[6]{}; U32 mask=0; };
    std::vector<Lamp> lamps(number(256));
    for (auto& lamp:lamps)
    {
        const U32 count=number(6);
        lamp.mask=(1u<<count)-1;
        for (U32 i=0;i<count;i++)
        {
            float f[4][4];
            read(f,sizeof(f));
            View& v=lamp.v[i];
            v.nearZ=f[0][3]; v.farZ=f[3][3];
            v.tanX=v.tanY=512.f/544.f;
            for (int k=0;k<3;k++)
            {
                v.origin[k]=f[0][k]; v.front[k]=f[3][k];
                v.right[k]=f[1][k]; v.up[k]=f[2][k];
            }
        }
    }
    const auto prog=llcomposite::Device::link(source::screen,
        "#version 460\nuniform ivec4 proxyBounds[6]; uniform float proxyFar;\n"
        "layout(location=0) out vec4 testColour;\n"
        "void main(){testColour=vec4(proxyBounds[int(gl_FragCoord.x)%6])*proxyFar;}\n");
    require(prog!=0,"consumer");
    glUseProgram(prog);
    constexpr int warm=5,runs=40;
    GLuint queries[runs*2];
    gl.GenQueries(runs*2,queries);
    std::array<double,runs> cpu{},gpu{};
    for (int i=-warm;i<runs;i++)
    {
        subject.meter={};
        if (i>=0) gl.QueryCounter(queries[2*i],GL_TIMESTAMP);
        const auto start=std::chrono::steady_clock::now();
        for (const auto& lamp:lamps)
        {
            subject.reset(prog);
            subject.publish(prog,lamp.v,lamp.mask);
        }
        subject.restore();
        if (i<0) continue;
        cpu[i]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        gl.QueryCounter(queries[2*i+1],GL_TIMESTAMP);
    }
    for (int i=0;i<runs;i++)
    {
        GLuint64 a,b;
        gl.GetQueryObjectui64v(queries[2*i],GL_QUERY_RESULT,&a);
        gl.GetQueryObjectui64v(queries[2*i+1],GL_QUERY_RESULT,&b);
        require(b>a,"invalid timestamps");
        gpu[i]=(b-a)*1.e-6;
    }
    std::sort(cpu.begin(),cpu.end());
    std::sort(gpu.begin(),gpu.end());
    const auto& m=subject.meter;
    require(m.own && m.lights && !m.misses,"missing publications");
    std::cout<<"timing {\"renderer\":\""<<glGetString(GL_RENDERER)<<"\",\"version\":\""<<glGetString(GL_VERSION)
             <<"\",\"lights\":"<<m.lights<<",\"faces\":"<<m.faces<<",\"triangles\":"<<m.submitted
             <<",\"pixels\":"<<m.pixels<<",\"own_faces\":"<<m.own<<",\"runs\":"<<runs
             <<",\"cpu_ms_p50_p95\":["<<(cpu[19]+cpu[20])*.5<<","<<cpu[37]
             <<"],\"gpu_ms_p50_p95\":["<<(gpu[19]+gpu[20])*.5<<","<<gpu[37]<<"]}\n";
    gl.DeleteQueries(runs*2,queries);
    glUseProgram(0);
    glDeleteProgram(prog);
    subject.release();
}

int main(int argc,char** argv)
try
{
    render::gl46::Context gl;
#define LOAD(name,type) name=reinterpret_cast<type>(wglGetProcAddress(#name)); require(name!=nullptr,#name);
    ENTRY_POINTS(LOAD)
#undef LOAD
    if (argc==2) bench(gl,argv[1]);
    llproxy::Pass pass;
    require(pass.startup(),"proxy startup");
    adversarial(pass.gpu);
    const auto prior=state();
    require(pass.gpu.check() && prior==state(),"startup under previous state");
    for (bool crossing:{false,true}) for (bool high:{false,true}) compare(pass.gpu,crossing,high);
    pass.bind();
    require(prior!=state(),"inactive publication");
    pass.restore();
    require(prior==state(),"publication leaked binding");
    publication(pass);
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
