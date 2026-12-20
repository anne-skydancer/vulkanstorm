// SPDX-License-Identifier: GPL-3.0-or-later
// See cluster_fence.py. Run the viewer ring, both Slang-generated programs
// and the pipeline selection branch. Inject only the specified GL failures.
#ifdef NDEBUG
#error Cluster fence checks require assertions
#endif
#include "alpha_fixture.h"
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
using render::gl46::Context;
using alpha_fixture::load;
#define llmax std::max
#define LL_WINDOWS 1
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
namespace render_extract::m5
{
    enum class Phase { clusterWait };
    struct StallScope { explicit StallScope(Phase) {} };
}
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
GLsync APIENTRY submit(GLenum condition,GLbitfield flags)
{
    ++submissions;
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
enum class LLShadowMethod { STOCHASTIC };
constexpr auto RenderShadowMethod=LLShadowMethod::STOCHASTIC;
constexpr int RenderShadowDetail=2, DEFERRED_LIGHT_FALLOFF=0;
struct
{
    bool hasPointShadow(LLDrawable* d) const { return d->shadow; }
    void requestComposite(LLDrawable*) {}
} mProjectorShadows;
struct PointBoxDraw { LLDrawable* drawable; glm::vec3 center; float radius,falloff; Color color; };
enum class LightPath { Cluster, PointBox, PointScreen, SpotBox, SpotScreen };
namespace render_extract
{
    std::vector<LightPath> observed,published;
    void candidate(LightPath path,LLDrawable*,const F32*,float,const F32*) { observed.push_back(path); }
    namespace m5
    {
        void worldLamp(LightPath path,LLDrawable*,const F32*,float,const F32*,float) { published.push_back(path); }
    }
}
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
    const bool gCubeSnapshot=cube, watch=true, publish_lights=true, collect_points=(tick%2)!=0;
    const glm::mat4 mat(1.f);
    LLCamera viewCamera;
    auto* camera=&viewCamera;
    Sky sky;
    auto* psky=&sky;
    auto* mRT=&stage;
    std::vector<LLDrawable> lights(count);
    std::vector<LLDrawable*> spot_lights,fullscreen_spot_lights,shadow_fullscreen_point_lights;
    std::vector<LLVector4> fullscreen_lights,light_colors;
    std::vector<PointBoxDraw> point_boxes;
    const auto draw_box=[&](PointBoxDraw d){ point_boxes.push_back(d); };
    render_extract::observed.clear();
    render_extract::published.clear();
    std::vector<LightPath> paths;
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
        paths.push_back(clustered ? LightPath::Cluster :
            spotlight ? (outside ? LightPath::SpotBox : LightPath::SpotScreen) :
                        (outside ? LightPath::PointBox : LightPath::PointScreen));
        auto* drawablep=&lights[i];
        drawablep->shadow=shadow;
        auto* volume=drawablep->getVOVolume();
        volume->spot=spotlight;
        glm::vec3 center(outside ? 200.f : 0.f,0.f,0.f);
        const F32* c=&center.x;
        const F32 s=100.f;
        const Color col{{float(i+1)/1024,green,.1f}};
        #include "route.inc"
    }
    #include "submit.inc"
    assert(paths==render_extract::observed && paths==render_extract::published);
    assert(clustered_point_lights.size()==expected);
    assert(submissions==previousSubmissions+(expected!=0) && polls<=previousPolls+1);

    // Check actual destination identities, including the fallback branches.
    std::vector<unsigned> hits(count);
    auto hit=[&](unsigned index) { assert(index<count); ++hits[index]; };
    for (auto list:{&spot_lights,&fullscreen_spot_lights,&shadow_fullscreen_point_lights})
        for (auto* lamp:*list) hit(unsigned(lamp-lights.data()));
    for (const auto& box:point_boxes) hit(unsigned(box.drawable-lights.data()));
    assert(fullscreen_lights.size()==light_colors.size());
    for (const auto& col:light_colors)
    {
        assert(col.y==green);
        hit(unsigned(col.x*1024)-1);
    }
    for (const auto& lamp:clustered_point_lights) hit(unsigned(lamp.colorFalloff[0]*1024)-1);
    for (unsigned n:hits) assert(n==1);
    api->MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    float pixel[4]{};
    glReadPixels(extent/2,extent/2,1,1,GL_RGBA,GL_FLOAT,pixel);
    const float ideal=float(expected)*green*2.f*.995f*.995f;
    assert(std::abs(pixel[1]-ideal)<.00001f*(1.f+ideal));
    if (expected)
    {
        Snapshot current{Range(0),Range(1),Range(2),Range(3)};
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
    exercise();
    gl.DeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&output);
    glDeleteTextures(5,inputs);
    assert(gl.errors==0 && glGetError()==GL_NO_ERROR);
    std::cout<<"PASS clustered GL 4.6 lights, 3456 cells, 64/65/1025 routes, busy, failure, resize, release\n";
}
