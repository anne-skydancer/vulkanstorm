// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

inline void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

#define API_LIST(X) \
 X(CREATEBUFFERS, CreateBuffers) X(NAMEDBUFFERSTORAGE, NamedBufferStorage) \
 X(GETNAMEDBUFFERSUBDATA, GetNamedBufferSubData) X(BINDBUFFERBASE, BindBufferBase) \
 X(BINDBUFFER, BindBuffer) X(DELETEBUFFERS, DeleteBuffers) \
 X(CREATEVERTEXARRAYS, CreateVertexArrays) X(DELETEVERTEXARRAYS, DeleteVertexArrays) \
 X(BINDVERTEXARRAY, BindVertexArray) X(VERTEXARRAYVERTEXBUFFER, VertexArrayVertexBuffer) \
 X(VERTEXARRAYATTRIBBINDING, VertexArrayAttribBinding) X(VERTEXARRAYBINDINGDIVISOR, VertexArrayBindingDivisor) \
 X(VERTEXARRAYATTRIBIFORMAT, VertexArrayAttribIFormat) X(VERTEXARRAYATTRIBFORMAT, VertexArrayAttribFormat) \
 X(ENABLEVERTEXARRAYATTRIB, EnableVertexArrayAttrib) X(VERTEXARRAYELEMENTBUFFER, VertexArrayElementBuffer) \
 X(CREATETEXTURES, CreateTextures) X(TEXTURESTORAGE3D, TextureStorage3D) \
 X(TEXTUREPARAMETERI, TextureParameteri) X(BINDTEXTUREUNIT, BindTextureUnit) X(GETTEXTUREIMAGE, GetTextureImage) \
 X(CREATEFRAMEBUFFERS, CreateFramebuffers) X(DELETEFRAMEBUFFERS, DeleteFramebuffers) \
 X(BINDFRAMEBUFFER, BindFramebuffer) X(NAMEDFRAMEBUFFERTEXTURELAYER, NamedFramebufferTextureLayer) \
 X(CHECKNAMEDFRAMEBUFFERSTATUS, CheckNamedFramebufferStatus) X(NAMEDFRAMEBUFFERDRAWBUFFER, NamedFramebufferDrawBuffer) \
 X(NAMEDFRAMEBUFFERREADBUFFER, NamedFramebufferReadBuffer) X(CLIPCONTROL, ClipControl) \
 X(CREATEPROGRAM, CreateProgram) X(CREATESHADER, CreateShader) X(SHADERSOURCE, ShaderSource) \
 X(BINDATTRIBLOCATION, BindAttribLocation) X(GETUNIFORMLOCATION, GetUniformLocation) \
 X(PROGRAMUNIFORMMATRIX4FV, ProgramUniformMatrix4fv) \
 X(COMPILESHADER, CompileShader) X(GETSHADERIV, GetShaderiv) X(GETSHADERINFOLOG, GetShaderInfoLog) \
 X(ATTACHSHADER, AttachShader) X(LINKPROGRAM, LinkProgram) X(GETPROGRAMIV, GetProgramiv) \
 X(GETPROGRAMINFOLOG, GetProgramInfoLog) X(USEPROGRAM, UseProgram) X(DELETESHADER, DeleteShader) \
 X(DELETEPROGRAM, DeleteProgram) X(MEMORYBARRIER, MemoryBarrier) X(DISPATCHCOMPUTE, DispatchCompute) \
 X(DRAWELEMENTSINDIRECT, DrawElementsIndirect) X(MULTIDRAWELEMENTSINDIRECT, MultiDrawElementsIndirect) \
 X(GENQUERIES, GenQueries) \
 X(QUERYCOUNTER, QueryCounter) X(GETQUERYOBJECTUI64V, GetQueryObjectui64v) X(DELETEQUERIES, DeleteQueries) \
 X(DEBUGMESSAGECALLBACK, DebugMessageCallback) X(FENCESYNC, FenceSync) \
 X(CLIENTWAITSYNC, ClientWaitSync) X(DELETESYNC, DeleteSync)

struct Device {
    HWND window{};
    HDC dc{};
    HGLRC context{};
    int errors = 0;
#define DECL(type, func) PFNGL##type##PROC func = nullptr;
    API_LIST(DECL)
#undef DECL

