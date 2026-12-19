// SPDX-License-Identifier: GPL-3.0-or-later
// Native GL 4.6 window bridge. No viewer or on-screen window.
#include "../gl46/context_win32.h"
#include "../gl46/window_surface.h"

namespace
{
using namespace render::gl46;
using Pixel = std::array<GLubyte, 4>;
constexpr unsigned slot = 4096;

void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
template<class Error = std::logic_error, class F>
void rejects(F action)
{
    try { action(); }
    catch (const Error&) { return; }
    throw std::runtime_error("invalid surface operation accepted");
}

PROC lookup(const char* name)
{
    PROC proc = wglGetProcAddress(name);
    auto address = reinterpret_cast<std::intptr_t>(proc);
    if (address >= -1 && address <= 3) throw std::runtime_error(name);
    return proc;
}

// Context owns an offscreen bootstrap. A second hidden drawable explicitly
// selects the double buffered, sRGB-capable back buffer needed by the viewer.
struct Window : Api
{
    HGLRC prior = wglGetCurrentContext();
    HDC previous = wglGetCurrentDC();
    HWND window{};
    HDC dc{};
    HGLRC context{};
    int errors{};

    static void APIENTRY debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei,
                               const GLchar* msg, const void* data)
    {
        if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR ||
            severity == GL_DEBUG_SEVERITY_HIGH)
        {
            std::cerr << msg << '\n';
            ++*static_cast<int*>(const_cast<void*>(data));
        }
    }

    void open()
    {
        auto choose = reinterpret_cast<PFNWGLCHOOSEPIXELFORMATARBPROC>(lookup("wglChoosePixelFormatARB"));
        auto create = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(lookup("wglCreateContextAttribsARB"));
        window = CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,17,13,nullptr,nullptr,nullptr,nullptr);
        check(window && (dc = GetDC(window)) != nullptr, "hidden window");
        const int request[] = {
            WGL_DRAW_TO_WINDOW_ARB,TRUE, WGL_SUPPORT_OPENGL_ARB,TRUE, WGL_DOUBLE_BUFFER_ARB,TRUE,
            WGL_PIXEL_TYPE_ARB,WGL_TYPE_RGBA_ARB, WGL_COLOR_BITS_ARB,24, WGL_ALPHA_BITS_ARB,8,
            WGL_SAMPLE_BUFFERS_ARB,0, WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB,TRUE, 0};
        int format{};
        UINT count{};
        check(choose(dc,request,nullptr,1,&format,&count) && count, "double buffered sRGB format");
        PIXELFORMATDESCRIPTOR descriptor{};
        check(DescribePixelFormat(dc,format,sizeof descriptor,&descriptor) &&
              SetPixelFormat(dc,format,&descriptor), "set window format");
        const int attr[] = {WGL_CONTEXT_MAJOR_VERSION_ARB,4,WGL_CONTEXT_MINOR_VERSION_ARB,6,
            WGL_CONTEXT_PROFILE_MASK_ARB,WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            WGL_CONTEXT_FLAGS_ARB,WGL_CONTEXT_DEBUG_BIT_ARB,0};
        context = create(dc,nullptr,attr);
        check(context && wglMakeCurrent(dc,context), "4.6 core window context");
        load(lookup);
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        DebugMessageCallback(debug,&errors);
        GLint buffers{}, samples{}, encoding{};
        glGetIntegerv(GL_DOUBLEBUFFER,&buffers);
        glGetIntegerv(GL_SAMPLE_BUFFERS,&samples);
        auto attachment = reinterpret_cast<PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC>(
            lookup("glGetFramebufferAttachmentParameteriv"));
        attachment(GL_FRAMEBUFFER,GL_BACK_LEFT,GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING,&encoding);
        auto attributes = reinterpret_cast<PFNWGLGETPIXELFORMATATTRIBIVARBPROC>(
            lookup("wglGetPixelFormatAttribivARB"));
        int capable{};
        const int srgb = WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB;
        check(attributes(dc,format,0,1,&srgb,&capable) && capable && buffers && !samples,
              "unexpected back buffer");
        glDisable(GL_DITHER);
        glEnable(GL_FRAMEBUFFER_SRGB);
        glClearColor(64/255.f,128/255.f,191/255.f,1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        Pixel encoded{};
        glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,encoded.data());
        glDisable(GL_FRAMEBUFFER_SRGB);
        std::cout << "doublebuffer=" << buffers << " sample_buffers=" << samples
                  << " reported_color_encoding=" << encoding << " wgl_srgb=" << capable
                  << " encoded_red=" << int(encoded[0]) << '\n';
        check(encoded[0] > 128, "sRGB poison did not encode");
    }
    bool current() const { return context && wglGetCurrentContext() == context; }
    ~Window()
    {
        if (current() && DebugMessageCallback) DebugMessageCallback(nullptr,nullptr);
        if (current()) wglMakeCurrent(previous,prior);
        if (context) wglDeleteContext(context);
        if (dc) ReleaseDC(window,dc);
        if (window) DestroyWindow(window);
    }
};

