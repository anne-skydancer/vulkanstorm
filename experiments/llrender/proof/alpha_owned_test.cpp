// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../gl46/alpha_owned.h"
#include "../gl46/window_surface.h"
#include <cstddef>

namespace
{
using namespace render::gl46;
using namespace render::alpha_owned;
using Pixel=std::array<GLubyte,4>;
void check(bool valid,const char* what) { if (!valid) throw std::runtime_error(what); }
template<class F> void rejects(F operation)
{
    try { operation(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("invalid alpha storage operation accepted");
}

// Separate planes, two integer formats, normalized colour, and a final
// odd byte so that an accidental packed-stream index offset is visible.
struct Planes
{
    GLfloat position[6]{-1,-1, 3,-1, -1,3};
    Pixel color[3];
    GLushort joints[12]{1,2,3,4, 1,2,3,4, 1,2,3,4};
    GLuint index[3]{70001,70001,70001};
    GLubyte tail{};
    explicit Planes(Pixel p):color{p,p,p} {}
};
constexpr char vertex[]=R"(#version 460 core
layout(location=0) in vec2 position;
layout(location=1) in vec4 color;
layout(location=2) in uvec4 joints;
layout(location=3) in uint index;
layout(location=0) uniform int start;
layout(std430,binding=1) readonly buffer Poses { vec4 rows[]; };
flat out vec4 signal;
void main() {
    int j=start+3*int(joints.x);
    vec4 p=vec4(position,0,1);
    gl_Position=vec4(dot(rows[j],p),dot(rows[j+1],p),dot(rows[j+2],p),1);
    signal=(index==70001u && joints==uvec4(1,2,3,4)) ? color : vec4(0);
})";
constexpr char fragment[]=R"(#version 460 core
flat in vec4 signal;
layout(location=0) out vec4 result;
void main() { result=signal; }
)";

void run()
{
    Context gl;
    Device device(gl,12u<<20,1u<<20,true);
    auto blit=reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(wglGetProcAddress("glBlitNamedFramebuffer"));
    WindowSurface surface(device,blit,wglGetProcAddress);
    GLuint program{};
    const auto pipeline=device.program(vertex,fragment,[&](GLuint p){ program=p; });
    gl.UseProgram(program);
    glViewport(0,0,8,8);
    glDisable(GL_DITHER);
    const auto target=surface.acquire(8,8);
    const auto baseline=device.counters().committed;

    constexpr Pixel red{255,0,59,127}, green{0,255,37,191};
    const Planes before(red),after(green);
    const GLushort shortIndices[]={0,0,0,0,1,2};
    const GLuint wideIndices[]={0,0,0,0,1,2};
    GLuint buffers[4]{},original{};
    OwnedAlpha storage(device);
    buffers[0]=storage.allocate(sizeof before);
    check(buffers[0]!=0,"shared allocation");
    gl.CreateBuffers(3,buffers+1);
    const auto write=reinterpret_cast<PFNGLNAMEDBUFFERSUBDATAPROC>(wglGetProcAddress("glNamedBufferSubData"));
    check(write!=nullptr,"DSA publication");
    write(buffers[0],0,sizeof before,&before);
    gl.NamedBufferStorage(buffers[1],sizeof shortIndices,shortIndices,0);
    gl.NamedBufferStorage(buffers[2],sizeof after,&after,0);
    gl.NamedBufferStorage(buffers[3],sizeof wideIndices,wideIndices,0);
    gl.CreateVertexArrays(1,&original);
    gl.VertexArrayVertexBuffer(original,0,buffers[0],0,8);
    gl.VertexArrayElementBuffer(original,buffers[1]);
    gl.BindVertexArray(original);
    Mesh mesh;
    mesh.revision=1;
    mesh.restoreArray=original;
    mesh.vertices=buffers[0];
    mesh.indices=buffers[1];
    mesh.vertexBytes=offsetof(Planes,tail)+1;
    mesh.indexBytes=sizeof shortIndices;
    mesh.mask=15;
    mesh.attributes[0]={offsetof(Planes,position),8,Format::float2};
    mesh.attributes[1]={offsetof(Planes,color),4,Format::color};
    mesh.attributes[2]={offsetof(Planes,joints),8,Format::joints};
    mesh.attributes[3]={offsetof(Planes,index),4,Format::index};
    auto wide=mesh;
    wide.revision=3;
    wide.indices=buffers[3];
    wide.indexBytes=sizeof wideIndices;
    const Command narrowDraw{3,3,2},wideDraw{3,3,4};
    const auto& stats=storage.stats;
    check(device.counters().committed==baseline+(6u<<20) && stats.supplied==1 &&
          stats.bytes==sizeof before && !stats.failed,"single backing, ring allocation");
    storage.begin(1);
    rejects([&]{ storage.begin(1); });
    std::array<float,24> pose{0,0,0,0, 0,0,0,0, 0,0,0,0,
                              1,0,0,0, 0,1,0,0, 0,0,1,0};
    const auto upload=[&](Id id){ return storage.palette(id,&pose,pose.data(),2); };
    {
        Context other;
        rejects([&]{ storage.begin(2); });
        check(!storage.allocate(32),"foreign supply");
        rejects([&]{ upload(1); });
        rejects([&]{ storage.submit(1,mesh,narrowDraw,true); });
        rejects([&]{ storage.close(); });
        check(!other.errors && glGetError()==GL_NO_ERROR,"wrong context touched");
    }
    check(gl.current() && !upload(2).buffer && !storage.submit(2,mesh,narrowDraw,true) &&
          !storage.submit(1,mesh,{4,3,2},true) && !stats.binds,"display and index bounds");
    const auto first=upload(1);
    const auto hit=upload(1);
    check(first.buffer && first.offset && first.display==1 && first.joints==2 &&
          first.buffer==hit.buffer && first.offset==hit.offset,"palette cache");
    pose[15]=1; // Same identity, move the left edge from x=-1 to x=0.
    const auto moved=upload(1);
    check(moved.buffer==first.buffer && moved.offset==first.offset+6 &&
          stats.uploads==2 && stats.reused==1 && stats.paletteBytes==2*sizeof pose,"pose mutation");
    constexpr Word tooMany=(2u<<20)/48+1;
    std::vector<float> oversized(tooMany*12);
    check(!storage.palette(1,&oversized,oversized.data(),tooMany).buffer && stats.full==1,"palette cap");

    const auto draw=[&](const Mesh& source,Command command,Palette palette,Pixel color,bool shifted)
    {
        gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER,1,palette.buffer);
        gl.ProgramUniform1i(program,0,GLint(palette.offset));
        glClear(GL_COLOR_BUFFER_BIT);
        check(storage.submit(palette.display,source,command,true),"owned draw");
        GLint vao{},element{},position{},ssbo{},active{},fbo{};
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&element);
        gl.GetIntegeri_v(GL_VERTEX_BINDING_BUFFER,0,&position);
        gl.GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&ssbo);
        glGetIntegerv(GL_CURRENT_PROGRAM,&active);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo);
        check(GLuint(vao)==original && GLuint(element)==buffers[1] && GLuint(position)==buffers[0] &&
              GLuint(ssbo)==palette.buffer && GLuint(active)==program && GLuint(fbo)==target,"restore");
        std::array<Pixel,64> pixels{};
        glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        for (unsigned i=0;i<pixels.size();++i)
            check(pixels[i]==(shifted && i%8<4 ? Pixel{} : color),"owned pixel mismatch");
    };
    draw(mesh,narrowDraw,first,red,false);
    draw(mesh,narrowDraw,moved,red,true);
    // Same names, same byte counts, new contents. No relocated index
    // offset, second geometry storage or replay of the old revision.
    const auto stale=mesh;
    write(buffers[0],0,sizeof after,&after);
    mesh.revision=2;
    draw(mesh,narrowDraw,first,green,false);
    check(!storage.submit(1,stale,narrowDraw,true) && stats.declined==1 &&
          stats.stale==1 && stats.binds==2 && stats.hits==1,"same-name stale revision");
    const auto serial=storage.detach(mesh.indices);
    check(serial==device.nextReceipt().serial && !storage.detach(mesh.indices) &&
          stats.released==1 && stats.clears==1,"pool release");

    const auto receipt=surface.present();
    // Do not poll after present. Even on a fast GPU, the timeline has no
    // observed completion yet, so the same ring slot cannot be written.
    storage.begin(4);
    check(!upload(4).buffer && stats.busy==1 && device.completed()<receipt.serial,"busy ring");
    device.wait(receipt);
    check(surface.acquire(8,8)==target,"surface reuse");
    storage.begin(7);
    pose[15]=0;
    const auto reused=upload(7);
    check(reused.display==7 && reused.buffer==first.buffer && reused.offset==first.offset &&
          stats.uploads==3 && stats.paletteBytes==3*sizeof pose,"completed ring reuse");
    draw(mesh,narrowDraw,reused,green,false);
    mesh.mask|=16;
    mesh.attributes[4]=mesh.attributes[0];
    draw(mesh,narrowDraw,reused,green,false);
    draw(wide,wideDraw,reused,green,false);
    check(stats.binds==5 && stats.hits==1 && stats.arrays==2 && stats.supplied==1 &&
          stats.bytes==sizeof before && stats.issued==6 && stats.immutable==6 &&
          stats.checks==6 && !stats.mismatches,"shared layouts");
    // Two independent volume publications on one page. Leave gaps at
    // both starts and between them, and assign revisions in reverse order.
    AlphaIndirect ring(device);
    ring.begin(7);
    GLuint page[2]{};
    gl.CreateBuffers(2,page);
    gl.NamedBufferStorage(page[0],384,nullptr,GL_DYNAMIC_STORAGE_BIT);
    gl.NamedBufferStorage(page[1],64,nullptr,GL_DYNAMIC_STORAGE_BIT);
    Draw run[2];
    for (Word i=0;i<2;++i)
    {
        auto& m=run[i].mesh;
        m=mesh;
        m.mask=15;
        m.attributes[4]={};
        m.token=1+i;
        m.revision=50-i;
        m.baseVertex=4+4*i;
        m.indexOffset=8+24*i;
        m.pageBytes=384;
        m.pageIndexBytes=64;
        m.vertices=page[0];
        m.indices=page[1];
        const Word offsets[]={0,96,144,240};
        Planes shape(i ? green : red);
        if (i) shape.position[0]=shape.position[4]=0.f;
        const void* src[]={shape.position,shape.color,shape.joints,shape.index};
        for (Word j=0;j<4;++j)
        {
            auto& field=m.attributes[j];
            field.offset=offsets[j];
            write(page[0],field.offset+m.baseVertex*field.stride,3*field.stride,src[j]);
        }
        write(page[1],m.indexOffset,sizeof shortIndices,shortIndices);
        run[i].command=narrowDraw;
    }
    glClear(GL_COLOR_BUFFER_BIT);
    check(storage.submit(7,run[0].mesh,narrowDraw,true,&ring,run,2),"paired MDI");
    check(stats.cross==1 && stats.grouped==2 && ring.stats.commands==2,"MDI accounting");
    std::array<Pixel,64> pagePixels{};
    glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,pagePixels.data());
    for (Word i=0;i<64;++i) check(pagePixels[i]==(i%8<4 ? red : green),"page pixels");
    // Offsets remain local to each lease even if the global buffer is larger.
    run[1].command.firstIndex=4;
    check(!storage.submit(7,run[0].mesh,narrowDraw,true,&ring,run,2) && ring.stats.commands==2,
          "out of local range issued");
    const auto last=surface.present();
    rejects([&]{ storage.close(); });
    device.wait(last);
    ring.close();
    storage.dropPage(page[0]);
    gl.DeleteBuffers(2,page);
    gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER,1,0);
    storage.close();
    storage.close();
    rejects([&]{ storage.begin(8); });
    GLint length{};
    gl.GetNamedBufferParameteriv(buffers[0],GL_BUFFER_SIZE,&length);
    check(device.counters().committed==baseline && length==sizeof before,
          "pool allocation survives device storage close");
    gl.DeleteVertexArrays(1,&original);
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
        std::cout << "PASS M5 owned alpha, shared U16/U32 pixels, revisions, restore, pose mutation and fence wrap\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
