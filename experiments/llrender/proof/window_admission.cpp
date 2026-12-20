// SPDX-License-Identifier: GPL-3.0-or-later
// Host the viewer admission branches in a small WGL fixture. The temporary
// includes come from this checkout via window_admission.py.
#ifdef NDEBUG
#error Window admission checks require assertions
#endif
#define LL_WINDOWS 1
#include "../gl46/context_win32.h"
#include "../../../indra/llwindow/llwindowgl46.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>

namespace render_extract::m5
{
thread_local bool enabled{};
#include "selector.inc"
}

#define LL_INFOS(...) std::cout
#define LL_WARNS(...) std::cout
#define LL_ENDL '\n'
#define llclamp std::clamp
using S32=int;
using U32=std::uint32_t;
S32 llfloor(float v) { return static_cast<S32>(std::floor(v)); }
std::string llformat(const char*,int major,int minor) { return std::to_string(major)+"."+std::to_string(minor); }
struct Dir
{
    std::string file;
    std::string getExecutableFilename() const { return file; }
};
struct LLAppViewer
{
    static LLAppViewer* instance() { static LLAppViewer app; return &app; }
    [[noreturn]] void fastQuit(int code) { throw code; }
};
U32 flags(const std::string& file,float max_gl_version,bool gHeadlessClient=false)
{
    Dir dir{file};
    Dir* gDirUtilp=&dir;
    #include "preflight.inc"
}
struct LLRender { inline static bool sGLCoreProfile=true; };
bool gDebugGL=true;
struct Callback { int translateString(const char*) { return 0; } };
namespace LLError
{
struct LLUserWarningMsg { static void show(int,int) { throw std::runtime_error("unexpected OS dialog"); } };
}

// Return the same ordered list even when the caller requests a minimum
// of zero sample buffers. Exercise the viewer's filter and AMD swap order.
struct Formats
{
    struct Candidate { GLint buffers,swap; };
    std::vector<Candidate> candidates;
    HDC mhDC{};
    U32 pixel_format{},mFSAASamples{},samplesChecked{},swapsChecked{};
    GLint requestedBuffers=-1;
    bool closed{};

    void close() { closed=true; }
    void show_window_creation_error(const char* msg) { throw std::runtime_error(msg); }
    BOOL wglChoosePixelFormatARB(HDC,const int* a,const FLOAT*,UINT capacity,int* ids,UINT* count)
    {
        for (;*a;a+=2)
            if (a[0]==WGL_SAMPLE_BUFFERS_ARB) requestedBuffers=a[1];
        assert(candidates.size()<=capacity);
        *count=static_cast<UINT>(candidates.size());
        for (UINT i=0;i<*count;++i) ids[i]=static_cast<int>(i)+1;
        return TRUE;
    }
    BOOL wglGetPixelFormatAttribivARB(HDC,int id,int,UINT n,const int* query,int* value)
    {
        assert(n==1);
        const auto candidate=candidates.at(id-1);
        if (*query==WGL_SAMPLE_BUFFERS_ARB)
        {
            ++samplesChecked;
            if (candidate.buffers<0) return FALSE;
            *value=candidate.buffers;
            return TRUE;
        }
        assert(*query==WGL_SWAP_METHOD_ARB);
        ++swapsChecked;
        *value=candidate.swap;
        return TRUE;
    }
    bool select(bool require_core)
    {
        #ifdef _MSC_VER
        #pragma warning(push)
        #pragma warning(disable: 4456) // Existing depth retries each declare a local result.
        #endif
        #include "pixel.inc"
        #ifdef _MSC_VER
        #pragma warning(pop)
        #endif
        return true;
    }
};

void checkFormats()
{
    const auto preferred=WGL_SWAP_UNDEFINED_ARB, other=WGL_SWAP_EXCHANGE_ARB;
    Formats mixed{{{1,preferred},{-1,preferred},{0,other},{0,preferred},{0,preferred}}};
    auto ordinary=mixed;
    assert(mixed.select(true) && mixed.requestedBuffers==0 && !mixed.closed);
    assert(mixed.pixel_format==4 && mixed.samplesChecked==5 && mixed.swapsChecked==2);
    assert(ordinary.select(false) && ordinary.requestedBuffers==-1 && !ordinary.closed);
    assert(ordinary.pixel_format==1 && !ordinary.samplesChecked && ordinary.swapsChecked==1);
    Formats fallback{{{1,preferred},{0,other},{0,other}}};
    assert(fallback.select(true) && fallback.pixel_format==2 && fallback.swapsChecked==2);
    Formats multi{{{1,preferred},{1,other}}};
    assert(!multi.select(true) && multi.closed && !multi.pixel_format && !multi.swapsChecked);
    Formats unknown{{{-1,preferred}}};
    assert(!unknown.select(true) && unknown.closed && !unknown.pixel_format && !unknown.swapsChecked);
}

