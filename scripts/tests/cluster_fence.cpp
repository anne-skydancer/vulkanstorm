// SPDX-License-Identifier: GPL-3.0-or-later
// See cluster_fence.py. Run the viewer ring, both Slang-generated programs
// and the pipeline selection branch. Inject only the specified GL failures.
#ifdef NDEBUG
#error Cluster fence checks require assertions
#endif
#if defined(_WIN32)
#include "context_win32.h"
#define LL_WINDOWS 1
using render::gl46::Context;
#else
#include "context_sdl.h"
#define LL_LINUX 1
#define LL_SDL2 1
struct Context : render::gl46::Context
{
#include "sdl_dispatch.inc"
};
// Leave the linked prototype intact and intercept only the test's calls.
#define glGetNamedBufferParameteri64v hookedSize
#endif
#include <optional>
#include <iostream>
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <set>
#include <vector>
#include <glm/glm.hpp>

using U8=std::uint8_t;
using U32=std::uint32_t;
using S32=std::int32_t;
using F32=float;
using LLVector4=glm::vec4;
template<class T> T load(const char* name)
{
#if defined(_WIN32)
    auto proc=wglGetProcAddress(name);
#else
    auto proc=SDL_GL_GetProcAddress(name);
#endif
    assert(reinterpret_cast<std::uintptr_t>(proc)>3 && reinterpret_cast<std::uintptr_t>(proc)!=UINTPTR_MAX);
    return reinterpret_cast<T>(proc);
}
#define llmax std::max
#define LL_ENDL std::endl
#define LL_WARNS(tag) std::cerr
#define LL_WARNS_ONCE(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define llassert assert
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE
#define LL_PROFILE_GPU_ZONE(label)
constexpr int LL_PATH_APP_SETTINGS=0, VX=0, VY=1, VZ=2;
Context* api{};
struct { F32 mGLVersion=4.6f; } gGLManager;
struct Dir
{
    std::string path;
    std::string getExpandedFilename(int,const char*,const char*,const std::string& file)
    {
        return path+"/"+file;
    }
} dir;
auto gDirUtilp=&dir;
namespace llgeometry { bool available() { return true; } }
struct LLVector3 { F32 mV[3]{}; };
class LLCamera
{
public:
    float getNear() const { return .1f; }
    float getFar() const { return 5.f; }
    LLVector3 getOrigin() const { return {}; }
};
class LLRenderTarget
{
public:
    GLuint depth{},images[3]{};
    void bindTexture(int index,GLuint unit,int) { api->BindTextureUnit(unit,images[index]); }
};
struct LLTexUnit
{
    enum { TT_TEXTURE, TFO_POINT };
    GLuint unit{};
    void bind(LLRenderTarget* rt,bool) { api->BindTextureUnit(unit,rt->depth); }
    void bindManual(int,GLuint name) { api->BindTextureUnit(unit,name); }
    void unbind(int) { api->BindTextureUnit(unit,0); }
};
struct
{
    LLTexUnit tex;
    LLTexUnit* getTexUnit(GLuint unit) { tex.unit=unit; return &tex; }
} gGL;
struct LLGLDepthTest { explicit LLGLDepthTest(int) { glDisable(GL_DEPTH_TEST); } };
struct LLGLSLShader
{
    inline static void* sCurBoundShaderPtr{};
    static void unbind() { api->UseProgram(0); }
};
int gGLViewport[4]{0,0,1,1};
glm::mat4 get_current_modelview() { return glm::mat4(1.f); }
glm::mat4 get_current_projection() { return glm::mat4(1.f); }

PFNGLGETNAMEDBUFFERPARAMETERI64VPROC glGetNamedBufferParameteri64v{};
PFNGLCLIENTWAITSYNCPROC realWait{};
PFNGLFENCESYNCPROC realFence{};
PFNGLDELETESYNCPROC realDelete{};
PFNGLGETNAMEDBUFFERPARAMETERI64VPROC realSize{};
PFNGLMAPNAMEDBUFFERRANGEPROC realMap{};
GLenum forceWait{};
bool failFence{}, failMapping{};
unsigned failSizeAt{}, sizeChecks{}, polls{}, submissions{};
std::set<GLsync> pending;
GLsync lastPoll{};

