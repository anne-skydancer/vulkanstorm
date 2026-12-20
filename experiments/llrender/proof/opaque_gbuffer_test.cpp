// SPDX-License-Identifier: GPL-3.0-or-later
// Compare direct, interleaved draws with the live planar submission backend.
// The shaders expose vertex fetch and coverage, not the viewer's BRDF.
#include "../gl46/context_win32.h"
#include "../gl46/alpha_owned.h"
#include "../gl46/window_surface.h"
#include <cmath>
#include <cstddef>

namespace
{
using namespace render::gl46;
using namespace render::alpha_owned;
using Field=render::alpha_owned::Format;
using Color=std::array<GLubyte,4>;
using Vec=std::array<float,4>;
constexpr int edge=16, pixels=edge*edge;

void check(bool valid,const char* why)
{
    if (!valid) throw std::runtime_error(why);
}

constexpr char vertex[]=R"(#version 460 core
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=6) in vec4 color;
#ifdef PBR
layout(location=8) in vec4 tangent;
#else
layout(location=13) in uint textureIndex;
#endif
flat out vec4 signal;
flat out vec4 direction;
out vec2 texcoord;
void main() {
    gl_Position=vec4(position,1);
    texcoord=uv;
#ifdef PBR
    gl_ClipDistance[0]=position.x+0.75;
    signal=color;
    direction=vec4(normal.xy+tangent.xy*0.25,tangent.w,0.67);
#else
    gl_ClipDistance[0]=1.0;
    signal=textureIndex==70001u ? color : vec4(1,0,1,1);
    direction=vec4(normal,0.34);
#endif
})";
constexpr char fragment[]=R"(#version 460 core
flat in vec4 signal;
flat in vec4 direction;
in vec2 texcoord;
layout(location=0) out vec4 diffuse;
layout(location=1) out vec4 orm;
layout(location=2) out vec4 packedNormal;
layout(location=3) out vec4 emission;
void main() {
    if (signal.a*texcoord.y<0.25 && direction.a>0.5) discard;
    diffuse=vec4(signal.rgb,0);
    orm=vec4(texcoord,signal.a,gl_FrontFacing ? 1 : 0);
    packedNormal=direction;
    emission=vec4(signal.bgr*2,0);
})";

struct Vertex
{
    std::array<float,3> xyz;
    GLuint slot;
    Vec normal;
    std::array<float,2> uv;
    Color color;
    Vec tangent;
};
using Quad=std::array<Vertex,4>;
Quad quad(float left,float right,float depth,Color color)
{
    Quad result{};
    for (unsigned i=0;i<4;++i)
    {
        const float u=float(i==1 || i==2), v=float(i>=2);
        result[i]={{u ? right : left,2*v-1,depth},70001u,{.25f,.5f,.75f,0},
                   {u,v},color,{1,0,0,1}};
    }
    return result;
}

template<unsigned N> struct Planes
{
    struct Position { std::array<float,3> xyz; GLuint slot; };
    static_assert(sizeof(Position)==16 && offsetof(Position,slot)==12);
    Position positions[N]{};
    Vec normals[N]{};
    std::array<float,2> uv[N]{};
    Color colors[N]{};
    Vec tangents[N]{};
    void put(unsigned start,const Quad& input)
    {
        for (const auto& v:input)
        {
            positions[start]={v.xyz,v.slot};
            normals[start]=v.normal;
            uv[start]=v.uv;
            colors[start]=v.color;
            tangents[start++]=v.tangent;
        }
    }
    void describe(Mesh& m,bool pbr) const
    {
        m.mask=1u|2u|4u|64u|(1u<<(pbr ? 8 : 13));
        m.attributes[0]={offsetof(Planes,positions),16,Field::float3};
        m.attributes[1]={offsetof(Planes,normals),16,Field::float3};
        m.attributes[2]={offsetof(Planes,uv),8,Field::float2};
        m.attributes[6]={offsetof(Planes,colors),4,Field::color};
        if (pbr) m.attributes[8]={offsetof(Planes,tangents),16,Field::float4};
        else m.attributes[13]={offsetof(Planes,positions)+12,16,Field::index};
    }
};

struct Readback
{
    std::array<std::array<Vec,pixels>,4> color{};
    std::array<GLuint,pixels> depthStencil{};
    void verify(bool hdr,unsigned count) const
    {
        // The clipped, back-facing foreground wins x=[2,12), y=[4,16).
        // A later far draw must leave both depth and receiver ownership alone.
        for (int i=0;i<pixels;++i)
        {
            const int x=i%edge, y=i/edge;
            const bool front=x>=2 && x<12 && y>=4;
            const auto channel=front ? 2 : x<8 ? 0 : 1;
            check(color[0][i][channel]==1 && color[0][i][(channel+1)%3]==0 &&
                  color[0][i][(channel+2)%3]==0,"diffuse/texture index");
            check(color[1][i][3]==float(!front),"winding");
            const auto& n=color[2][i];
            const float flag=hdr ? (front ? .67f : .34f) : (front ? 2.f/3 : 1.f/3);
            check(std::abs(n[3]-flag)<.0001f && std::abs(n[0]-(front ? .5f : .25f))<.001f &&
                  std::abs(n[1]-.5f)<.001f && std::abs(n[2]-(front ? 1.f : .75f))<.001f,"normal/flags");
            if (count==4) check(color[3][i][2-channel]==(hdr ? 2.f : 1.f),"emission");
            const auto ds=depthStencil[i];
            check((ds&255u)==(front ? 0u : 1u) &&
                  std::abs(int(ds>>8)-(front ? 0x400000 : 0xc00000))<=1,"depth/stencil winner");
        }
    }
};