enum class Mode { normal, missing, stale, refuse, failBind, compatibility };
Mode mode{};
unsigned attempts{},legacy{};
HGLRC requestedParent{};
int requestedMajor{},requestedMinor{},requestedProfile{};
PFNWGLCREATECONTEXTATTRIBSARBPROC driverCreate{};
PFNWGLCHOOSEPIXELFORMATARBPROC choose{};
HGLRC WINAPI create(HDC dc,HGLRC parent,const int* a)
{
    ++attempts;
    requestedParent=parent;
    assert(a[0]==WGL_CONTEXT_MAJOR_VERSION_ARB && a[2]==WGL_CONTEXT_MINOR_VERSION_ARB &&
           a[4]==WGL_CONTEXT_PROFILE_MASK_ARB && a[6]==WGL_CONTEXT_FLAGS_ARB && a[8]==0);
    requestedMajor=a[1];
    requestedMinor=a[3];
    requestedProfile=a[5];
    if (mode==Mode::refuse) return nullptr;
    if (mode==Mode::compatibility)
    {
        int substituted[9]{};
        std::copy_n(a,9,substituted);
        substituted[5]=WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB;
        return driverCreate(dc,parent,substituted);
    }
    return driverCreate(dc,parent,a);
}
PFNWGLCREATECONTEXTATTRIBSARBPROC wglCreateContextAttribsARB=create;
PROC lookup(const char* name)
{
    assert(std::strcmp(name,"wglCreateContextAttribsARB")==0);
    if (mode==Mode::missing) return nullptr;
    if (mode==Mode::stale) return reinterpret_cast<PROC>(driverCreate);
    return reinterpret_cast<PROC>(create);
}
HGLRC legacyCreate(HDC dc) { ++legacy; return wglCreateContext(dc); }
BOOL activate(HDC dc,HGLRC context) { return mode!=Mode::failBind && wglMakeCurrent(dc,context); }

struct LLWindowWin32
{
    U32 mFlags;
    float mMaxGLVersion;
    Callback callbacks;
    Callback* mCallbacks=&callbacks;
    int mContextMajor{},mContextMinor{};
    HWND mWindowHandle{};
    HDC mhDC{};
    HGLRC mhRC{};
    HGLRC prior=wglGetCurrentContext();
    HDC priorDC=wglGetCurrentDC();

    explicit LLWindowWin32(U32 f,float cap=4.6f,bool doubleBuffer=true,int samples=0)
        : mFlags(f),mMaxGLVersion(cap)
    {
        attempts=legacy=0;
        mWindowHandle=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,17,13,nullptr,nullptr,nullptr,nullptr);
        assert(mWindowHandle && (mhDC=GetDC(mWindowHandle))!=nullptr);
        const int request[]={WGL_DRAW_TO_WINDOW_ARB,TRUE,WGL_SUPPORT_OPENGL_ARB,TRUE,
            WGL_PIXEL_TYPE_ARB,WGL_TYPE_RGBA_ARB,WGL_COLOR_BITS_ARB,24,WGL_ALPHA_BITS_ARB,8,
            WGL_DOUBLE_BUFFER_ARB,doubleBuffer,WGL_SAMPLE_BUFFERS_ARB,samples>0,WGL_SAMPLES_ARB,samples,0};
        int format{};
        UINT count{};
        assert(choose(mhDC,request,nullptr,1,&format,&count) && count);
        PIXELFORMATDESCRIPTOR descriptor{};
        assert(DescribePixelFormat(mhDC,format,sizeof descriptor,&descriptor) &&
               SetPixelFormat(mhDC,format,&descriptor));
    }
    ~LLWindowWin32() { close(); }
    void close()
    {
        if (wglGetCurrentContext()!=prior) assert(wglMakeCurrent(priorDC,prior));
        if (mhRC) assert(wglDeleteContext(mhRC));
        if (mhDC) assert(ReleaseDC(mWindowHandle,mhDC));
        if (mWindowHandle) assert(DestroyWindow(mWindowHandle));
        mhRC=nullptr;
        mhDC=nullptr;
        mWindowHandle=nullptr;
    }
    void* createSharedContext();
    bool start()
    {
        #define wglGetProcAddress lookup
        #include "bootstrap.inc"
        #undef wglGetProcAddress
        #define wglMakeCurrent activate
        #include "admit.inc"
        #undef wglMakeCurrent
        return true;
    }
};
#define wglCreateContext legacyCreate
#include "create.inc"
#undef wglCreateContext