GLenum APIENTRY poll(GLsync fence,GLbitfield flags,GLuint64 timeout)
{
    assert(pending.count(fence) && flags==0 && timeout==0);
    ++polls;
    lastPoll=fence;
    return forceWait ? forceWait : realWait(fence,flags,timeout);
}
void beforeRestore();
GLsync APIENTRY submit(GLenum condition,GLbitfield flags)
{
    ++submissions;
    beforeRestore();
    if (failFence) return nullptr;
    auto fence=realFence(condition,flags);
    assert(fence && pending.insert(fence).second && pending.size()<=3);
    return fence;
}
void APIENTRY discard(GLsync fence)
{
    assert(pending.erase(fence)==1);
    realDelete(fence);
}
void APIENTRY storage(GLuint buffer,GLenum prop,GLint64* bytes)
{
    realSize(buffer,prop,bytes);
    if (++sizeChecks==failSizeAt) *bytes=0;
}
void* APIENTRY mapRange(GLuint name,GLintptr offset,GLsizeiptr length,GLbitfield flags)
{
    return failMapping ? nullptr : realMap(name,offset,length,flags);
}
#include "dispatch.inc"
#include "llslangcluster.cpp"

struct Color { F32 mV[3]; };
struct Volume
{
    bool spot{};
    bool isLightSpotlight() const { return spot; }
    float getLightFalloff(int) const { return 0.f; }
    void updateSpotLightPriority() {}
};
struct LLDrawable
{
    Volume volume;
    bool shadow{};
    Volume* getVOVolume() { return &volume; }
};
constexpr int DEFERRED_LIGHT_FALLOFF=0;
struct
{
    bool hasPointShadow(LLDrawable* d) const { return d->shadow; }
    void requestComposite(LLDrawable*) {}
} mProjectorShadows;
glm::vec3 mul_mat4_vec3(const glm::mat4&,glm::vec3 v) { return v; }

struct Range
{
    GLuint name{};
    GLint64 offset{},size{};
    std::vector<U8> bytes;

    explicit Range(GLuint slot)
    {
        auto get64=load<PFNGLGETINTEGER64I_VPROC>("glGetInteger64i_v");
        const auto key=slot ? GL_SHADER_STORAGE_BUFFER_BINDING : GL_UNIFORM_BUFFER_BINDING;
        GLint id{};
        api->GetIntegeri_v(key,slot,&id);
        name=GLuint(id);
        get64(slot ? GL_SHADER_STORAGE_BUFFER_START : GL_UNIFORM_BUFFER_START,slot,&offset);
        get64(slot ? GL_SHADER_STORAGE_BUFFER_SIZE : GL_UNIFORM_BUFFER_SIZE,slot,&size);
        assert(name && size>0);
        bytes=read();
    }
    std::vector<U8> read() const
    {
        std::vector<U8> out(size);
        api->GetNamedBufferSubData(name,offset,size,out.data());
        return out;
    }
    template<class T> T get(unsigned index=0) const
    {
        const auto start=sizeof(T)*index;
        assert(start+sizeof(T)<=bytes.size());
        T value;
        std::memcpy(&value,bytes.data()+start,sizeof(T));
        return value;
    }
};
using Snapshot=std::array<Range,4>;
std::vector<Snapshot> frames;
std::optional<Snapshot> last;
void beforeRestore()
{
    api->MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    last.emplace(Snapshot{Range(0), Range(1), Range(2), Range(3)});
}

struct Stage { LLRenderTarget deferredScreen; } stage;
struct Sky { bool canAutoAdjust() const { return false; } };
GLuint mLightFunc{};
LLClusteredLighting mClusteredLighting;

void reset()
{
    mClusteredLighting.release();
    mClusteredLighting.release();
    assert(pending.empty() && !mClusteredLighting.ready());
    frames.clear();
    forceWait=failSizeAt=sizeChecks=0;
    failMapping=failFence=false;
}

