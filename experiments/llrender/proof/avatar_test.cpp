// SPDX-License-Identifier: GPL-3.0-or-later
#include "device.h"
#include "../../../indra/newview/llprojectorshadowpool.h"
#include "../../../indra/newview/llownshadowbudget.h"

// Same typed GL entry points as the viewer, loaded in a hidden WGL context.
#define APIS(X) \
 X(CREATETEXTURES, CreateTextures) X(TEXTURESTORAGE2D, TextureStorage2D) \
 X(TEXTUREPARAMETERI, TextureParameteri) X(CREATEFRAMEBUFFERS, CreateFramebuffers) \
 X(NAMEDFRAMEBUFFERTEXTURE, NamedFramebufferTexture) X(NAMEDFRAMEBUFFERDRAWBUFFER, NamedFramebufferDrawBuffer) \
 X(NAMEDFRAMEBUFFERREADBUFFER, NamedFramebufferReadBuffer) X(CHECKNAMEDFRAMEBUFFERSTATUS, CheckNamedFramebufferStatus) \
 X(CREATEBUFFERS, CreateBuffers) X(NAMEDBUFFERSTORAGE, NamedBufferStorage) X(BINDBUFFER, BindBuffer) \
 X(DELETEBUFFERS, DeleteBuffers) X(DELETEFRAMEBUFFERS, DeleteFramebuffers) X(GETTEXTURESUBIMAGE, GetTextureSubImage) \
 X(GETINTEGERI_V, GetIntegeri_v) X(GETNAMEDFRAMEBUFFERATTACHMENTPARAMETERIV, GetNamedFramebufferAttachmentParameteriv) \
 X(BINDFRAMEBUFFER, BindFramebuffer) X(BINDTEXTUREUNIT, BindTextureUnit) X(CLEARBUFFERFV, ClearBufferfv) \
 X(GETNAMEDBUFFERSUBDATA, GetNamedBufferSubData) X(CLEARTEXIMAGE, ClearTexImage) X(PROGRAMUNIFORM1F, ProgramUniform1f) \
 X(PROGRAMUNIFORM4F, ProgramUniform4f) X(PROGRAMUNIFORM2F, ProgramUniform2f)
#define DECL(type, func) static PFNGL##type##PROC gl##func;
APIS(DECL)
#undef DECL
#include "../../../indra/newview/render_extract/avatar_gpu.h"

using namespace llprojectorpool;
using render_extract::AvatarGpu;

