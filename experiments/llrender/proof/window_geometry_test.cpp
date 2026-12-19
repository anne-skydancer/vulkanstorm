// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../gl46/geometry_check.h"

namespace
{
using namespace render;
using namespace render::gl46;
void check(bool value) { if (!value) throw std::runtime_error("M5 geometry control failed"); }

void run(Context& gl, bool coherent)
{
    Device device(gl,2u<<20,256u<<10,coherent);
    GeometryCheck geometry(device,wglGetProcAddress);
    live::Inputs scene;
    constexpr live::Matrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    scene.view=scene.projection=identity;
    scene.matrices.push_back(identity);
    scene.view[12]=-3576.f;
    scene.matrices[0][12]=3576.f;
    scene.projection[0]=.5f;
    scene.projection[5]=.5f;
    check(!geometry.submit(scene));
    auto& draw=scene.draws.emplace_back();
    scene.buffers.push_back({live::Canary::maxVertices,live::Canary::maxIndices,1});
    draw.buffer=draw.model=0;
    draw.range={0,6};
    draw.high=3;
    const std::array<live::Vec4,4> positions{{{-1,-1,0,42},{1,-1,0,42},{1,1,0,42},{-1,1,0,42}}};
    constexpr std::array<std::uint16_t,6> indices{0,1,2,2,3,0};
    check(scene.canary.capture(0,draw,std::as_bytes(std::span(positions)),indices));
    scene.canary.indices[1]=4;
    try { geometry.submit(scene); check(false); }
    catch (const std::invalid_argument&) {}
    scene.canary.indices[1]=1;
    auto disable=reinterpret_cast<PFNGLDISABLEIPROC>(wglGetProcAddress("glDisablei"));
    auto isEnabled=reinterpret_cast<PFNGLISENABLEDIPROC>(wglGetProcAddress("glIsEnabledi"));
    glViewport(11,5,21,17);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glEnable(GL_RASTERIZER_DISCARD);
    glEnable(GL_CULL_FACE);
    glScissor(0,0,0,0);
    disable(GL_BLEND,1);
    disable(GL_SCISSOR_TEST,1);
    GLuint original{};
    gl.CreateVertexArrays(1,&original);
    gl.BindVertexArray(original);
    for (unsigned frame=1;frame<=6;++frame)
    {
        scene.display=frame;
        scene.matrices[0][12]=frame%2 ? 3576.f : 3586.f;
        check(geometry.submit(scene) && !geometry.submit(scene));
        device.wait({device.identity(),frame});
        auto result=geometry.collect();
        check(result && result->display==frame && result->indices==6 &&
              result->samples==(frame%2 ? 128*72 : 0) && !geometry.collect());
        GLint view[4]{},vao{},drawFbo{};
        glGetIntegerv(GL_VIEWPORT,view);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFbo);
        check(view[0]==11 && view[1]==5 && view[2]==21 && view[3]==17 && GLuint(vao)==original && !drawFbo);
        check(glIsEnabled(GL_RASTERIZER_DISCARD) && glIsEnabled(GL_CULL_FACE));
        for (auto flag:{GL_BLEND,GL_SCISSOR_TEST}) check(isEnabled(flag,0) && !isEnabled(flag,1));
    }
    // Largest allowed upload, followed immediately by shutdown.
    draw.range.count=live::Canary::maxIndices;
    draw.high=live::Canary::maxVertices-1;
    scene.canary.positions.resize(live::Canary::maxVertices);
    scene.canary.indices.resize(live::Canary::maxIndices);
    check(geometry.submit(scene));
    check(geometry.close()->indices==live::Canary::maxIndices);
    gl.DeleteVertexArrays(1,&original);
    device.close();
    check(!gl.errors && glGetError()==GL_NO_ERROR);
}
}

int main()
{
    try
    {
        for (bool coherent : {true,false})
        {
            Context gl;
            run(gl,coherent);
        }
        std::cout << "PASS M5 live range, 9216 covered and zero clipped samples, state restoration, ring wrap, both mappings and maximum upload\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