// Feed the actual post-culling routing code. Each light has a unique red
// channel and frame-specific green. The points all overlap every cell.
enum class Mix { points, others, interleaved };
void view(unsigned tick, unsigned count, unsigned expected, bool cube=false, Mix mix=Mix::points)
{
    using namespace vkstorm::slang;
    const auto previousPolls=polls, previousSubmissions=submissions;
    const auto previousPending=pending;
    const int extent=1+2*int(tick%4);
    gGLViewport[2]=gGLViewport[3]=extent;
    glViewport(0,0,extent,extent);
    glClear(GL_COLOR_BUFFER_BIT);
    const bool gCubeSnapshot=cube;
    const glm::mat4 mat(1.f);
    LLCamera viewCamera;
    auto* camera=&viewCamera;
    Sky sky;
    auto* psky=&sky;
    auto* mRT=&stage;
    std::vector<LLDrawable> lights(count);
    std::vector<unsigned> direct;
    const auto probeBefore = Range(0);
    std::vector<unsigned> clusterIDs;
    const float green=float(tick)/64;
    #include "begin.inc"
    for (unsigned i=0;i<count;++i)
    {
        // Mixed views alternate shadowed points and projectors on both
        // sides of the camera box. None may occupy a cluster slot.
        const bool other=mix==Mix::others || (mix==Mix::interleaved && i%8<4);
        const bool spotlight=other && i%4<2;
        const bool shadow=other && !spotlight;
        const bool clustered=!other && clusterIDs.size()<expected;
        const bool outside=(i%2)!=0 && !clustered;
        if (clustered) clusterIDs.push_back(i);
        auto* drawablep=&lights[i];
        drawablep->shadow=shadow;
        auto* volume=drawablep->getVOVolume();
        volume->spot=spotlight;
        glm::vec3 center(outside ? 200.f : 0.f,0.f,0.f);
        const F32 s=100.f;
        const Color col{{float(i+1)/1024,green,.1f}};
        #include "route.inc"
        direct.push_back(i);
    }
    #include "submit.inc"
    const auto after=Range(0);
    assert(after.name==probeBefore.name && after.offset==probeBefore.offset &&
           after.size==probeBefore.size && after.bytes==probeBefore.bytes);
    GLint generic{};
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING,&generic);
    assert(!generic);
    for(unsigned i=1;i<=3;++i)
    {
        api->GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,i,&generic);
        assert(!generic);
    }
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
    assert(!generic);
    assert(clustered_point_lights.size()==expected);
    assert(submissions==previousSubmissions+(expected!=0) && polls<=previousPolls+1);

    // Check actual destination identities, including the fallback branches.
    std::vector<unsigned> hits(count);
    auto hit=[&](unsigned index) { assert(index<count); ++hits[index]; };
    for (auto i:direct) hit(i);
    for (const auto& lamp:clustered_point_lights) hit(unsigned(lamp.colorFalloff[0]*1024)-1);
    for (unsigned n:hits) assert(n==1);
    api->MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    float pixel[4]{};
    glReadPixels(extent/2,extent/2,1,1,GL_RGBA,GL_FLOAT,pixel);
    const float ideal=float(expected)*green*2.f*.995f*.995f;
    assert(std::abs(pixel[1]-ideal)<.00001f*(1.f+ideal));
    if (expected)
    {
        assert(last.has_value());
        Snapshot current=std::move(*last);
        last.reset();
        const auto ubo=current[0].get<PerViewUBO>();
        assert(ubo.lightCount==expected && ubo.frameIndex==frames.size());
        assert(ubo.viewport[0]==extent && ubo.viewport[1]==extent);
        for (unsigned i=0;i<expected;++i)
        {
            const auto lamp=current[1].get<GpuLight>(i);
            assert(lamp.colorFalloff[0]==float(clusterIDs[i]+1)/1024 && lamp.colorFalloff[1]==green);
        }
        for (unsigned i=0;i<kClusterCount;++i)
        {
            const auto cell=current[2].get<ClusterCell>(i);
            assert(cell.offset==i*kMaxLightsPerCluster && cell.count==expected);
            for (unsigned j=0;j<expected;++j) assert(current[3].get<U32>(cell.offset+j)==j);
        }
        for (unsigned i=0;i<4;++i)
        {
            for (unsigned j=0;j<frames.size() && j<3;++j)
            {
                const auto& prior=frames[j][i];
                assert(current[i].name==prior.name);
                assert((current[i].offset==prior.offset)==(frames.size()%3==j));
            }
        }
        frames.push_back(std::move(current));
    }
    else
    {
        assert(previousPending==pending);
        for (std::size_t n=1;n<=3 && n<=frames.size();++n)
            for (const auto& range:frames[frames.size()-n]) assert(range.read()==range.bytes);
    }
    assert(!api->errors && glGetError()==GL_NO_ERROR);
}

