// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "m5_display.h"
#include "llwindow.h"
#if LL_WINDOWS
#include "../llappviewer.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llrendertarget.h"
#include "llwindowframebuffer.h"
#include "m5_world.h"
#include "m5_alpha.h"
#include "../../../experiments/llrender/gl46/window_surface.h"
#include "../../../experiments/llrender/gl46/geometry_check.h"
#endif

namespace render_extract::m5
{
#if LL_WINDOWS
namespace
{
struct BorrowedWindow final : render::gl46::Api
{
    const HGLRC context=wglGetCurrentContext();
    const HDC dc=wglGetCurrentDC();

    static PROC lookup(const char* name)
    {
        PROC proc=wglGetProcAddress(name);
        const auto value=reinterpret_cast<std::intptr_t>(proc);
        return (value>=-1 && value<=3) ? nullptr : proc;
    }

    bool current() const noexcept
    {
        return context && dc && wglGetCurrentContext()==context && wglGetCurrentDC()==dc;
    }

    BorrowedWindow()
    {
        if (!current() || !WindowFromDC(dc)) throw std::runtime_error("missing viewer window context");
        GLint major{}, minor{}, mask{}, buffers{}, samples{};
        glGetIntegerv(GL_MAJOR_VERSION,&major);
        glGetIntegerv(GL_MINOR_VERSION,&minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&mask);
        glGetIntegerv(GL_DOUBLEBUFFER,&buffers);
        glGetIntegerv(GL_SAMPLE_BUFFERS,&samples);
        if (major*10+minor<46 || !(mask & GL_CONTEXT_CORE_PROFILE_BIT) || !buffers || samples)
            throw std::runtime_error("requires GL 4.6 core, double buffered, single sample window");
        load(lookup);
    }
};

struct Display
{
    BorrowedWindow window;
    render::gl46::Device device{window,1024ull*1024*1024,256*1024,true};
    render::gl46::WindowSurface surface{device,
        reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(window.lookup("glBlitNamedFramebuffer")),BorrowedWindow::lookup};
    render::gl46::GeometryCheck geometry{device, BorrowedWindow::lookup};
    std::uint64_t id{}, swaps{}, changes{}, worlds{}, missing{}, withAlpha{};
    std::uint64_t ranges{}, covered{};
    int width{}, height{};
    std::shared_ptr<const WorldFrame> scene;
};

thread_local bool enabled=false;
thread_local std::unique_ptr<Display> owner;

void fail(const std::exception& error)
{
    LL_WARNS("Window") << "M5 device failure " << error.what() << LL_ENDL;
    LLAppViewer::instance()->fastQuit(1);
}

void checkBoundary()
{
    if (LLRenderTarget::getCurrentBoundTarget() || LLRenderTarget::sCurFBO!=llrender::windowFramebuffer)
        throw std::logic_error("active nested target on display boundary");
}
}

void select(const std::string& executable) noexcept { enabled=executable=="vulkanstorm-m5.exe"; }
bool selected() noexcept { return enabled; }
bool active() noexcept { return bool(owner); }
std::uint64_t display() noexcept { return owner ? owner->id : 0; }
bool needsGeometry() noexcept { return owner && (!owner->ranges || owner->worlds%300==0); }

void open()
{
    if (!selected()) return;
    try
    {
        if (owner || !on_main_thread()) throw std::logic_error("duplicate or foreign window owner");
        checkBoundary();
        owner=std::make_unique<Display>();
        LL_INFOS("Window") << "M5 device ready epoch=" << owner->device.identity()
            << " GL=" << glGetString(GL_VERSION) << " core, window context" << LL_ENDL;
    }
    catch (const std::exception& error) { fail(error); }
}

bool begin(int width, int height)
{
    if (!selected()) return true;
    try
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 acquire");
        if (!owner) throw std::logic_error("no window owner");
        checkBoundary();
        auto& d=*owner;
        cancelWorld();
        d.scene.reset();
        ++d.id;
        if (width<=0 || height<=0) return false;
        const auto name=d.surface.acquire(width,height);
        LLRenderTarget::sCurFBO=llrender::windowFramebuffer=name;
        if (d.width!=width || d.height!=height)
        {
            d.width=width;
            d.height=height;
            ++d.changes;
            LL_INFOS("Window") << "M5 surface " << width << "x" << height
                << " generation=" << d.changes << LL_ENDL;
        }
        return true;
    }
    catch (const std::exception& error) { fail(error); return false; }
}

