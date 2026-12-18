// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
#include "api.h"
#include <iostream>
#include <thread>
#include <stdexcept>
#include <string>
#include <vector>

namespace render::gl46
{
// Owned offscreen surface. No sharing, presentation or viewer dependency.
class Context : public Api
{
    HWND window{};
    HDC dc{};
    HGLRC context{}, bootstrap{};
    HDC priorDC = wglGetCurrentDC();
    HGLRC prior = wglGetCurrentContext();
    std::thread::id thread = std::this_thread::get_id();

    static void checkContext(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    static PROC lookup(const char* name)
    {
        PROC proc = wglGetProcAddress(name);
        const auto value = reinterpret_cast<std::intptr_t>(proc);
        return (value >= -1 && value <= 3) ? nullptr : proc;
    }
    static void APIENTRY debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg,
                               const void* count) {
        if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR ||
            severity == GL_DEBUG_SEVERITY_HIGH) {
            ++*static_cast<int*>(const_cast<void*>(count));
            std::cerr << msg << '\n';
        }
    }


    void release() noexcept
    {
        if (std::this_thread::get_id() != thread) std::terminate();
        if (context && wglGetCurrentContext() == context && DebugMessageCallback)
            DebugMessageCallback(nullptr,nullptr);
        if (wglGetCurrentContext() != prior) wglMakeCurrent(priorDC,prior);
        if (bootstrap) wglDeleteContext(bootstrap);
        if (context) wglDeleteContext(context);
        if (dc) ReleaseDC(window,dc);
        if (window) DestroyWindow(window);
    }
    void initialize(bool diagnostics, bool requestResetNotification)
    {
        window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
        checkContext(window != nullptr, "CreateWindowExW");
        dc = GetDC(window);
        checkContext(dc != nullptr,"GetDC");
        PIXELFORMATDESCRIPTOR p{};
        p.nSize = sizeof p;
        p.nVersion = 1;
        p.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
        p.iPixelType = PFD_TYPE_RGBA;
        p.cColorBits = 32;
        const int fmt = ChoosePixelFormat(dc, &p);
        checkContext(fmt && SetPixelFormat(dc, fmt, &p), "pixel format");
        bootstrap = wglCreateContext(dc);
        checkContext(bootstrap && wglMakeCurrent(dc, bootstrap), "WGL bootstrap");
        auto create = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(lookup("wglCreateContextAttribsARB"));
        checkContext(create != nullptr, "WGL_ARB_create_context");
        auto extensions = reinterpret_cast<PFNWGLGETEXTENSIONSSTRINGARBPROC>(lookup("wglGetExtensionsStringARB"));
        const char* names = extensions ? extensions(dc) : nullptr;
        const bool robust = requestResetNotification && names &&
            (" "+std::string(names)+" ").find(" WGL_ARB_create_context_robustness ") != std::string::npos;
        const int attr[] = {WGL_CONTEXT_MAJOR_VERSION_ARB,4,WGL_CONTEXT_MINOR_VERSION_ARB,6,
            WGL_CONTEXT_PROFILE_MASK_ARB,WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            WGL_CONTEXT_FLAGS_ARB,diagnostics ? WGL_CONTEXT_DEBUG_BIT_ARB : 0,
            robust ? WGL_CONTEXT_RESET_NOTIFICATION_STRATEGY_ARB : 0, WGL_LOSE_CONTEXT_ON_RESET_ARB, 0};
        context = create(dc, nullptr, attr);
        wglMakeCurrent(nullptr,nullptr);
        wglDeleteContext(bootstrap);
        bootstrap = nullptr;
        checkContext(context && wglMakeCurrent(dc,context), "4.6 core context");
        GLint major=0, minor=0, profile=0;
        glGetIntegerv(GL_MAJOR_VERSION,&major);
        glGetIntegerv(GL_MINOR_VERSION,&minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&profile);
        checkContext(10*major+minor >= 46 && (profile & GL_CONTEXT_CORE_PROFILE_BIT), "wrong GL context");
        GLint flags = 0;
        glGetIntegerv(GL_CONTEXT_FLAGS,&flags);
        checkContext(!diagnostics || (flags & GL_CONTEXT_FLAG_DEBUG_BIT) != 0,"debug context unavailable");
        GLint strategy=0;
        glGetIntegerv(GL_RESET_NOTIFICATION_STRATEGY,&strategy);
        resetNotification = strategy==GL_LOSE_CONTEXT_ON_RESET;
        checkContext(!robust || resetNotification,"reset notification unavailable");
        load(lookup);
        if (diagnostics)
        {
            glEnable(GL_DEBUG_OUTPUT);
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            DebugMessageCallback(debug,&errors);
        }
    }

public:
    int errors = 0;
    bool resetNotification = false;
    explicit Context(bool diagnostics=true, bool requestResetNotification=true)
    {
        try { initialize(diagnostics,requestResetNotification); }
        catch (...) { release(); throw; }
    }
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
    ~Context() { release(); }
    bool current() const noexcept
    {
        return std::this_thread::get_id()==thread && context && wglGetCurrentContext()==context;
    }
};
} // namespace render::gl46