PFNGLBLITNAMEDFRAMEBUFFERPROC copyPixels{};
unsigned copies{};
void APIENTRY observe(GLuint from, GLuint to, GLint sx, GLint sy, GLint ex, GLint ey,
                      GLint dx, GLint dy, GLint right, GLint top, GLbitfield mask, GLenum filter)
{
    ++copies;
    check(from && !to && !glIsEnabled(GL_SCISSOR_TEST) && !glIsEnabled(GL_FRAMEBUFFER_SRGB),
          "unclean presentation state");
    copyPixels(from,to,sx,sy,ex,ey,dx,dy,right,top,mask,filter);
}

void limited(Context& gl)
{
    Device device(gl,3*slot+8*4*4+4*8*8,slot,true);
    rejects<std::invalid_argument>([&]{ WindowSurface invalid(device,nullptr,lookup); });
    auto blit = reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(lookup("glBlitNamedFramebuffer"));
    WindowSurface surface(device,blit,lookup);
    const GLuint original = surface.acquire(4,4);
    glDisable(GL_DITHER);
    glClearColor(64/255.f,128/255.f,191/255.f,1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    // The replacement colour fits but its depth doesn't. Keep the old contents.
    rejects<std::length_error>([&]{ surface.acquire(8,8); });
    check(surface.acquire(4,4) == original, "failed resize discarded target");
    Pixel pixel{};
    glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel.data());
    check(pixel == Pixel{64,128,191,255}, "failed resize lost producer pixels");
    surface.close();
    device.wait({device.identity(),2});
    check(device.counters().retirements == 3 && device.counters().committed == 3*slot,
          "failed resize leaked images");
    device.close();
}

Pixel colour(int x, int y, int phase)
{
    return {GLubyte(10+x*9),GLubyte(25+y*8),GLubyte(55+phase*12),255};
}