void exercise()
{
    view(1,5,0,true);
    assert(!mClusteredLighting.ready());
    view(2,1,1);
    view(3,64,64);
    view(4,65,64);
    const auto before=polls;
    forceWait=GL_TIMEOUT_EXPIRED;
    view(5,0,0);
    view(6,12,0,true);
    view(7,12,0,false,Mix::others);
    assert(polls==before);
    view(8,1025,0);
    assert(polls==before+1);
    const auto first=lastPoll;
    view(9,65,0,false,Mix::interleaved);
    assert(polls==before+2 && lastPoll==first);
    forceWait=GL_CONDITION_SATISFIED;
    view(10,1025,64);
    forceWait=GL_ALREADY_SIGNALED;
    view(11,63,63);
    forceWait=0; // synchronous test readback already completed these real fences
    view(12,2,2);
    forceWait=GL_WAIT_FAILED;
    const auto prior=polls;
    view(13,11,0);
    view(14,12,0);
    assert(polls==prior+1 && pending.size()==3 && !mClusteredLighting.ready());
    reset();

    failFence=true;
    view(15,65,64);
    assert(!mClusteredLighting.ready());
    view(16,6,0);
    reset();

    failMapping=true;
    view(17,5,0);
    failMapping=false;
    view(18,3,0);
    assert(sizeChecks==4 && !mClusteredLighting.ready());
    reset();
    for (unsigned i=1;i<=4;++i)
    {
        failSizeAt=i;
        view(19+i,3,0);
        assert(sizeChecks==i && !mClusteredLighting.ready());
        reset();
    }
    gGLManager.mGLVersion=4.5f;
    view(24,5,0);
    gGLManager.mGLVersion=4.6f;
    reset();
    view(25,2,2);
    view(26,200,64,false,Mix::interleaved);
    view(27,128,64,false,Mix::interleaved);
    reset();
}

