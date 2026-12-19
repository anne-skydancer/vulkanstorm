// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/moving_depth.h"
#include <iostream>

namespace
{
using namespace render;
using namespace render::gl46;
constexpr int width=MovingDepth::pitch;
using Pixels=std::vector<unsigned>;
#define check(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("moving depth test line "+std::to_string(__LINE__)); } while (false)

// Project six different rectangles onto physical faces, plus an attachment
// half as far from the light. Independent of MovingDepth::rows.
scene::Vec3 position(unsigned face,float u,float v,float d)
{
    const float a=(u-272)*d/256,b=(v-272)*d/256;
    switch (face)
    {
        case 0: return {a,b,-d};
        case 1: return {d,b,a};
        case 2: return {-d,b,-a};
        case 3: return {a,d,b};
        case 4: return {a,-d,-b};
        default:return {-a,b,d};
    }
}

struct Fixture
{
    std::vector<scene::Vec3> pts;
    std::vector<unsigned> ix;
    world::ProxyBuffer buffer{};
    world::Family family;
    std::vector<world::MovingJob> jobs;

    Fixture()
    {
        scene::Input s;
        s.world=true; s.width=s.height=512; s.tick=1;
        s.views={{1,{},false,false,true,{1}},{2,{},false,false,true,{1}}};
        std::vector<world::Asset> mesh;
        for (unsigned j=0;j<7;++j)
        {
            const unsigned face=j%6;
            const bool nearPart=j==6;
            const float x=nearPart?220.f:196.f+8*face;
            const float y=nearPart?245.f:224.f+4*face;
            auto& o=s.objects.emplace_back();
            o.key={j+1,1}; o.type=1; o.enabled=true;
            if (j==0) { o.avatar=true; o.joints={{0,-1,{}}}; }
            else { o.attached=true; o.rigged=j%2; o.skeleton={1,1}; }
            auto& m=o.surfaces.emplace_back();
            m.family=scene::Family::pbr; m.coverage=scene::Coverage::solid;
            m.texture=8; m.vertices=60; m.indices=90; m.base={1,1,1,1};
            const unsigned start=unsigned(pts.size());
            for (unsigned i=0;i<4;++i)
            {
                const auto p=position(face,x+((i&1)?(nearPart?38.5f:128.f):0),
                    y+((i&2)?(nearPart?53.f:128.f):0),nearPart?4.f:8.f);
                pts.push_back(p);
                for (int k=0;k<3;++k)
                {
                    if (!i || p[k]<o.low[k]) o.low[k]=p[k];
                    if (!i || p[k]>o.high[k]) o.high[k]=p[k];
                }
            }
            const auto part=world::append(ix,std::array{0u,1u,2u,2u,1u,3u},int(start),unsigned(pts.size()));
            buffer.parts.push_back({o.key,part,o.low,o.high});
            mesh.push_back({o.key,{8,1},0,{1,1},{1,2},{j*90,90},630,1,texture::Space::srgb});
        }
        for (unsigned j=0;j<2;++j)
        {
            auto& o=s.objects.emplace_back();
            o.key={j+8,1}; o.type=1; o.enabled=true;
            o.lamp=scene::Lamp{j==1,true,true,{1,1,1},{},12,0,0};
        }
        const auto frame=scene::Builder{}.publish(std::move(s));
        texture::Stream images(1,4);
        const texture::Request req{{8,1},1,1,1,0,1,texture::Space::srgb};
        const std::array<uint8_t,4> sample={255,192,128,255};
        check(images.request(req) && images.accept(req,0,4,sample) && images.submit(req,{1,3},{1,1}));
        check(images.complete({1,1}).empty());
        light_work::Shadow a{};
        a.policy=1; a.pose=42;
        a.projection.nearDepth=.25;
        a.projection.farDepth=12;
        for (unsigned j=0;j<6;++j) a.stamps[j]={1,j+1,1,1};
        auto b=a;
        b.projection.tanX=.5;
        const world::Plane depth{0,0,-1,0},water{0,1,0,0};
        std::array<world::Consumer,2> views{{
            {{0,{},depth,water,false},{9,0,{{7,a},{8,b}}}},
            {{1,{},depth,water,true},{10,1,{{8,b},{7,a}}}}
        }};
        auto prepared=world::prepare(frame,{1,2},images,mesh,views);
        check(prepared && prepared->lights.fixed.size()==2 && prepared->lights.moving.size()==2);
        family=std::move(*prepared);
        buffer.source=family.source;
        buffer.pose=42;
        buffer.vertices={1,5}; buffer.indices={1,6}; buffer.indexCount=unsigned(ix.size());
        auto moving=world::compileMoving(family,std::span(&buffer,1));
        check(moving && moving->size()==2);
        jobs=std::move(*moving);
        check(jobs[0].proxies.size()==7 && jobs[1].proxies.size()==2);
        for (const auto& job:jobs) check(job.ordinary.empty());
    }
};

Pixels read(Api& gl,GLuint texture)
{
    Pixels data(width*width*6);
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER,0);
    gl.GetTextureImage(texture,0,GL_RED_INTEGER,GL_UNSIGNED_INT,GLsizei(data.size()*4),data.data());
    return data;
}