void checkWorker(LLWindowWin32& main)
{
    GLuint object{};
    glGenTextures(1,&object);
    glBindTexture(GL_TEXTURE_2D,object);
    glFinish();
    const auto worker=static_cast<HGLRC>(main.createSharedContext());
    assert(worker && requestedParent==main.mhRC && attempts==2);
    assert(requestedMajor==4 && requestedMinor==6 && requestedProfile==WGL_CONTEXT_CORE_PROFILE_BIT_ARB);
    std::thread upload([&]{
        assert(wglMakeCurrent(main.mhDC,worker));
        assert(glIsTexture(object) && glGetError()==GL_NO_ERROR);
        assert(!llwindow::WindowProfile::inspect(main.mhRC,main.mhDC).admitsGL46());
        assert(wglMakeCurrent(nullptr,nullptr));
    });
    upload.join();
    assert(wglDeleteContext(worker));
    glDeleteTextures(1,&object);
    mode=Mode::refuse;
    assert(!main.createSharedContext() && attempts==3 && !legacy);
    assert(wglGetCurrentContext()==main.mhRC && main.mWindowHandle);
    mode=Mode::normal;
}

int main()
{
    checkFormats();
    using llwindow::requireGL46Core;
    using llwindow::WindowProfile;
    const std::string m5="vulkanstorm-m5-lod.exe";
    assert(flags(m5,4.6f)==requireGL46Core);
    assert(flags("vulkanstorm-bin.exe",4.5f)==0 && flags("vulkanstorm-resident.exe",4.6f)==0);
    assert(flags("vulkanstorm-bin.exe",4.5f,true)==0);
    for (bool headless:{false,true})
    {
        try { flags(m5,headless ? 4.6f : 4.5f,headless); assert(false); }
        catch (int status) { assert(status==1); }
    }
    for (const auto& profile:{WindowProfile{},WindowProfile{4,5,1,1,0},WindowProfile{3,16,1,1,0},
                             WindowProfile{4,6,3,1,0},WindowProfile{4,6,1,1,1},WindowProfile{4,6,1,0,0}})
        assert(!profile.admitsGL46());
    render::gl46::Context gl;
    driverCreate=reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(wglGetProcAddress("wglCreateContextAttribsARB"));
    choose=reinterpret_cast<PFNWGLCHOOSEPIXELFORMATARBPROC>(wglGetProcAddress("wglChoosePixelFormatARB"));
    assert(driverCreate && choose);
    std::cout<<"WGL "<<glGetString(GL_RENDERER)<<" "<<glGetString(GL_VERSION)<<'\n';
    const auto original=wglGetCurrentContext();
    for (auto fault:{Mode::missing,Mode::stale,Mode::refuse,Mode::failBind,Mode::compatibility})
    {
        mode=fault;
        LLWindowWin32 window(requireGL46Core);
        assert(!window.start() && !window.mWindowHandle && !window.mhRC && !legacy);
        assert(attempts==unsigned(fault!=Mode::missing && fault!=Mode::stale));
        assert(wglGetCurrentContext()==original);
    }
    mode=Mode::normal;
    {
        LLWindowWin32 low(requireGL46Core,4.5f);
        assert(!low.start() && !attempts && !legacy);
        LLWindowWin32 single(requireGL46Core,4.6f,false);
        assert(!single.start() && attempts==1 && !legacy);
        LLWindowWin32 multisample(requireGL46Core,4.6f,true,4);
        assert(!multisample.start() && attempts==1 && !legacy);
    }
    {
        LLWindowWin32 ordinary(0,4.5f);
        assert(ordinary.start() && attempts==1 && requestedMinor==5 && !legacy);
    }
    {
        mode=Mode::refuse;
        LLWindowWin32 ladder(0);
        assert(ladder.start() && attempts==11 && legacy==1 && !ladder.mContextMajor);
        mode=Mode::normal;
    }
    for (int epoch=0;epoch<2;++epoch)
    {
        LLWindowWin32 window(requireGL46Core);
        assert(window.start() && attempts==1 && !legacy && !requestedParent);
        assert(window.mContextMajor==4 && window.mContextMinor==6 && requestedProfile==WGL_CONTEXT_CORE_PROFILE_BIT_ARB);
        assert(!WindowProfile::inspect(original,window.mhDC).admitsGL46());
        assert(!WindowProfile::inspect(window.mhRC,window.priorDC).admitsGL46());
        assert(WindowProfile::inspect(window.mhRC,window.mhDC).admitsGL46());
        GLuint offscreen{};
        gl.CreateFramebuffers(1,&offscreen);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,offscreen);
        assert(!WindowProfile::inspect(window.mhRC,window.mhDC).admitsGL46());
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        gl.DeleteFramebuffers(1,&offscreen);
        checkWorker(window);
        assert(WindowProfile::inspect(window.mhRC,window.mhDC).admitsGL46());
        assert(glGetError()==GL_NO_ERROR);
    }
    assert(wglGetCurrentContext()==original && gl.errors==0);
    std::cout<<"PASS M5 WGL admission, rejection, ordinary fallback, worker sharing and recreation\n";
}