    static void APIENTRY debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg,
                               const void* count) {
        if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR ||
            severity == GL_DEBUG_SEVERITY_HIGH) {
            ++*static_cast<int*>(const_cast<void*>(count));
            std::cerr << msg << '\n';
        }
    }

    Device() {
        // Hidden window only. No swap, message loop, viewer, network or login.
        window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
        require(window != nullptr, "CreateWindowExW");
        dc = GetDC(window);
        PIXELFORMATDESCRIPTOR p{};
        p.nSize = sizeof p;
        p.nVersion = 1;
        p.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
        p.iPixelType = PFD_TYPE_RGBA;
        p.cColorBits = 32;
        const int fmt = ChoosePixelFormat(dc, &p);
        require(fmt && SetPixelFormat(dc, fmt, &p), "pixel format");
        HGLRC bootstrap = wglCreateContext(dc);
        require(bootstrap && wglMakeCurrent(dc, bootstrap), "WGL bootstrap");
        auto create = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(wglGetProcAddress("wglCreateContextAttribsARB"));
        require(create != nullptr, "WGL_ARB_create_context");
        const int attr[] = {WGL_CONTEXT_MAJOR_VERSION_ARB,4,WGL_CONTEXT_MINOR_VERSION_ARB,6,
            WGL_CONTEXT_PROFILE_MASK_ARB,WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            WGL_CONTEXT_FLAGS_ARB,WGL_CONTEXT_DEBUG_BIT_ARB,0};
        context = create(dc, nullptr, attr);
        wglMakeCurrent(nullptr,nullptr);
        wglDeleteContext(bootstrap);
        require(context && wglMakeCurrent(dc,context), "4.6 core debug context");
        GLint major=0, minor=0, profile=0;
        glGetIntegerv(GL_MAJOR_VERSION,&major);
        glGetIntegerv(GL_MINOR_VERSION,&minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&profile);
        require(10*major+minor >= 46 && (profile & GL_CONTEXT_CORE_PROFILE_BIT), "wrong GL context");
#define LOAD(type, func) func = reinterpret_cast<PFNGL##type##PROC>(wglGetProcAddress("gl" #func)); require(func != nullptr,"gl" #func);
        API_LIST(LOAD)
#undef LOAD
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        DebugMessageCallback(debug, &errors);
        std::cout << glGetString(GL_RENDERER) << '\n' << glGetString(GL_VERSION) << '\n';
    }
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device() {
        wglMakeCurrent(nullptr,nullptr);
        wglDeleteContext(context);
        ReleaseDC(window,dc);
        DestroyWindow(window);
    }
    GLuint link(std::initializer_list<std::pair<GLenum,const char*>> shaders, const char* position = nullptr) {
        GLuint prog = CreateProgram();
        if (position) BindAttribLocation(prog,0,position);
        GLint ok = 0;
        char log[8192]{};
        for (auto [stage, name] : shaders) {
            std::ifstream in(name);
            require(bool(in), name);
            std::ostringstream text;
            text << in.rdbuf();
            const auto code = text.str();
            const char* source = code.c_str();
            auto shader = CreateShader(stage);
            ShaderSource(shader, 1, &source, nullptr);
            CompileShader(shader);
            GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                GetShaderInfoLog(shader,sizeof log,nullptr,log);
                throw std::runtime_error(std::string(name)+" "+log);
            }
            AttachShader(prog,shader);
            DeleteShader(shader);
        }
        LinkProgram(prog);
        GetProgramiv(prog,GL_LINK_STATUS,&ok);
        if (!ok) {
            GetProgramInfoLog(prog,sizeof log,nullptr,log);
            throw std::runtime_error(log);
        }
        return prog;
    }
    void wait() {
        auto fence = FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        require(fence != nullptr, "fence creation");
        const auto status = ClientWaitSync(fence,GL_SYNC_FLUSH_COMMANDS_BIT,10'000'000'000ULL);
        DeleteSync(fence);
        require(status == GL_ALREADY_SIGNALED || status == GL_CONDITION_SATISFIED,"fence timeout/failure");
    }
};
#undef API_LIST