// At the centre of an identity projection, depth .25 gives a fragment
// at (0,0,-.5). A lamp at the origin puts both directions along +Z.
// Tilt the normal off the peak so the output clamp cannot hide a wider lobe.
void polished()
{
    assert(mClusteredLighting.init());
    const GLuint vs=compile_standalone_stage(GL_VERTEX_SHADER,"slang/cluster/fullscreenTriV.glsl");
    const auto path=dir.path;
    dir.path=".";
    const GLuint fs=compile_standalone_stage(GL_FRAGMENT_SHADER,"direct.frag");
    dir.path=path;
    assert(vs && fs);
    const GLuint direct=link_program(vs,fs,"direct PBR control");
    assert(direct);
    GLuint vao{};
    glCreateVertexArrays(1,&vao);
    gGLViewport[2]=gGLViewport[3]=1;
    glViewport(0,0,1,1);
    std::vector<vkstorm::slang::GpuLight> lamp(1);
    lamp[0].posViewRadius[3]=100.f;
    lamp[0].shadowViewBase=-1;
    for (unsigned i=0;i<3;++i) lamp[0].colorFalloff[i]=1.f;
    auto& screen=stage.deferredScreen;
    auto read=[] {
        float pixel[4]{};
        glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,pixel);
        return pixel[1];
    };
    float peakError=0;
    for (const float x:{.516f,.52f,.53f})
    {
        const float normal[]={x,.5f,0.f,.67f};
        api->TextureSubImage2D(screen.images[2],0,0,0,1,1,GL_RGBA,GL_FLOAT,normal);
        float floorValue=0;
        for (const unsigned code:{0u,7u,8u,9u,10u,11u,32u,255u})
        {
            const float orm[]={1.f,float(code)/255.f,1.f,1.f};
            api->TextureSubImage2D(screen.images[1],0,0,0,1,1,GL_RGBA,GL_FLOAT,orm);
            api->BindTextureUnit(0,screen.images[1]);
            api->BindTextureUnit(1,screen.images[2]);
            glClear(GL_COLOR_BUFFER_BIT);
            glBindVertexArray(vao);
            glUseProgram(direct);
            glDrawArrays(GL_TRIANGLES,0,3);
            glUseProgram(0);
            glBindVertexArray(0);
            const float control=read();
            if (!code) floorValue=control;
            if (code<=8) assert(control==floorValue && control>0.f);
            if (code==9) assert(control>floorValue*1.1f);
            assert(mClusteredLighting.tryAcquire());
            glClear(GL_COLOR_BUFFER_BIT);
            mClusteredLighting.dispatchAndRender(LLCamera{},lamp,false,&screen,mLightFunc);
            const float value=read();
            const float delta=std::abs(value-control);
            if (!(delta<=.0001f*(1.f+control)))
                throw std::runtime_error("PBR roughness "+std::to_string(code)+
                    "/255 direct="+std::to_string(control)+" clustered="+std::to_string(value));
            peakError=std::max(peakError,delta);
        }
    }
    glDeleteVertexArrays(1,&vao);
    glDeleteProgram(direct);
    reset();
    std::cout<<"PASS 24 polished PBR cluster/direct comparisons, max delta="<<peakError<<"\n";
}

int main(int argc,char** argv)
{
    assert(argc==2);
    dir.path=argv[1];
    Context gl;
    api=&gl;
    realWait=gl.ClientWaitSync;
    realFence=gl.FenceSync;
    realDelete=gl.DeleteSync;
    realSize=load<PFNGLGETNAMEDBUFFERPARAMETERI64VPROC>("glGetNamedBufferParameteri64v");
    realMap=gl.MapNamedBufferRange;
    gl.ClientWaitSync=poll;
    gl.FenceSync=submit;
    gl.DeleteSync=discard;
    glGetNamedBufferParameteri64v=storage;
    gl.MapNamedBufferRange=mapRange;
    GLuint inputs[5]{},output{},fbo{};
    gl.CreateTextures(GL_TEXTURE_2D,5,inputs);
    const float values[5][4]={{.25f},{1,1,1,1},{},{.5f,.5f,0,0},{}};
    for (unsigned i=0;i<5;++i)
    {
        gl.TextureStorage2D(inputs[i],1,GL_RGBA32F,1,1);
        gl.TextureSubImage2D(inputs[i],0,0,0,1,1,GL_RGBA,GL_FLOAT,values[i]);
    }
    stage.deferredScreen={inputs[0],{inputs[1],inputs[2],inputs[3]}};
    mLightFunc=inputs[4];
    gl.CreateTextures(GL_TEXTURE_2D,1,&output);
    gl.TextureStorage2D(output,1,GL_RGBA32F,7,7);
    gl.CreateFramebuffers(1,&fbo);
    gl.NamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,output,0);
    gl.BindFramebuffer(GL_FRAMEBUFFER,fbo);
    assert(gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE,GL_ONE);
    GLuint probes{};
    gl.CreateBuffers(1,&probes);
    gl.NamedBufferStorage(probes,4096,nullptr,0);
    gl.BindBufferRange(GL_UNIFORM_BUFFER,0,probes,1024,512);
    gl.BindBuffer(GL_UNIFORM_BUFFER,0);
    exercise();
    polished();
    gl.DeleteBuffers(1,&probes);
    gl.DeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&output);
    glDeleteTextures(5,inputs);
    assert(gl.errors==0 && glGetError()==GL_NO_ERROR);
    std::cout<<"PASS clustered GL 4.6 lights, 3456 cells, 64/65/1025 routes, busy, failure, resize, release\n";
}