// Count actual hardware sample locations falling on the left side of the
// fractional edge. This avoids encoding any vendor-specific 8x pattern.
unsigned halfSamples(Api& gl)
{
    const auto storage=reinterpret_cast<PFNGLTEXTURESTORAGE3DMULTISAMPLEPROC>(
        wglGetProcAddress("glTextureStorage3DMultisample"));
    const auto query=reinterpret_cast<PFNGLGETMULTISAMPLEFVPROC>(wglGetProcAddress("glGetMultisamplefv"));
    check(storage && query);
    GLuint depth{},fbo{};
    gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,1,&depth);
    storage(depth,8,GL_DEPTH_COMPONENT32F,width,width,1,GL_TRUE);
    gl.CreateFramebuffers(1,&fbo);
    gl.NamedFramebufferTextureLayer(fbo,GL_DEPTH_ATTACHMENT,depth,0,0);
    gl.NamedFramebufferDrawBuffer(fbo,GL_NONE);
    gl.NamedFramebufferReadBuffer(fbo,GL_NONE);
    check(gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
    unsigned n=0;
    for (unsigned i=0;i<8;++i)
    {
        std::array<float,2> pos{};
        query(GL_SAMPLE_POSITION,i,pos.data());
        n+=pos[0]<.5f;
    }
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    gl.DeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&depth);
    check(n && n<8);
    return n;
}

unsigned frontVotes(unsigned half,bool narrow,int x,int y)
{
    if (y<245 || y>=298) return 0;
    if (narrow) return x>=168 && x<245?8:0;
    return x==258?half:x>=220 && x<258?8:0;
}
unsigned expected(unsigned half,bool narrow,int i,int x,int y)
{
    if (narrow && i) return 0;
    const int left=narrow?120:196+8*i, bottom=224+4*i;
    if (x<left || x>=left+(narrow?256:128) || y<bottom || y>=bottom+128) return 0;
    const auto count=i?0:frontVotes(half,narrow,x,y);
    if (!count) return 2730u|(8u<<24);
    if (count==8) return 1365u|(8u<<24);
    return 1365u|(2730u<<12)|(count<<24)|((8-count)<<28);
}

std::array<double,4> weights(double t)
{
    const double s=1-t;
    return {s*s*s/6,(4-6*t*t+3*t*t*t)/6,(4-6*s*s+3*s*s*s)/6,t*t*t/6};
}

double reference(unsigned half,int x,int y,double axial)
{
    const auto wx=weights(.25),wy=weights(.75);
    const auto transition=[&](double z) {
        double t=std::clamp((axial-z-.012)/.035,0.,1.);
        return t*t*(3-2*t);
    };
    double sum=0;
    for (int j=0;j<4;++j)
        for (int i=0;i<4;++i)
        {
            int u=x+15+i,v=y+15+j;
            const double n=frontVotes(half,false,u,v)*.125;
            const double farPart=(u>=196 && u<324 && v>=224 && v<352)?1.-n:0.;
            sum+=wx[i]*wy[j]*(n*transition(4)+farPart*transition(8));
        }
    const double t=std::min(1.,8*sum);
    return 1.-sum*t*(2.-t);
}