int main() try
{
    Device d;
#define LOAD(type, func) gl##func = reinterpret_cast<PFNGL##type##PROC>(wglGetProcAddress("gl" #func)); require(gl##func != nullptr, "gl" #func);
    APIS(LOAD)
#undef LOAD
    GLuint vao;
    d.CreateVertexArrays(1, &vao);
    d.BindVertexArray(vao);
    const auto prog = d.link({{GL_VERTEX_SHADER, "avatar.vert"}, {GL_FRAGMENT_SHADER, "avatar.frag"}});
    d.UseProgram(prog);
    const auto uniform = [&](const char* name) { return d.GetUniformLocation(prog, name); };
    const float identity[16] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    d.ProgramUniformMatrix4fv(prog, uniform("proj_shadow_matrix"), 1, GL_FALSE, identity);
    glProgramUniform4f(prog, uniform("proj_shadow_grid"), -1, .05f, 15, 16);
    glProgramUniform4f(prog, uniform("proj_shadow_cells[0]"), 0, 0, 512, 480);
    glProgramUniform4f(prog, uniform("proj_shadow_tile"), 0, 0, 0, 1.f/512.f);
    glProgramUniform2f(prog, uniform("proj_shadow_light_size"), .02f, .02f);
    const int range = uniform("range_m");
    require(range >= 0, "missing receiver");
    AvatarGpu gpu, live, fixed;
    require(live.allocate(512) && fixed.allocate(512) && gpu.allocate(512), "D32F allocation");
    glViewport(0, 0, 64, 64);
    glScissor(1, 2, 20, 23);
    const AvatarGpu::Points p{{{31,43},{31,31},{29,22},{50,43}}};
    require(live.prepare(64,64,p) && gpu.prepare(64,64,p), "colour target");
    d.BindFramebuffer(GL_FRAMEBUFFER, live.screen);
    GLuint depth;
    glCreateTextures(GL_TEXTURE_2D, 1, &depth);
    glTextureStorage2D(depth, 1, GL_DEPTH_COMPONENT32F, 64, 64);
    glNamedFramebufferTexture(live.screen, GL_DEPTH_ATTACHMENT, depth, 0);
    auto clear = [](GLuint tex, float z) { glClearTexImage(tex, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &z); };
    clear(depth, 1.f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDepthMask(GL_FALSE);
    d.BindTextureUnit(0, live.atlas);
    const GLfloat grey[4] = {.25f, .25f, .25f, 1.f};
    glClearBufferfv(GL_COLOR, 0, grey);
    // Flat patch normal to a fixed lamp. At normal incidence the blocker depth
    // of its earlier pose is sufficient to shadow a receiver moving away.
    const auto z = [](float m) { return 15.f*(m-.05f)/(14.95f*m); };
    auto walk = [&](unsigned n, float cost, float step, int period, bool wall)
    {
        std::vector<DynamicItem> items(n);
        for (unsigned i = 0; i < n; ++i)
        {
            auto& item = items[i];
            item.key = i+1;
            item.avatar = item.own = item.layer = true;
            item.avatar_draws = item.age_frames = 1;
            item.last_cpu_ms = cost;
        }
        float cached = 2.f;
        int blocked = 0;
        for (int f = 0; f < 24; ++f)
        {
            const float m = 2.f + step*float(f);
            const auto picks = selectFrame({}, items, 2.f, 24, true);
            require(picks.dynamic.size() == n, "selection lost an own face");
            unsigned spent = 0;
            float ms = 0;
            for (auto key : picks.dynamic)
            {
                if (ownBudgetSpent(spent, ms)) continue;
                auto& item = items.at(unpackKey(key)-1);
                item.age_frames = 0;
                if (item.key == 1) cached = m;
                ++spent;
                ms += cost;
            }
            for (auto& i : items) ++i.age_frames;
            const float fixedZ = wall ? z(1.f) : 1.f;
            clear(live.atlas, std::min(z(cached), fixedZ));
            clear(gpu.atlas, std::min(z(m), fixedZ));
            clear(fixed.atlas, fixedZ);
            glProgramUniform1f(prog, range, m);
            if (f % 2) glEnable(GL_DEPTH_TEST);
            else glDisable(GL_DEPTH_TEST);
            gpu.queue(live.hdr, AvatarGpu::pre);
            require(gpu.compare(0, 0, live.atlas, fixed.atlas, [] { glDrawArrays(GL_TRIANGLES, 0, 3); }), "comparison skipped");
            gpu.queue(live.hdr, AvatarGpu::post);
            gpu.collect();
            GLint binding = 0, scissor[4]{};
            glGetIntegeri_v(GL_TEXTURE_BINDING_2D, 0, &binding);
            require(GLuint(binding) == live.atlas, "texture leak");
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &binding);
            glGetIntegerv(GL_SCISSOR_BOX, scissor);
            require(GLuint(binding) == live.screen && !glIsEnabled(GL_SCISSOR_TEST) && scissor[0] == 1 &&
                    scissor[1] == 2 && scissor[2] == 20 && scissor[3] == 23, "framebuffer or scissor leak");
            for (int j = 0; j < AvatarGpu::patches; ++j)
            {
                const auto check = [&](int slot, float expected) {
                    require(std::abs(gpu.mean(slot,j) - expected) < .002f, "unexpected radiance");
                };
                check(0, wall || (step > 0 && f%period) ? 0.f : 1.f);
                check(1, wall ? 0.f : 1.f);
                check(2, wall ? 0.f : 1.f);
                check(AvatarGpu::pre, .25f);
                check(AvatarGpu::post, .25f);
            }
            blocked += gpu.mean(0,0) < .5f;
        }
        std::cout << n << " faces, " << cost << " ms/face, " << step << " m/frame, wall=" << wall
                  << ", scheduled dark=" << blocked << "/24, fresh dark=" << (wall ? 24 : 0) << "/24\n";
    };
    walk(24, .125f, .15f, 1, false);
    walk(48, .125f, .15f, 2, false);
    walk(72, .125f, .15f, 3, false);
    walk(24, .375f, .15f, 2, false);
    walk(36, .375f, .15f, 3, false);
    walk(36, .375f, 0.f, 3, false);
    walk(36, .375f, -.05f, 3, false);
    walk(36, .375f, .15f, 3, true);
    d.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gpu.release();
    live.release();
    fixed.release();
    glDeleteTextures(1, &depth);
    d.DeleteProgram(prog);
    d.DeleteVertexArrays(1, &vao);
    d.wait();
    require(d.errors == 0 && glGetError() == GL_NO_ERROR, "GL diagnostics");
    std::cout << "192 frames, 4 sites, 3 shadow inputs, GL clean\n";
    return 0;
}
catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
