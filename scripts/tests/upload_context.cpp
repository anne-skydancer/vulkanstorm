// SPDX-License-Identifier: GPL-3.0-or-later
// upload_context.py supplies the checked-out platform and worker implementations.
#ifdef NDEBUG
#error Upload context checks require assertions
#endif
#define LL_WINDOWS 1
#include "context.inc"
namespace LLRender { bool sGLCoreProfile = true; }
#include <array>
#include <cassert>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>

namespace
{
using S32=int;
enum class Fault { none, noContext, launch, bind, wrongDrawable, compatibility, init, initThrow, restore, displayLost };
struct Events
{
    unsigned creates{},activations{},initializations{},profiles{},shutdowns{},deletes{},tasks{},restores{};
} events;
Fault fault{};
unsigned width{};
bool native{};
const auto display=std::this_thread::get_id();
bool onDisplay() { return display==std::this_thread::get_id(); }
struct Fatal { template<class T> Fatal& operator<<(const T&) { return *this; } };
struct Sink
{
    template<class T> Sink& operator<<(const T&) { return *this; }
};
}
#define llassert assert
#define LL_INFOS(...) Sink{}
#define LL_DEBUGS(...) Sink{}
#define LL_WARNS(...) Sink{}
#define LL_ERRS(...) throw Fatal{}
#define LL_ENDL '\n'
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE
#define LL_PROFILER_SET_THREAD_NAME(name)
#define LL_PROFILER_GPU_CONTEXT_NS(name,size) ++events.profiles
#define stringize(name,...) name

// Keep the viewer's launch loop, join and derived class. Replace the event
// pump, settings and queue with a bounded test scenario using real threads.
namespace LL
{
struct Queue
{
    std::mutex lock;
    std::condition_variable cv;
    bool closed{};
    std::deque<std::function<void()>> work;
    bool isClosed() { std::lock_guard guard(lock); return closed; }
    void close() { std::lock_guard guard(lock); closed=true; cv.notify_all(); }
    bool post(std::function<void()> job)
    {
        std::lock_guard guard(lock);
        if (closed) return false;
        work.push_back(std::move(job));
        cv.notify_one();
        return true;
    }
    void runUntilClose()
    {
        for (;;)
        {
            std::unique_lock guard(lock);
            cv.wait(guard,[this]{ return closed || !work.empty(); });
            if (work.empty()) return;
            auto job=std::move(work.front());
            work.pop_front();
            guard.unlock();
            job();
        }
    }
};
struct ThreadPoolBase
{
    struct Threads : std::vector<std::pair<std::string,std::thread>>
    {
        template<class F> void emplace_back(const std::string& name,F func)
        {
            if (fault==Fault::launch) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
            std::vector<std::pair<std::string,std::thread>>::emplace_back(name,std::move(func));
        }
    } mThreads;
    std::unique_ptr<Queue> mQueue=std::make_unique<Queue>();
    std::string mName;
    std::size_t mThreadCount;
    inline static ThreadPoolBase* pool{};
    ThreadPoolBase(const std::string& name,std::size_t dft)
        : mName(name),mThreadCount(getConfiguredWidth(name,dft)) { assert(!pool); pool=this; }
    virtual ~ThreadPoolBase() { close(); pool=nullptr; }
    static std::size_t getConfiguredWidth(const std::string& name,std::size_t dft)
    {
        assert(name=="LLImageGL" && dft==1);
        return width;
    }
    std::size_t getWidth() const { return mThreads.size(); }
    Queue& getQueue() { return *mQueue; }
    void start();
    void close();
    void run(const std::string&) { run(); }
    virtual void run() { mQueue->runUntilClose(); }
};
using ThreadPool=ThreadPoolBase;
}
#include "start.inc"
#include "join.inc"
#include "singleton.inc"
struct LLWindow
{
    virtual ~LLWindow()=default;
    virtual void* createSharedContext()=0;
    virtual void makeContextCurrent(void*)=0;
    virtual void destroySharedContext(void*)=0;
};
#include "thread.inc"
bool LLImageGLThread::sEnabledTextures=false;
bool LLImageGLThread::sEnabledMedia=false;