void run()
{
    Context gl;
    Device device(gl,16u<<20,1u<<20,true);
    auto blit=reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(wglGetProcAddress("glBlitNamedFramebuffer"));
    WindowSurface surface(device,blit,wglGetProcAddress);
    const auto window=surface.acquire(8,8);
    OwnedAlpha storage(device);
    AlphaIndirect ring(device);
    storage.begin(1);
    ring.begin(1);
    GLuint simple{},pbr{};
    const auto basic=device.program(vertex,fragment,[&](GLuint p){simple=p;});
    std::string variant=vertex;
    variant.insert(variant.find('\n')+1,"#define PBR\n");
    const auto material=device.program(variant,fragment,[&](GLuint p){pbr=p;});
    const Quad shapes[]={quad(-1,0,.5f,{255,0,0,255}),quad(0,1,.5f,{0,255,0,255}),
                         quad(-1,.5f,-.5f,{0,0,255,255})};

    // Independent reference. The interleaved VAO uses absolute U32 indices.
    GLuint buffers[6]{},vao{};
    gl.CreateBuffers(6,buffers);
    const GLuint absolute[]={0,1,2,0,2,3, 4,5,6,4,6,7, 8,10,9,8,11,10};
    gl.NamedBufferStorage(buffers[0],sizeof shapes,shapes,0);
    gl.NamedBufferStorage(buffers[1],sizeof absolute,absolute,0);
    gl.CreateVertexArrays(1,&vao);
    gl.VertexArrayVertexBuffer(vao,0,buffers[0],0,sizeof(Vertex));
    gl.VertexArrayElementBuffer(vao,buffers[1]);
    const auto attribute=[&](GLuint loc,GLint size,GLenum type,GLuint offset)
    {
        gl.VertexArrayAttribBinding(vao,loc,0);
        gl.EnableVertexArrayAttrib(vao,loc);
        if (type==GL_UNSIGNED_INT) gl.VertexArrayAttribIFormat(vao,loc,size,type,offset);
        else gl.VertexArrayAttribFormat(vao,loc,size,type,type==GL_UNSIGNED_BYTE,offset);
    };
    attribute(0,3,GL_FLOAT,offsetof(Vertex,xyz));
    attribute(1,3,GL_FLOAT,offsetof(Vertex,normal));
    attribute(2,2,GL_FLOAT,offsetof(Vertex,uv));
    attribute(6,4,GL_UNSIGNED_BYTE,offsetof(Vertex,color));
    attribute(8,4,GL_FLOAT,offsetof(Vertex,tangent));
    attribute(13,1,GL_UNSIGNED_INT,offsetof(Vertex,slot));
    gl.BindVertexArray(vao);

    Planes<16> page;
    GLushort narrow[28]{};
    Draw draws[2]{};
    for (unsigned i=0;i<2;++i)
    {
        auto& m=draws[i].mesh;
        m.vertices=buffers[2]; m.indices=buffers[3]; m.restoreArray=vao;
        m.token=i+1; m.revision=10-i; m.baseVertex=4+8*i; m.indexOffset=8+24*i;
        m.vertexBytes=sizeof(Planes<4>); m.pageBytes=sizeof page;
        m.indexBytes=18; m.pageIndexBytes=sizeof narrow;
        page.put(m.baseVertex,shapes[i]);
        page.describe(m,false);
        const GLushort local[]={0,1,2,0,2,3};
        std::copy_n(local,6,narrow+m.indexOffset/2+3);
        draws[i].command={3,6,2};
    }
    gl.NamedBufferStorage(buffers[2],sizeof page,&page,0);
    gl.NamedBufferStorage(buffers[3],sizeof narrow,narrow,0);
    Planes<4> foreground;
    foreground.put(0,shapes[2]);
    const GLuint wide[]={0,0,0,0,2,1,0,3,2};
    gl.NamedBufferStorage(buffers[4],sizeof foreground,&foreground,0);
    gl.NamedBufferStorage(buffers[5],sizeof wide,wide,0);
    Mesh standalone;
    standalone.vertices=buffers[4]; standalone.indices=buffers[5]; standalone.restoreArray=vao;
    standalone.vertexBytes=sizeof foreground; standalone.indexBytes=sizeof wide;
    standalone.revision=11;
    foreground.describe(standalone,true);

    glViewport(0,0,edge,edge);
    glDisable(GL_DITHER);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_CLIP_DISTANCE0);
    glEnable(GL_STENCIL_TEST);
    glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
    for (const bool hdr:{false,true}) for (const unsigned count:{3u,4u})
    {
        GLuint fbo{},images[5]{};
        gl.CreateFramebuffers(1,&fbo);
        gl.CreateTextures(GL_TEXTURE_2D,5,images);
        const GLenum formats[]={GL_RGBA8,GL_RGBA8,GLenum(hdr ? GL_RGBA16 : GL_RGB10_A2),
                                GLenum(hdr ? GL_RGB16F : GL_RGB8)};
        GLenum attachments[4]{};
        for (unsigned i=0;i<count;++i)
        {
            attachments[i]=GL_COLOR_ATTACHMENT0+i;
            gl.TextureStorage2D(images[i],1,formats[i],edge,edge);
            gl.NamedFramebufferTexture(fbo,attachments[i],images[i],0);
        }
        gl.TextureStorage2D(images[4],1,GL_DEPTH24_STENCIL8,edge,edge);
        gl.NamedFramebufferTexture(fbo,GL_DEPTH_STENCIL_ATTACHMENT,images[4],0);
        gl.NamedFramebufferDrawBuffers(fbo,GLsizei(count),attachments);
        check(gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"MRT setup");
        gl.BindFramebuffer(GL_FRAMEBUFFER,fbo);
        const auto verifyState=[&](GLuint program)
        {
            GLint array{},target{},shader{},index{};
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
            glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&index);
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
            glGetIntegerv(GL_CURRENT_PROGRAM,&shader);
            check(GLuint(array)==vao && GLuint(index)==buffers[1] && GLuint(target)==fbo &&
                  GLuint(shader)==program,"host state restore");
        };
        const auto render=[&](bool owned,bool cull)
        {
            glClearStencil(7);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
            glEnable(GL_CULL_FACE);
            gl.UseProgram(simple);
            glStencilFunc(GL_ALWAYS,1,255);
            if (owned)
                check(storage.submit(1,draws[0].mesh,draws[0].command,true,&ring,draws,2),"U16 page run");
            else glDrawElements(GL_TRIANGLES,12,GL_UNSIGNED_INT,nullptr);
            verifyState(simple);
            gl.UseProgram(pbr);
            if (!cull) glDisable(GL_CULL_FACE);
            for (int pass=0;pass<2;++pass)
            {
                glDepthRange(pass ? .875 : 0,1);
                glStencilFunc(GL_ALWAYS,pass ? 9 : 0,255);
                if (owned) check(storage.submit(1,standalone,{3,6,4},true),"U32 draw");
                else glDrawElements(GL_TRIANGLES,6,GL_UNSIGNED_INT,reinterpret_cast<void*>(12*sizeof(GLuint)));
                verifyState(pbr);
            }
            glDepthRange(0,1);
            Readback result;
            for (unsigned i=0;i<count;++i)
            {
                glReadBuffer(attachments[i]);
                glReadPixels(0,0,edge,edge,GL_RGBA,GL_FLOAT,result.color[i].data());
            }
            glReadPixels(0,0,edge,edge,GL_DEPTH_STENCIL,GL_UNSIGNED_INT_24_8,result.depthStencil.data());
            return result;
        };
        const auto reference=render(false,false);
        reference.verify(hdr,count);
        const auto owned=render(true,false);
        check(reference.color==owned.color && reference.depthStencil==owned.depthStencil,"pixel parity");
        const auto wrong=render(true,true);
        check(reference.color!=wrong.color && reference.depthStencil!=wrong.depthStencil,"backface control");
        gl.BindFramebuffer(GL_FRAMEBUFFER,window);
        gl.DeleteFramebuffers(1,&fbo);
        glDeleteTextures(5,images);
    }
    const auto before=storage.stats.issued;
    draws[1].command.firstIndex=4;
    check(!storage.submit(1,draws[0].mesh,draws[0].command,true,&ring,draws,2) &&
          !storage.submit(1,standalone,{4,6,4},true) && storage.stats.issued==before,"local range controls");
    check(before==32 && storage.stats.arrays==2 && storage.stats.relocated==16 &&
          storage.stats.cross==8 && ring.stats.commands==16 && !storage.stats.mismatches,"submission counts");
    device.wait(surface.present());
    ring.close();
    storage.close();
    gl.DeleteVertexArrays(1,&vao);
    gl.DeleteBuffers(6,buffers);
    gl.UseProgram(0);
    device.retire(material);
    device.retire(basic);
    surface.close();
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR,"GL errors");
}
}

int main()
{
    try
    {
        run();
        std::cout<<"PASS M5 opaque G-buffer 3/4 MRT HDR/LDR, D24S8, U16 MDI/U32, clip, mask and two-sided coverage\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