void submitWorld()
{
    if (!owner) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 publish world");
    auto& d=*owner;
    d.scene=endWorld();
    if (!d.scene || !d.scene->inputs || d.scene->display!=d.id)
    {
        d.scene.reset();
        if (++d.missing==1) LL_WARNS("Window") << "M5 world packet unavailable" << LL_ENDL;
        return;
    }
    ++d.worlds;
    const auto* alpha=m5_alpha::latest();
    if (alpha && alpha->view.display==d.id) ++d.withAlpha;
    if (d.worlds==1 || d.worlds%300==0)
    {
        const auto& s=d.scene->stats;
        LL_INFOS("Window") << "M5 world display=" << d.id << " draws=" << s.draws << " indices=" << s.indices
            << " masked=" << s.masked << " pbr=" << s.pbr << " rigged=" << s.rigged
            << " attachments=" << s.attachments << " poses=" << s.poses << " pending=" << s.pending
            << " lights=" << s.lights << " projectors=" << s.projectors << " faces=" << s.faces
            << " batches=" << s.batches << " packets=" << s.packets << " rejected=" << s.rejected
            << " alpha_commands=" << (alpha ? alpha->stats.commands : 0) << LL_ENDL;
    }
}

void present(LLWindow& window)
{
    if (selected())
    {
        try
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 present");
            LL_PROFILE_GPU_ZONE("M5 present");
            if (!owner) throw std::logic_error("no window owner");
            checkBoundary();
            gGL.flush();
            if (auto result=owner->geometry.collect())
            {
                owner->covered+=result->samples>0;
                LL_INFOS("Window") << "M5 raster display=" << result->display << " indices=" << result->indices
                    << " samples=" << result->samples << LL_ENDL;
            }
            if (owner->scene && owner->scene->inputs->canary.draw!=render::live::none)
            {
                LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 indexed geometry");
                if (owner->geometry.submit(*owner->scene->inputs)) ++owner->ranges;
            }
            const auto receipt=owner->surface.present();
            if (++owner->swaps==1)
                LL_INFOS("Window") << "M5 presented serial=" << receipt.serial << LL_ENDL;
        }
        catch (const std::exception& error) { fail(error); return; }
    }
    // Preserve platform vsync and Tracy collection. Only the completed
    // presentation copy can reach the platform back buffer in M5.
    window.swapBuffers();
}

void close()
{
    if (!owner) return;
    try
    {
        auto& d=*owner;
        cancelWorld();
        d.scene.reset();
        m5_alpha::stop();
        checkBoundary();
        if (auto result=d.geometry.close()) d.covered+=result->samples>0;
        d.surface.close();
        LLRenderTarget::sCurFBO=llrender::windowFramebuffer=0;
        const auto last=d.device.nextReceipt().serial-1;
        if (last) d.device.wait({d.device.identity(),last});
        const auto stats=d.device.counters();
        d.device.close();
        LL_INFOS("Window") << "M5 device closed frames=" << d.swaps << " surfaces=" << d.changes
            << " retired=" << stats.retirements << " waits=" << stats.waits << " peak_bytes=" << stats.highWater
            << " worlds=" << d.worlds << " missing=" << d.missing << " alpha=" << d.withAlpha
            << " indexed=" << d.ranges << " covered=" << d.covered << LL_ENDL;
        owner.reset();
    }
    catch (const std::exception& error) { fail(error); }
}
#else
void select(const std::string&) noexcept {}
bool selected() noexcept { return false; }
bool active() noexcept { return false; }
std::uint64_t display() noexcept { return 0; }
void open() {}
bool begin(int, int) { return true; }
bool needsGeometry() noexcept { return false; }
void submitWorld() {}
void present(LLWindow& window) { window.swapBuffers(); }
void close() {}
#endif
}