struct LLWindowWin32 : LLWindow
{
    HGLRC mhRC=wglGetCurrentContext();
    HDC mhDC=wglGetCurrentDC();
    GLint mContextMajor = 4, mContextMinor = 6;
    void* createSharedContext() override
    {
        assert(onDisplay() && wglGetCurrentContext()==mhRC);
        ++events.creates;
        if (fault==Fault::noContext) return nullptr;
        auto create=reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(wglGetProcAddress("wglCreateContextAttribsARB"));
        const int profile=fault==Fault::compatibility ? WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB : WGL_CONTEXT_CORE_PROFILE_BIT_ARB;
        const int attr[]={WGL_CONTEXT_MAJOR_VERSION_ARB,4,WGL_CONTEXT_MINOR_VERSION_ARB,6,
                          WGL_CONTEXT_PROFILE_MASK_ARB,profile,0};
        auto context=create(mhDC,mhRC,attr);
        assert(context && context!=mhRC);
        return context;
    }
    void makeContextCurrent(void*) override;
    void destroySharedContext(void*) override;
};
BOOL makeCurrent(HDC dc,HGLRC rc)
{
    assert(!onDisplay());
    if (rc)
    {
        ++events.activations;
        if (fault==Fault::bind) return FALSE;
    }
    return wglMakeCurrent(dc,rc);
}
HDC getDC() { return fault==Fault::wrongDrawable ? nullptr : wglGetCurrentDC(); }
BOOL releaseContext(HGLRC rc)
{
    assert(wglGetCurrentContext()!=rc && onDisplay()==(fault==Fault::launch));
    ++events.deletes;
    const BOOL deleted=wglDeleteContext(rc);
    assert(deleted);
    return deleted;
}
#define wglMakeCurrent makeCurrent
#define wglGetCurrentDC getDC
#define wglDeleteContext releaseContext
#include "windows.inc"
#undef wglDeleteContext
#undef wglGetCurrentDC
#undef wglMakeCurrent

// Script SDL's implicit context switch, including a failed restoration.
using SDL_GLContext=void*;
int mainToken{},sharedToken{},windowToken{};
thread_local SDL_GLContext active{};
SDL_GLContext SDL_GL_GetCurrentContext() { return active; }
void* SDL_GL_GetCurrentWindow()
{
    if (!onDisplay() && fault==Fault::wrongDrawable) return nullptr;
    return active ? &windowToken : nullptr;
}
SDL_GLContext SDL_GL_CreateContext(void*)
{
    assert(onDisplay() && active==&mainToken);
    ++events.creates;
    if (fault==Fault::noContext) return nullptr;
    return active=&sharedToken;
}
int SDL_GL_MakeCurrent(void*,SDL_GLContext context)
{
    if (context==&mainToken)
    {
        assert(onDisplay());
        ++events.restores;
        if ((fault==Fault::restore && events.restores==1) || fault==Fault::displayLost) return -1;
    }
    if (context==&sharedToken)
    {
        assert(!onDisplay());
        ++events.activations;
        if (fault==Fault::bind) return -1;
    }
    active=context;
    return 0;
}
void SDL_GL_DeleteContext(SDL_GLContext context)
{
    assert(context==&sharedToken);
    if (active==context)
    {
        assert(onDisplay() && (fault==Fault::restore || fault==Fault::displayLost));
        active=nullptr;
    }
    ++events.deletes;
}
struct LLCoordScreen { int mX{}; };
struct LLWindowSDL : LLWindow
{
    void* mWindow=&windowToken;
    SDL_GLContext mContext=&mainToken;
    bool mCanShare = true;
    bool getSize(LLCoordScreen*) { return false; }
    void setSize(LLCoordScreen) {}
    void* createSharedContext() override;
    void makeContextCurrent(void*) override;
    void destroySharedContext(void*) override;
};
#include "sdl.inc"
struct
{
    bool init(bool vertices)
    {
        assert(!vertices && !onDisplay());
        assert(!LLImageGLThread::sEnabledTextures && !LLImageGLThread::sEnabledMedia);
        assert(native ? wglGetCurrentContext()!=nullptr : active==&sharedToken);
        ++events.initializations;
        if (fault==Fault::initThrow) throw std::runtime_error("injected renderer error");
        return fault!=Fault::init;
    }
    void shutdown()
    {
        assert(native ? wglGetCurrentContext()!=nullptr : active==&sharedToken);
        ++events.shutdowns;
    }
} gGL;
struct { float mGLVersion=4.6f; } gGLManager;
PFNGLGENBUFFERSPROC glGenBuffers{};
PFNGLDELETEBUFFERSPROC glDeleteBuffers{};
struct LLImageGL
{
    inline static unsigned sScratchPBO{},sScratchPBOSize{};
    inline static bool sSkipAnalyzeAlpha{};
    inline static unsigned* sManualScratch{};
    static void initClass(LLWindow*,S32,bool,bool,bool);
    static void cleanupClass();
};
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4100) // Existing viewer signature has an unused category count.
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include "init.inc"
#ifdef _MSC_VER
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif
static void releaseTextureDeletes() {}
#include "cleanup.inc"
#include "worker.inc"