void paint(int w, int h, int phase)
{
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_SCISSOR_TEST);
    glClearDepth(.375);
    glClear(GL_DEPTH_BUFFER_BIT);
    GLfloat z{};
    glReadPixels(0,0,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&z);
    check(z == .375f, "depth attachment");
    glEnable(GL_SCISSOR_TEST);
    for (int y=0; y<h; ++y)
        for (int x=0; x<w; ++x)
        {
            const auto p = colour(x,y,phase);
            glScissor(x,y,1,1);
            glClearColor(p[0]/255.f,p[1]/255.f,p[2]/255.f,1.f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
    glScissor(0,0,0,0);
    glEnable(GL_FRAMEBUFFER_SRGB);
}

void exercise(Window& gl)
{
    copyPixels = reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(lookup("glBlitNamedFramebuffer"));
    Device device(gl,1u<<20,slot,true);
    WindowSurface surface(device,observe,lookup);
    unsigned swaps{};
    std::size_t compared{};
    auto present = [&](GLuint fbo, int w, int h, int phase, std::uint64_t serial)
    {
        const auto receipt = surface.present();
        check(receipt.epoch == device.identity() && receipt.serial == serial, "receipt");
        check(glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_FRAMEBUFFER_SRGB), "state not restored");
        GLint draw{}, read{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
        check(GLuint(draw)==fbo && GLuint(read)==fbo, "presentation changed producer binding");
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER,0);
        glReadBuffer(GL_BACK);
        std::vector<Pixel> pixels(std::size_t(w)*h);
        glReadPixels(0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER,fbo);
        for (int y=0; y<h; ++y)
            for (int x=0; x<w; ++x)
                check(pixels[std::size_t(y)*w+x] == colour(x,y,phase), "back buffer differs");
        compared += pixels.size();
        check(SwapBuffers(gl.dc) != 0, "host swap");
        ++swaps;
        rejects([&]{ surface.present(); });
        check(copies == swaps && device.nextReceipt().serial == serial+1, "duplicate presentation");
    };

    check(!surface.acquire(0,13) && !surface.acquire(17,0), "zero extent");
    rejects([&]{ surface.present(); });
    check(device.nextReceipt().serial == 1 && device.counters().committed == 3*slot, "empty frame");
    const auto first = surface.acquire(17,13);
    paint(17,13,1);
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER,0);
    rejects([&]{ surface.present(); });
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER,first);
    check(!copies && device.nextReceipt().serial == 1, "unbalanced read submitted");
    present(first,17,13,1,1);
    check(surface.acquire(17,13) == first, "steady target churn");
    paint(17,13,2);
    check(surface.acquire(17,13) == first && copies == 1, "skipped swap published");
    paint(17,13,3);
    present(first,17,13,3,3);

    // Resize a still-acquired view. It must fence without a blit, and
    // retain the old images until that exact submission has retired.
    check(surface.acquire(17,13)==first, "unexpected generation");
    paint(17,13,4);
    const auto second = surface.acquire(9,7);
    check(second && second!=first && copies==2 && device.completed()<4 &&
          device.counters().retirements==0, "premature resize retirement");
    paint(9,7,5);
    present(second,9,7,5,5);
    const auto third = surface.acquire(11,8);
    check(third && third!=second && device.completed()>=4 &&
          device.counters().retirements>=2, "obsolete generation still live");
    paint(11,8,6);
    check(!surface.acquire(0,0) && device.nextReceipt().serial==7 && copies==3, "minimize published");
    rejects([&]{ surface.present(); });
    check(surface.acquire(11,8)==third, "resume changed generation");
    paint(11,8,7);
    surface.close();
    check(device.completed()<7 && device.counters().retirements<=4, "early close retirement");
    device.wait({device.identity(),7});
    const auto stats = device.counters();
    const auto submissions = device.completed();
    check(submissions==7 && stats.retirements==6 && stats.committed==3*slot &&
          copies==3 && swaps==3 && stats.raw>=3 && compared==505, "missing retirement or dependency");
    surface.close();
    device.close();
    rejects([&]{ surface.acquire(1,1); });
    check(!gl.errors && glGetError()==GL_NO_ERROR, "window GL errors");
    std::cout << "window submissions=" << submissions << " back_pixels=" << compared
              << " copies=" << copies << " swaps=" << swaps
              << " retired=" << stats.retirements << " waits=" << stats.waits << '\n';
}
}

int main()
{
    try
    {
        Context gl;
        std::cout << glGetString(GL_RENDERER) << " / " << glGetString(GL_VERSION) << '\n';
        limited(gl);
        {
            Window window;
            window.open();
            exercise(window);
        }
        check(gl.current() && !gl.errors && glGetError()==GL_NO_ERROR, "bootstrap restore");
        std::cout << "window surface passed\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
