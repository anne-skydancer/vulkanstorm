// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../gl46/alpha_indirect.h"
#include "../gl46/window_surface.h"

namespace
{
using namespace render::gl46;
using Entry=AlphaIndirect::Entry;
using Pixel=std::array<GLubyte,4>;
using Image=std::array<Pixel,64>;
void check(bool valid,const char* what) { if (!valid) throw std::runtime_error(what); }
template<class F> void rejects(F operation)
{
    try { operation(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("invalid command ring operation accepted");
}

// The live stochastic depth shader hashes gl_PrimitiveID. Each subdraw
// must restart it at zero just like a separate indexed draw.
constexpr char vertex[]=R"(#version 460 core
layout(location=0) in vec2 position;
flat out ivec2 source;
void main() {
    gl_Position=vec4(position,0,1);
    source=ivec2(gl_BaseVertex,gl_BaseInstance);
})";
constexpr char fragment[]=R"(#version 460 core
flat in ivec2 source;
layout(location=0) out vec4 signal;
void main() { signal=vec4(source,gl_PrimitiveID+1,255)/255.0; }
)";

Image read()
{
    Image result{};
    glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,result.data());
    return result;
}

void run()
{
    Context gl;
    Device device(gl,8u<<20,1u<<20,true);
    auto blit=reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(wglGetProcAddress("glBlitNamedFramebuffer"));
    auto direct=reinterpret_cast<PFNGLDRAWELEMENTSINSTANCEDBASEVERTEXBASEINSTANCEPROC>(
        wglGetProcAddress("glDrawElementsInstancedBaseVertexBaseInstance"));
    check(direct!=nullptr,"missing independent direct draw");
    WindowSurface surface(device,blit,wglGetProcAddress);
    GLuint program{};
    const auto pipeline=device.program(vertex,fragment,[&](GLuint p){ program=p; });
    gl.UseProgram(program);
    const auto target=surface.acquire(8,8);
    glViewport(0,0,8,8);
    glDisable(GL_DITHER);
    glClearColor(0,0,0,0);

    // One unused vertex before two adjacent rectangles, 4x8 pixels each.
    // The diagonals avoid pixel centres so both primitive IDs are observable.
    constexpr GLfloat xy[]={0,0, -1,-1, 0,-1, 0,1, -1,1,  0,-1, 1,-1, 1,1, 0,1};
    constexpr GLushort narrow[]={0,0,0, 0,1,2,0,2,3, 0,0,0, 0,1,2,0,2,3};
    constexpr unsigned pad=65536;
    std::vector<GLuint> wide(pad,0);
    wide.insert(wide.end(),std::begin(narrow),std::end(narrow));
    GLuint buffers[4]{},vao{};
    gl.CreateBuffers(4,buffers);
    gl.NamedBufferStorage(buffers[0],sizeof xy,xy,0);
    gl.NamedBufferStorage(buffers[1],sizeof narrow,narrow,0);
    gl.NamedBufferStorage(buffers[2],GLsizeiptr(wide.size()*sizeof(GLuint)),wide.data(),0);
    gl.NamedBufferStorage(buffers[3],64,nullptr,0);
    gl.CreateVertexArrays(1,&vao);
    gl.VertexArrayVertexBuffer(vao,0,buffers[0],0,2*sizeof(GLfloat));
    gl.VertexArrayAttribFormat(vao,0,2,GL_FLOAT,GL_FALSE,0);
    gl.EnableVertexArrayAttrib(vao,0);
    gl.VertexArrayElementBuffer(vao,buffers[1]);
    gl.BindVertexArray(vao);
    gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,buffers[3]);

    const auto baseline=device.counters().committed;
    AlphaIndirect ring(device);
    const auto& stats=ring.stats;
    check(device.counters().committed==baseline+3*16384*sizeof(Entry),"command storage accounting");
    Entry pair[]={{6,1,3,1,13},{6,1,12,5,91}};
    check(!ring.draw(pair,2,2),"draw before begin");
    rejects([&]{ ring.begin(0); });
    ring.begin(1);
    rejects([&]{ ring.begin(1); });
    {
        Context other;
        rejects([&]{ ring.begin(2); });
        rejects([&]{ ring.close(); });
        check(!other.errors && glGetError()==GL_NO_ERROR,"wrong context touched");
    }
    glClear(GL_COLOR_BUFFER_BIT);
    check(!ring.draw(nullptr,2,2) && !ring.draw(pair,0,2) && !ring.draw(pair,1,2) &&
          !ring.draw(pair,65,2) && !ring.draw(pair,2,3) && !stats.submissions &&
          !stats.full && !stats.busy && read()==Image{},"invalid or singleton submission");

    const auto restored=[&](GLuint elements,GLuint prior)
    {
        GLint active{},array{},bound{},indirect{},fbo{};
        glGetIntegerv(GL_CURRENT_PROGRAM,&active);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&bound);
        glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&indirect);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo);
        check(GLuint(active)==program && GLuint(array)==vao && GLuint(bound)==elements &&
              GLuint(indirect)==prior && GLuint(fbo)==target,"state restore");
    };
    const auto compare=[&](unsigned width,GLuint prior)
    {
        const auto elements=width==2 ? buffers[1] : buffers[2];
        const GLenum type=width==2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        pair[0].firstIndex=(width==2 ? 0u : pad)+3;
        pair[1].firstIndex=(width==2 ? 0u : pad)+12;
        gl.VertexArrayElementBuffer(vao,elements);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,prior);
        glClear(GL_COLOR_BUFFER_BIT);
        for (auto e:pair)
            direct(GL_TRIANGLES,GLsizei(e.count),type,
                reinterpret_cast<const void*>(std::uintptr_t(e.firstIndex)*width),
                GLsizei(e.instances),e.baseVertex,e.baseInstance);
        const auto reference=read();
        for (unsigned i=0;i<reference.size();++i)
        {
            const auto& e=pair[(i%8)/4];
            const unsigned primitive=i/8>2*(i%4) ? 2 : 1;
            const Pixel expected{GLubyte(e.baseVertex),GLubyte(e.baseInstance),GLubyte(primitive),255};
            check(reference[i]==expected,"direct coverage or primitive number");
        }
        glClear(GL_COLOR_BUFFER_BIT);
        check(ring.draw(pair,2,width),"indirect draw");
        restored(elements,prior);
        check(read()==reference,"indirect coverage, base fields or primitive ID mismatch");
    };
    compare(2,buffers[3]);
    compare(4,0);

    // Fill the current slice with 64-command runs. An overflow decline
    // must not consume the 60 remaining entries or submit a prefix.
    std::array<Entry,64> pressure{};
    for (unsigned i=0;i<pressure.size();++i) pressure[i]=pair[i%2];
    for (unsigned i=0;i<255;++i) check(ring.draw(pressure.data(),64,4),"ring fill");
    glClear(GL_COLOR_BUFFER_BIT);
    check(!ring.draw(pressure.data(),64,4) && read()==Image{},"partial full draw");
    check(ring.draw(pressure.data(),60,4) && !ring.draw(pair,2,4) &&
          stats.submissions==258 && stats.commands==16384 && stats.full==2,"ring boundary");
    const auto first=surface.present();
    // Even if glReadPixels has completed, no receipt has been polled.
    ring.begin(4);
    glClear(GL_COLOR_BUFFER_BIT);
    check(!ring.draw(pair,2,4) && stats.busy==1 && device.completed()<first.serial &&
          read()==Image{},"overwrote in-flight commands");
    device.wait(first);
    check(surface.acquire(8,8)==target,"surface reuse");
    ring.begin(7);
    pair[0].baseInstance=163;
    pair[1].baseInstance=202;
    compare(4,buffers[3]);
    compare(2,0);
    check(stats.submissions==260 && stats.commands==16388,"indirect totals");
    const auto last=surface.present();
    rejects([&]{ ring.close(); });
    device.wait(last);
    ring.close();
    ring.close();
    rejects([&]{ ring.begin(8); });
    check(!ring.draw(pair,2,2) && device.counters().committed==baseline,"command retirement");
    gl.DeleteVertexArrays(1,&vao);
    gl.DeleteBuffers(4,buffers);
    gl.UseProgram(0);
    device.retire(pipeline);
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
        std::cout << "PASS M5 alpha indirect, U16/U32 direct pixels, primitive IDs, base fields, restore, pressure and fence wrap\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