void exercise(LLWindow& window,Fault failure,unsigned workers=1,unsigned routes=3,bool autoClose=false)
{
    using Worker=LLImageGLThread;
    events={};
    width=workers;
    fault=failure;
    const bool requested=routes && gGLManager.mGLVersion>3.95f;
    const bool created=requested && width==1 && failure!=Fault::noContext;
    const bool launched=created && failure!=Fault::launch && failure!=Fault::restore;
    const bool initialized=launched && fault!=Fault::bind && fault!=Fault::wrongDrawable && fault!=Fault::compatibility;
    const bool ready=initialized && fault==Fault::none;
    const auto primary=wglGetCurrentContext();
    const std::array<unsigned char,4> data{{11,23,47,251}};
    GLuint object{};
    if (native)
    {
        glGenTextures(1,&object);
        glBindTexture(GL_TEXTURE_2D,object);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        glBindTexture(GL_TEXTURE_2D,0);
        glFinish();
    }
    LLImageGL::initClass(&window,1,false,(routes&1)!=0,(routes&2)!=0);
    auto* worker=LLSimpleton<Worker>::getInstance();
    assert(bool(worker)==requested && (!worker || worker->hasContext()==ready));
    assert(Worker::sEnabledTextures==bool(ready && (routes&1)));
    assert(Worker::sEnabledMedia==bool(ready && (routes&2)));
    assert(wglGetCurrentContext()==primary && (native || active==&mainToken));
    auto job=[&]{
        assert(onDisplay()!=ready);
        if (native)
        {
            assert((wglGetCurrentContext()==primary)==onDisplay() && glIsTexture(object));
            glBindTexture(GL_TEXTURE_2D,object);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
            glFinish();
            assert(glGetError()==GL_NO_ERROR);
        }
        else assert(active==(ready ? &sharedToken : &mainToken));
        ++events.tasks;
    };
    if (worker) assert(worker->post(job)==ready);
    if (!ready) job();
    if (worker && autoClose)
    {
        LL::ThreadPoolBase::pool->close();
        assert(!worker->post(job));
    }
    LLImageGL::cleanupClass();
    assert(!Worker::sEnabledTextures && !Worker::sEnabledMedia && !LL::ThreadPoolBase::pool);
    assert(events.creates==unsigned(requested && width==1) && events.activations==unsigned(launched));
    assert(events.initializations==unsigned(initialized) && events.shutdowns==unsigned(initialized));
    assert(events.profiles==unsigned(ready) && events.deletes==unsigned(created) && events.tasks==1);
    assert(wglGetCurrentContext()==primary && (native || active==&mainToken));
    if (native)
    {
        std::array<unsigned char,4> read{};
        glBindTexture(GL_TEXTURE_2D,object);
        glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,read.data());
        assert(read==data);
        glDeleteTextures(1,&object);
    }
    assert(glGetError()==GL_NO_ERROR);
}

int main()
{
    render::gl46::Context gl;
    glGenBuffers=reinterpret_cast<PFNGLGENBUFFERSPROC>(wglGetProcAddress("glGenBuffers"));
    glDeleteBuffers=gl.DeleteBuffers;
    LLWindowWin32 windows;
    LLWindowSDL sdl;
    active=&mainToken;
    for (bool real:{true,false})
    {
        native=real;
        LLWindow& window=real ? static_cast<LLWindow&>(windows) : static_cast<LLWindow&>(sdl);
        for (auto f:{Fault::none,Fault::noContext,Fault::launch,Fault::bind,Fault::wrongDrawable,Fault::init,Fault::initThrow})
            exercise(window,f);
        exercise(window,real ? Fault::compatibility : Fault::restore);
        exercise(window,Fault::none,0);
        exercise(window,Fault::none,2);
        gGLManager.mGLVersion=3.9f;
        exercise(window,Fault::none);
        gGLManager.mGLVersion=4.6f;
        for (unsigned routes=0;routes<=3;++routes) exercise(window,Fault::none,1,routes,true);
    }
    events={};
    sdl.mCanShare=false;
    assert(!sdl.createSharedContext() && !events.creates && active==&mainToken);
    sdl.mCanShare=true;
    fault=Fault::displayLost;
    try { sdl.createSharedContext(); assert(false); }
    catch (const Fatal&) { assert(events.deletes==1 && events.restores==2); }
    assert(!gl.errors && glGetError()==GL_NO_ERROR);
    std::cout<<"PASS 15 native WGL and 15 scripted SDL2 upload routes, plus lost display rejection\n";
}
