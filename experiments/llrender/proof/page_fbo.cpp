// SPDX-License-Identifier: GPL-3.0-or-later
// One offscreen WGL context owned by page_fbo.py. Mirror the coloured writer's
// full submit + resolve in native code to avoid a Python call per GL operation.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <chrono>

struct Job { GLuint key, layer, first; };
struct Batch {
    GLuint pool, scratch, framebuffer[31], vao[2];
    GLuint reset, solid, tint, clearAll, solidAll, tintAll, publish, resolve;
    GLuint solidVertices, tintVertices, receiverGroups, pages;
    Job jobs[30];
};
static_assert(sizeof(Batch)==137*sizeof(GLuint));

extern "C" __declspec(dllexport) double submitPages(const Batch* input, unsigned mode, GLuint timer, unsigned repeats)
{
#define IMPORT(type, name) \
    static const auto name = reinterpret_cast<PFNGL##type##PROC>(wglGetProcAddress("gl" #name)); \
    if (!name) return -1
    IMPORT(BEGINQUERY,BeginQuery);
    IMPORT(ENDQUERY,EndQuery);
    IMPORT(MEMORYBARRIER,MemoryBarrier);
    IMPORT(USEPROGRAM,UseProgram);
    IMPORT(DISPATCHCOMPUTE,DispatchCompute);
    IMPORT(BINDVERTEXARRAY,BindVertexArray);
    IMPORT(BINDFRAMEBUFFER,BindFramebuffer);
    IMPORT(NAMEDFRAMEBUFFERTEXTURELAYER,NamedFramebufferTextureLayer);
    IMPORT(VERTEXATTRIBI4UI,VertexAttribI4ui);
    IMPORT(CLEARBUFFERFV,ClearBufferfv);
    IMPORT(DRAWARRAYSINSTANCED,DrawArraysInstanced);
#undef IMPORT
    const auto& b = *input;
    const bool layered = mode == 2;
    const auto n = b.pages;
    if (!n || n > 30 || mode > 2 || !repeats) return -1;
    for (GLuint i=0; i<n; ++i)
        if (b.jobs[i].layer>=30) return -1;
    auto issue = [&] {
        MemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
        UseProgram(b.reset);
        DispatchCompute(8,8,n);
        MemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
        BindVertexArray(b.vao[layered]);
        if (layered) {
            BindFramebuffer(GL_FRAMEBUFFER,b.framebuffer[30]);
            glDepthMask(GL_TRUE);
            glDepthFunc(GL_ALWAYS);
            UseProgram(b.clearAll);
            DrawArraysInstanced(GL_TRIANGLES,0,3,n);
            glDepthFunc(GL_GREATER);
            UseProgram(b.solidAll);
            DrawArraysInstanced(GL_TRIANGLES,3,b.solidVertices,n);
            glDepthMask(GL_FALSE);
            UseProgram(b.tintAll);
            DrawArraysInstanced(GL_TRIANGLES,3+b.solidVertices,b.tintVertices,n);
        } else {
            const GLfloat zero = 0;
            glDepthFunc(GL_GREATER);
            if (!mode) BindFramebuffer(GL_FRAMEBUFFER,b.scratch);
            for (GLuint i=0; i<n; ++i) {
                const auto& job = b.jobs[i];
                VertexAttribI4ui(2,job.key,job.layer,job.first,0);
                if (mode) BindFramebuffer(GL_FRAMEBUFFER,b.framebuffer[job.layer]);
                else NamedFramebufferTextureLayer(b.scratch,GL_DEPTH_ATTACHMENT,b.pool,0,job.layer);
                glDepthMask(GL_TRUE);
                ClearBufferfv(GL_DEPTH,0,&zero);
                UseProgram(b.solid);
                glDrawArrays(GL_TRIANGLES,3,b.solidVertices);
                glDepthMask(GL_FALSE);
                UseProgram(b.tint);
                glDrawArrays(GL_TRIANGLES,3+b.solidVertices,b.tintVertices);
            }
        }
        BindFramebuffer(GL_FRAMEBUFFER,0);
        MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        UseProgram(b.publish);
        DispatchCompute(n,1,1);
        MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        UseProgram(b.resolve);
        DispatchCompute(b.receiverGroups,1,1);
        MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    };
    using Clock = std::chrono::steady_clock;
    if (timer) BeginQuery(GL_TIME_ELAPSED,timer);
    const auto start = Clock::now();
    for (unsigned i=0; i<repeats; ++i) issue();
    const auto stop = Clock::now();
    if (timer) EndQuery(GL_TIME_ELAPSED);
    return std::chrono::duration<double,std::micro>(stop-start).count()/repeats;
}
