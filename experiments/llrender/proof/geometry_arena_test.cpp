// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../gl46/geometry_arena.h"
#include "../gl46/window_surface.h"
#include <random>

namespace
{
using namespace render::gl46;
using llmesh::Region;
using Pixel=std::array<GLubyte,4>;
constexpr GLuint mask=1u|64u|(1u<<13);
constexpr Pixel red{255,0,0,255}, green{0,255,0,255};

void check(bool valid,const char* why)
{
    if (!valid) throw std::runtime_error(why);
}
template<class F> void rejects(F operation)
{
    try { operation(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("invalid geometry operation accepted");
}
GLuint dropped{},lastVertex{},lastIndex{};
void beforeDelete(GLuint v,GLuint i) noexcept
{
    ++dropped;
    lastVertex=v;
    lastIndex=i;
}

constexpr char vertex[]=R"(#version 460 core
layout(location=0) in vec3 position;
layout(location=1) in vec4 color;
layout(location=2) in uint textureIndex;
flat out vec4 signal;
void main(){
    gl_Position=vec4(position,1);
    signal=textureIndex==70001u ? color : vec4(0);
})";
constexpr char fragment[]=R"(#version 460 core
flat in vec4 signal;
layout(location=0) out vec4 result;
void main(){ result=signal; }
)";

// Bind once. Address the second mesh via its base vertex and byte offset,
// including an integer alias of position.w, colour plane and a local prefix.
void pixels(Context& gl,Device& device,const Region& a,const Region& b)
{
    auto write=reinterpret_cast<PFNGLNAMEDBUFFERSUBDATAPROC>(wglGetProcAddress("glNamedBufferSubData"));
    check(write!=nullptr,"no DSA upload");
    struct Position { GLfloat x,y,z; GLuint index; };
    const Position pos[]={{-1,-1,0,70001},{3,-1,0,70001},{-1,3,0,70001}};
    const GLushort idx[]={0,0,1,2};
    const auto plane=GLintptr(a.vertexCapacity)*sizeof(Position);
    auto upload=[&](const Region& r,Pixel p)
    {
        const Pixel colors[]={p,p,p};
        write(r.vertices,r.baseVertex*sizeof(Position),sizeof pos,pos);
        write(r.vertices,plane+r.baseVertex*sizeof(Pixel),sizeof colors,colors);
        write(r.indices,r.indexOffset,sizeof idx,idx);
    };
    upload(a,red);
    upload(b,green);
    GLuint prog{},vao{};
    const auto handle=device.program(vertex,fragment,[&](GLuint p){ prog=p; });
    gl.UseProgram(prog);
    gl.CreateVertexArrays(1,&vao);
    gl.VertexArrayVertexBuffer(vao,0,a.vertices,0,sizeof(Position));
    gl.VertexArrayVertexBuffer(vao,1,a.vertices,plane,sizeof(Pixel));
    gl.VertexArrayAttribFormat(vao,0,3,GL_FLOAT,GL_FALSE,0);
    gl.VertexArrayAttribFormat(vao,1,4,GL_UNSIGNED_BYTE,GL_TRUE,0);
    gl.VertexArrayAttribIFormat(vao,2,1,GL_UNSIGNED_INT,12);
    gl.VertexArrayAttribBinding(vao,2,0);
    for (GLuint i=0;i<3;++i) gl.EnableVertexArrayAttrib(vao,i);
    gl.VertexArrayElementBuffer(vao,a.indices);
    gl.BindVertexArray(vao);
    glDisable(GL_DITHER);
    glViewport(0,0,8,8);
    auto draw=[&](const Region& r,Pixel expected)
    {
        glClear(GL_COLOR_BUFFER_BIT);
        gl.DrawElementsBaseVertex(GL_TRIANGLES,3,GL_UNSIGNED_SHORT,
            reinterpret_cast<const void*>(r.indexOffset+sizeof(GLushort)),GLint(r.baseVertex));
        std::array<Pixel,64> data{};
        glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
        for (auto p:data) check(p==expected,"cross-region read or invalid plane");
    };
    draw(b,green);
    draw(a,red);
    const Pixel blue{0,0,255,255};
    write(a.vertices,plane+(a.baseVertex+2)*sizeof(Pixel),sizeof(Pixel),blue.data());
    draw(a,blue);
    draw(b,green);
    gl.BindVertexArray(0);
    gl.DeleteVertexArrays(1,&vao);
    gl.UseProgram(0);
    device.retire(handle);
}

void run()
{
    Context gl;
    Device device(gl,8u<<20,1u<<20,true);
    auto blit=reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(wglGetProcAddress("glBlitNamedFramebuffer"));
    WindowSurface surface(device,blit,wglGetProcAddress);
    surface.acquire(8,8);
    const auto baseline=device.counters().committed;
    GeometryArena arena(device,beforeDelete);
    const auto& s=arena.stats;
    arena.begin();
    Region a,b,c;
    check(!arena.acquire(a,0,64,3,8) && !arena.acquire(a,mask,64,0,8) &&
          !arena.acquire(a,mask,64,3,0) && !arena.acquire(a,mask,64,~0u,8) &&
          !arena.acquire(a,mask,64,3,~0u) && !a.token && !s.pages,"invalid request published");
    check(arena.acquire(a,mask,64,3,8) && arena.acquire(b,mask,64,3,8),"paired allocation");
    check(a.epoch==device.identity() && a.layout==mask && a.token!=b.token &&
          a.vertices==b.vertices && a.indices==b.indices && a.vertices!=a.indices &&
          b.baseVertex>=3 && b.indexOffset>=8 && !a.baseVertex && !a.indexOffset &&
          s.pages==1 && device.counters().committed==baseline+s.bytes,"page identity");
    for (auto name:{a.vertices,a.indices})
    {
        GLint immutable{},bytes{};
        gl.GetNamedBufferParameteriv(name,GL_BUFFER_IMMUTABLE_STORAGE,&immutable);
        gl.GetNamedBufferParameteriv(name,GL_BUFFER_SIZE,&bytes);
        check(immutable && GLuint(bytes)==(name==a.vertices ? a.vertexCapacity*64 : a.indexCapacity),
              "storage allocation");
    }
    pixels(gl,device,a,b);
    {
        Context other;
        rejects([&]{ arena.acquire(c,mask,64,3,8); });
        rejects([&]{ arena.close(); });
        check(!other.errors && !c.token,"foreign context modified");
    }
    auto invalid=a;
    ++invalid.epoch;
    arena.retire(invalid);
    invalid=b;
    invalid.baseVertex=a.baseVertex;
    arena.retire(invalid);
    check(s.failures==2 && s.live==2,"foreign or corrupt lease accepted");
    arena.retire(a);
    arena.retire(a);
    check(s.failures==3 && s.retired==1 && s.live==1,"double retirement");
    auto receipt=surface.present();
    rejects([&]{ arena.close(); });
    arena.begin(); // No poll. Even a fast display has no observed completion.
    check(arena.acquire(c,mask,64,3,8) && c.baseVertex!=a.baseVertex && c.indexOffset!=a.indexOffset &&
          !s.reused && !device.counters().waits,"premature reuse or blocking");
    device.wait(receipt);
    surface.acquire(8,8);
    arena.begin();
    Region again;
    check(arena.acquire(again,mask,64,3,8) && again.baseVertex==a.baseVertex &&
          again.indexOffset==a.indexOffset && again.token!=a.token && s.reused==1,"completed reuse");
    arena.retire(a);
    check(s.failures==4 && s.live==3,"stale token released new owner");
    arena.retire(c);
    arena.retire(again);
    arena.retire(b);

    // Keep retired entries queued while the lease table rehashes. One page
    // fits the budget. Reject overlap in either stream and check coalescing.
    std::vector<bool> vs(a.vertexCapacity),is(a.indexCapacity);
    std::vector<Region> leases;
    std::mt19937 rng(173);
    auto mark=[](std::vector<bool>& bits,GLuint start,GLuint count) {
        check(start%4==0 && start+count<=bits.size(),"misaligned or oversized extent");
        for (GLuint j=0;j<count;++j)
        {
            check(!bits[start+j],"range overlaps a live region");
            bits[start+j]=true;
        }
    };
    for (const auto& r:{again,b,c}) { mark(vs,r.baseVertex,3); mark(is,r.indexOffset,8); }
    for (;;)
    {
        const GLuint v=1+rng()%80, i=1+rng()%310;
        Region r;
        if (!arena.acquire(r,mask,64,v,i)) break;
        check(r.vertices==a.vertices && r.indices==a.indices,"exceeded page budget");
        mark(vs,r.baseVertex,v);
        mark(is,r.indexOffset,i);
        leases.push_back(r);
    }
    check(leases.size()>200 && s.live==leases.size(),"insufficient fragmentation coverage");
    std::shuffle(leases.begin(),leases.end(),rng);
    for (const auto& r:leases) arena.retire(r);
    Region whole;
    check(!arena.acquire(whole,mask,64,a.vertexCapacity,a.indexCapacity) &&
          !arena.acquire(whole,mask+2,64,3,8) && !dropped && !s.live,"evicted outstanding page");
    device.wait(surface.present());
    surface.acquire(8,8);
    arena.begin();
    check(arena.acquire(whole,mask,64,a.vertexCapacity,a.indexCapacity) &&
          whole.vertices==a.vertices && whole.indices==a.indices &&
          !whole.baseVertex && !whole.indexOffset,"range coalescing");
    arena.retire(whole);
    device.wait(surface.present());
    arena.begin();
    Region replacement;
    check(arena.acquire(replacement,mask+2,64,3,8) && dropped==1 && lastVertex==a.vertices &&
          lastIndex==a.indices && s.pages==1 && s.peak==s.bytes && s.failures==4 &&
          s.acquired==s.retired+1 && s.live==1,"reclaim completed empty page");
    arena.close();
    arena.close();
    check(dropped==2 && !s.pages && !s.bytes && device.counters().committed==baseline,
          "teardown accounting");
    surface.close();
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR,"driver failures");
    std::cout<<"PASS M5 geometry arena, 256 pixels, planar attributes, partial update, "
             <<leases.size()<<" fragmented regions, stale rejection, fence reuse and page pressure\n";
}
}

int main()
{
    try { run(); return 0; }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
