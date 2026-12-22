// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled by sdl_renderer.py with the live context negotiation and owner.
#define LL_LINUX 1
#define LL_SDL2 1
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL2/SDL.h>
#include <atomic>
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include "llgeometrygl.h"
#include "llpalettebuffer.h"
#include "llwindowgl.h"
#include "core_image_formats.h"

#define LL_INFOS(tag) std::cout
#define LL_WARNS(...) std::cerr
#define LL_ENDL std::endl
namespace LLRender { bool sGLCoreProfile = true; }
static struct { float mGLVersion = 4.6f; } gGLManager;
namespace llmesh
{
void discardBindings(std::uint32_t, std::uint32_t) noexcept {}
void restoreBindings() noexcept {}
void abandonBindings() noexcept {}
}
struct LLRenderTarget
{
    inline static GLuint sCurFBO{}, sCurResX{}, sCurResY{};
    static LLRenderTarget* getCurrentBoundTarget() { return nullptr; }
    GLuint getWidth() const { return 0; }
    GLuint getHeight() const { return 0; }
    GLuint getNumTextures() const { return 0; }
    GLuint getDepth() const { return 0; }
    GLuint getTexture(GLuint) const { return 0; }
};
#include "owner.inc"

static void checkPalette()
{
    using namespace llgeometry;
    constexpr GLuint slot = pose::binding;
    float data[24] = {1.f, 2.f, 3.f, -4.f};
    assert(!uploadPalette(data, data, 2).buffer);
    GLint alignment{};
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &alignment);
    assert(alignment > 0);
    GLuint prior{};
    glCreateBuffers(1, &prior);
    glNamedBufferStorage(prior, alignment + sizeof(data), nullptr, 0);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, slot, prior, alignment, sizeof(data));
    GLint indexed{}, generic{};
    {
        Display display(false);
        const auto first = uploadPalette(data, data, 2);
        assert(first.buffer && first.buffer != prior && (first.selector & 255) == 2);
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, slot, &indexed);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &generic);
        assert(GLuint(indexed) == first.buffer && GLuint(generic) == prior);
        {
            Display nested(false);
            assert(!uploadPalette(data, data, 2).buffer);
        }
        assert(uploadPalette(data, data, 2).selector == first.selector);
        data[4] = -9.f;
        const auto next = uploadPalette(data, data, 2);
        assert(next.buffer == first.buffer && next.selector == first.selector + (2u << 8));
        float actual[24]{};
        glGetNamedBufferSubData(next.buffer, (next.selector >> 8) * 48, sizeof(data), actual);
        assert(!std::memcmp(data, actual, sizeof(data)));
    }
    GLint64 offset{}, bytes{};
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, slot, &indexed);
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, slot, &offset);
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, slot, &bytes);
    assert(GLuint(indexed) == prior && offset == alignment && bytes == sizeof(data));
    glDeleteBuffers(1, &prior);
    assert(glGetError() == GL_NO_ERROR);
    std::cout << "PASS SDL display palette upload, reuse, nested view, pose change and range restore\n";
}

struct TestWindow
{
    SDL_GLContext mContext = nullptr;
    SDL_Window* mWindow = nullptr;
    bool mCanShare = false;
    void setupFailure(const char*, const char*, int) {}
    bool open()
    {
        const std::string mWindowTitle = "SDL renderer fixture";
        const auto mSDLFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN;
        const int width = 32, height = 32, mFSAASamples = 0, OSMB_OK = 0;
        const auto ll_round = [](float n) { return int(std::round(n)); };
        const int alphaBits = 8, redBits = 8, greenBits = 8, blueBits = 8, depthBits = 24, stencilBits = 8;
        const float mMaxGLVersion = 4.6f;
        const bool gDebugGL = false;
#include "window.inc"
        return mWindow && mContext && mCanShare;
    }
};

int main(int argc, char** argv)
{
    const bool compatibility = argc > 1 && std::string(argv[1]) == "--compatibility";
    LLRender::sGLCoreProfile = !compatibility;
    assert(SDL_Init(SDL_INIT_VIDEO) == 0);
    assert(!llgeometry::supportsDisplayPalette());
    TestWindow window;
    assert(window.open());
    std::cout << glGetString(GL_RENDERER) << std::endl;
    struct { char* mSysExts = nullptr; } gGLHExts;
    for (int pass = 0; pass < 2; ++pass)
    {
#include "extensions.inc"
        assert(gGLHExts.mSysExts && *gGLHExts.mSysExts && glGetError() == GL_NO_ERROR);
    }
    free(gGLHExts.mSysExts);
    GLint major{}, minor{};
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    const bool eligible = !compatibility && (major > 4 || (major == 4 && minor >= 6));
    assert(llgeometry::supportsDisplayPalette() == eligible);
    if (!compatibility && argc > 1) assert(eligible);
    if (eligible) checkCoreImages();
    llgeometry::initialize();
    assert(llgeometry::available() == eligible);
    assert(llgeometry::acquireWindow(32, 32));
    const auto fbo = llrender::windowFramebuffer;
    assert(bool(fbo) == eligible);
    if (eligible)
    {
        checkPalette();
        llgeometry::Display display(false);
        assert(llgeometry::active());
        llmesh::Region region;
        auto* supply = llmesh::active;
        assert(supply && supply->acquire(region, 1, 16, 3, 6));
        supply->release(region);
    }
    glClearColor(17.f/255.f, 119.f/255.f, 221.f/255.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    assert(llgeometry::prepareSwap());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    unsigned char pixel[4]{};
    glReadPixels(31, 31, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    assert(pixel[0] == 17 && pixel[1] == 119 && pixel[2] == 221);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    SDL_GL_SwapWindow(window.mWindow);
    auto shared = SDL_GL_CreateContext(window.mWindow);
    assert(shared && shared != window.mContext && !llgeometry::available());
    if (eligible) assert(!llgeometry::prepareSwap() && !llgeometry::acquireWindow(8, 8));
    assert(SDL_GL_MakeCurrent(window.mWindow, window.mContext) == 0);
    SDL_GL_DeleteContext(shared);
    assert(llgeometry::available() == eligible && llgeometry::acquireWindow(16, 16));
    if (eligible) assert(llrender::windowFramebuffer && llrender::windowFramebuffer != fbo);
    llgeometry::shutdown();
    assert(!llmesh::active && !llrender::windowFramebuffer && glGetError() == GL_NO_ERROR);
    SDL_GL_DeleteContext(window.mContext);
    SDL_DestroyWindow(window.mWindow);
    SDL_Quit();
    std::cout << "PASS SDL " << (eligible ? "4.6 device + composition" : "native fallback")
              << ", back-buffer pixel, shared context, resize, shutdown\n";
}