double receiver(Api& gl,GLuint texture,unsigned half)
{
    // Use the unmodified Slang-generated receiver at self depth, a gentle
    // onset, between both layers, and behind both layers.
    const std::string source=std::string("#version 460\nlayout(binding=0) ")+llproxy::source::declarations+R"(
layout(location=0) out vec4 test;
void main(){
    vec2 p=gl_FragCoord.xy+vec2(15.75,16.25);
    test=vec4(proxyVisibility_0(p,0,4.0,12.0),proxyVisibility_0(p,0,4.03,12.0),
              proxyVisibility_0(p,0,6.0,12.0),proxyVisibility_0(p,0,9.0,12.0));
})";
    auto program=gl.CreateProgram();
    const auto attach=[&](GLenum type,const char* text) {
        auto shader=gl.CreateShader(type);
        gl.ShaderSource(shader,1,&text,nullptr); gl.CompileShader(shader);
        GLint status{};
        gl.GetShaderiv(shader,GL_COMPILE_STATUS,&status);
        check(status);
        gl.AttachShader(program,shader);
        gl.DeleteShader(shader);
    };
    attach(GL_VERTEX_SHADER,llproxy::source::screen);
    attach(GL_FRAGMENT_SHADER,source.c_str());
    gl.LinkProgram(program);
    GLint ok{};
    gl.GetProgramiv(program,GL_LINK_STATUS,&ok);
    check(ok);
    GLuint out{},fbo{},vao{};
    gl.CreateTextures(GL_TEXTURE_2D,1,&out);
    gl.TextureStorage2D(out,1,GL_RGBA32F,512,512);
    gl.CreateFramebuffers(1,&fbo);
    gl.NamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,out,0);
    gl.CreateVertexArrays(1,&vao);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
    gl.BindVertexArray(vao);
    gl.UseProgram(program);
    glViewport(0,0,512,512);
    glDisable(GL_DEPTH_TEST);
    gl.BindTextureUnit(0,texture);
    gl.BindSampler(0,0);
    glDrawArrays(GL_TRIANGLES,0,3);
    std::vector<float> results(512*512*4);
    gl.GetTextureImage(out,0,GL_RGBA,GL_FLOAT,GLsizei(results.size()*4),results.data());
    gl.UseProgram(0);
    gl.BindVertexArray(0);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    glDeleteTextures(1,&out);
    gl.DeleteFramebuffers(1,&fbo);
    gl.DeleteVertexArrays(1,&vao);
    gl.DeleteProgram(program);
    double maxError=0;
    constexpr double distances[]={4.,4.03,6.,9.};
    for (int y=0;y<512;++y)
        for (int x=0;x<512;++x)
            for (int i=0;i<4;++i)
            {
                const double err=std::abs(reference(half,x,y,distances[i])-results[(y*512+x)*4+i]);
                check(err<.00003);
                maxError=std::max(maxError,err);
            }
    return maxError;
}
}

int main()
try
{
    Context gl;
    std::cout<<glGetString(GL_RENDERER)<<'\n'<<glGetString(GL_VERSION)<<'\n';
    const auto half=halfSamples(gl);
    {
        Fixture input;
        MovingDepth gpu(gl,2);
        auto draw=[&](unsigned slot,unsigned id) {
            gpu.draw(slot,input.family.lights.fixed[id],input.jobs[id],input.buffer);
        };
        gpu.upload(input.buffer,input.pts,input.ix);
        glDisable(GL_MULTISAMPLE);
        glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0);
        glEnable(GL_CULL_FACE);
        glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        gl.ClipControl(GL_UPPER_LEFT,GL_ZERO_TO_ONE);
        glDepthRange(1.,0.); glDepthMask(GL_FALSE);
        glColorMask(0,0,0,0);
        draw(0,0);
        draw(1,1);
        auto cube=read(gl,gpu.texture(0));
        auto narrow=read(gl,gpu.texture(1));
        for (int j=0;j<6;++j)
            for (int y=0;y<width;++y)
                for (int x=0;x<width;++x)
                {
                    const auto i=(j*width+y)*width+x;
                    check(cube[i]==expected(half,false,j,x,y));
                    check(narrow[i]==expected(half,true,j,x,y));
                }
        const auto error=receiver(gl,gpu.texture(0),half);
        auto stale=input.buffer;
        ++stale.pose;
        bool rejected=false;
        try { gpu.draw(0,input.family.lights.fixed[0],input.jobs[0],stale); }
        catch (const std::invalid_argument&) { rejected=true; }
        check(rejected);
        gpu.upload(input.buffer,input.pts,input.ix);
        draw(1,0); draw(0,1);
        check(read(gl,gpu.texture(0))==narrow && read(gl,gpu.texture(1))==cube);
        gpu.draw(0,input.family.lights.fixed[1],{},input.buffer);
        check(read(gl,gpu.texture(0))==Pixels(cube.size()) && read(gl,gpu.texture(1))==cube);
        std::cout<<half<<" "<<error<<'\n';
    }
    check(!gl.errors && glGetError()==GL_NO_ERROR);
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
