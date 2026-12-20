// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "m5_display.h"
#include "../../../experiments/llrender/core/alpha_owned.h"
#include "m5_sun_draw.h"
#include "m5_stall.h"
#include "teardown.h"
#include "llwindow.h"
#if LL_WINDOWS
#include "../llappviewer.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llimagegl.h"
#include "llmeshsupply.h"
#include "llwindowgl46.h"
#include "llrendertarget.h"
#include "llwindowframebuffer.h"
#include "m5_world.h"
#include "m5_alpha.h"
#include "../llspatialpartition.h"
#include "m5_mesh.h"
#include "m5_gbuffer.h"
#include "m5_opaque_compare.h"
#include "m5_stall_log.h"
#include "../../../experiments/llrender/gl46/window_surface.h"
#include "../../../experiments/llrender/gl46/geometry_check.h"
#include "../../../experiments/llrender/gl46/sun_check.h"
#include "../../../experiments/llrender/gl46/alpha_measure.h"
#include "../../../experiments/llrender/gl46/alpha_owned.h"
#include "../../../experiments/llrender/gl46/geometry_arena.h"
#include "record_fixture.h"
#include "sun_capture.h"
#endif

namespace render_extract::m5
{
teardown::Batch* teardown::batch() noexcept
{
    if (!currentFrame || !currentFrame->world) return nullptr;
    // Outlive the display in case a callback disconnects the viewer.
    static thread_local Batch log;
    return &log;
}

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
        if (!llwindow::WindowProfile::inspect(context,dc).admitsGL46())
            throw std::runtime_error("requires GL 4.6 core, double buffered, single sample window");
        load(lookup);
    }
};

void invalidatePage(GLuint,GLuint) noexcept;
struct Display
{
    BorrowedWindow window;
    render::gl46::Device device{window,1024ull*1024*1024,1024*1024,true};
    render::gl46::WindowSurface surface{device,
        reinterpret_cast<PFNGLBLITNAMEDFRAMEBUFFERPROC>(window.lookup("glBlitNamedFramebuffer")),BorrowedWindow::lookup};
    render::gl46::GeometryCheck geometry{device, BorrowedWindow::lookup};
    render::gl46::SunCheck sun{device, BorrowedWindow::lookup};
    SunCapture casters;
    SunCapture live;
    std::uint64_t attempts{}, issued{}, draws{}, faces{}, liveIndices{}, skipped{}, busyLive{}, incomplete{}, liveMask{};
    std::uint64_t comparisons{}, lit{}, different{}, changed{}, busy{}, cascades{};
    render::gl46::AlphaMeasure measure{device};
    render::gl46::OwnedAlpha alpha{device};
    DeferredPass opaque;
    OpaqueComparison compare;
    render::gl46::GeometryArena pages{device,invalidatePage};
    render::gl46::AlphaIndirect indirect{device};
    std::uint64_t solidGroups{},solidCommands{};
    llmesh::Supply supply;
    StallLog stalls;
    std::uint64_t measured{};
    std::uint64_t id{}, swaps{}, changes{}, worlds{}, missing{}, withAlpha{};
    std::uint64_t batches{}, ranges{}, covered{}, meshBytes{}, hits{}, shared{}, compacted{};
    int width{}, height{};
    int testFrames{};
    std::shared_ptr<const WorldFrame> scene;

    void record(const render::gl46::SunCheck::Result& sample)
    {
        ++comparisons;
        if (sample.samples)
        {
            ++lit;
            cascades|=1ull<<sample.cascade;
        }
        different+=sample.changed!=0;
        changed+=sample.changed;
        LL_INFOS("Window") << "M5 sun depth display=" << sample.display << " cascade=" << sample.cascade
            << " faces=" << sample.faces << " indices=" << sample.indices << " samples=" << sample.samples
            << " changed=" << sample.changed << " hits=" << sample.hits << " uploads=" << sample.uploads << LL_ENDL;
    }

    void record(const render::gl46::GeometryCheck::Result& sample)
    {
        ++batches;
        covered+=sample.samples>0;
        ranges+=sample.ranges;
        meshBytes+=sample.meshBytes;
        hits+=sample.hits;
        shared+=sample.shared;
        compacted+=sample.compacted;
        LL_INFOS("Window") << "M5 raster display=" << sample.display << " indices=" << sample.indices
            << " samples=" << sample.samples << " ranges=" << sample.ranges << " sources=" << sample.sources
            << " retained=" << sample.hits << " shared=" << sample.shared << " mesh_bytes=" << sample.meshBytes
            << " compacted=" << sample.compacted << LL_ENDL;
    }
};

thread_local bool enabled=false;
thread_local std::unique_ptr<Display> owner;

void invalidatePage(GLuint vertices,GLuint indices) noexcept
{
    if (llmesh::active) llmesh::discardBindings(vertices,indices);
    if (owner) owner->alpha.dropPage(vertices);
}

bool acquireVolume(llmesh::Region& volume,unsigned mask,unsigned stride,unsigned vertices,unsigned bytes) noexcept
{
    if (!owner || !owner->window.current()) return false;
    try
    {
        const bool ok=owner->pages.acquire(volume,mask,stride,vertices,bytes);
        owner->supply.residentBytes=owner->pages.stats.bytes;
        return ok;
    }
    catch (...) { return false; }
}

void releaseVolume(const llmesh::Region& volume) noexcept
{
    if (!owner) return;
    owner->alpha.forget(volume.token);
    owner->pages.retire(volume);
}

std::uint32_t supplyMesh(std::uint32_t bytes) noexcept
{
    return owner && owner->window.current() ? owner->alpha.allocate(bytes) : 0;
}

llmesh::Receipt releaseMesh(std::uint32_t name) noexcept
{
    if (!owner) return {};
    try
    {
        const auto serial=owner->alpha.detach(name);
        return serial ? llmesh::Receipt{owner->supply.epoch,serial} : llmesh::Receipt{};
    }
    catch (...)
    {
        // A foreign context cannot detach this display's VAOs. Quarantine
        // the allocation for normal expiry rather than hand it to a writer.
        return {owner->supply.epoch,UINT64_MAX};
    }
}

void reportRemovals(const teardown::Batch& log,const StallSample& frame,std::uint64_t id)
{
    constexpr const char* names[]={"dispatch","unlink","notify","water","scan","stale","mark",
        "neighbors","walk","compact","land","poll","partitions","cache","release","circuit"};
    static_assert(std::size(names)==static_cast<unsigned>(teardown::Step::count));
    for (unsigned i=0;i<log.size;++i)
    {
        const auto& e=log.events[i];
        std::ostringstream line;
        line << "M5 DisableSimulator id=" << id << " display=" << frame.display << " ordinal=" << i
             << " omitted=" << log.omitted << " removed=" << e.removed
             << " map=" << e.mapSize << " stale=" << e.stale << " residual=" << e.residual
             << " objects=" << e.objects << " dead=" << e.dead << " remaining=" << e.remaining
             << " start_ns=" << e.start-frame.start << " wall_ns=" << e.wall << " nested_ns=" << e.nested
             << " frame_ns=" << frame.wall()
             << " network_ns=" << frame.elapsed[static_cast<unsigned>(Phase::network)];
        for (unsigned j=0;j<e.ns.size();++j) line << ' ' << names[j] << "_ns=" << e.ns[j];
        LL_INFOS("Window") << line.str() << LL_ENDL;
    }
}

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

// Invoked only by the explicit signed-out fixture. Exercise the real
// GL upload, including a same-name update and a partial invalidation.
void checkAlphaPublication()
{
    std::array<U8,64> bytes{};
    LLPointer<LLImageRaw> raw=new LLImageRaw(static_cast<const U8*>(bytes.data()),4,4,4);
    LLPointer<LLImageGL> image=new LLImageGL(raw.get(),false,false);
    const auto name=image->getTexName();
    const bool empty=name && image->hasKnownAlphaCoverage() && image->isFullyTransparent();
    bytes.back()=1;
    const bool partial=image->createGLTexture(0,bytes.data()) && image->getTexName()==name &&
        image->hasKnownAlphaCoverage() && !image->isFullyTransparent();
    const bool restored=image->createGLTexture(0,raw.get()) && image->isFullyTransparent();
    const bool invalidated=image->setSubImage(bytes.data(),4,4,2,2,2,2,true) &&
        !image->hasKnownAlphaCoverage() && !image->isFullyTransparent();
    LL_INFOS("Window") << "M5 texture alpha empty=" << int(empty) << " partial=" << int(partial)
        << " restored=" << int(restored) << " invalidated=" << int(invalidated) << LL_ENDL;
}
}

void select(const std::string& executable) noexcept { enabled=executable=="vulkanstorm-m5-lod.exe"; }
bool selected() noexcept { return enabled; }
bool active() noexcept { return bool(owner); }
std::uint64_t display() noexcept { return owner ? owner->id : 0; }
GBuffer::GBuffer(LLRenderTarget& target,bool main) noexcept
{
    if (!owner || !main || owner->opaque.target || !owner->window.current()) return;
    entered=owner->opaque.enter(target,owner->id);
    if (entered) owner->compare.begin(owner->opaque);
}

GBuffer::~GBuffer()
{
    if (!entered || !owner) return;
    auto& pass=owner->opaque;
    owner->compare.finish(pass);
    if (!pass.current() || pass.display!=owner->id) ++pass.different;
    pass.target=nullptr;
}

bool inGBuffer() noexcept { return owner && owner->opaque.target; }

bool submitOpaque(const LLDrawInfo& draw,Surface family) noexcept
{
    if (!inGBuffer()) return false;
    auto& d=*owner;
    auto& pass=d.opaque;
    ++pass.attempts;
    auto* vb=draw.mVertexBuffer.get();
    const auto* program=LLGLSLShader::sCurBoundShaderPtr;
    const auto kind=unsigned(family);
    // Refuse malformed commands on both paths. A valid but unpublished
    // buffer still uses the host's normal setBuffer/unmap path below.
    if (!vb || !draw.mCount || draw.mStart>draw.mEnd || draw.mEnd>=vb->getNumVerts() ||
        draw.mOffset>vb->getNumIndices() || draw.mCount>vb->getNumIndices()-draw.mOffset)
    {
        ++pass.invalid;
        return true;
    }
    if (!pass.current() || pass.display!=d.id || !program || !program->mProgramObject ||
        program->mProgramObject!=LLGLSLShader::sCurBoundShader || kind>=5) return false;

    const auto src=vb->elementSource();
    if (!((src.stride==2 && src.type==GL_UNSIGNED_SHORT) ||
          (src.stride==4 && src.type==GL_UNSIGNED_INT)))
    {
        ++pass.invalid;
        return true;
    }
    const render::alpha_submission::Command cmd{draw.mOffset,draw.mCount,src.stride};
    render::alpha_owned::Mesh mesh;
    const auto revision=vb->publishedRevision();
    if (!describeMesh(mesh,*vb,program->mAttributeMask,revision) || !mesh.valid(cmd)) return false;

    // Palettes, material, culling, cutoff and stencil are final at this
    // point. Issue immediately so no state can outlive its originating draw.
    llassert(vb->validateRange(draw.mStart,draw.mEnd,draw.mCount,draw.mOffset));
    gGL.syncMatrices();
    STOP_GLERROR;
    const bool rigged=draw.mAvatar.notNull();
    const bool sample=pass.audit(kind,rigged);
    if (sample)
    {
        GLint current{};
        glGetIntegerv(GL_CURRENT_PROGRAM,&current);
        if (GLuint(current)!=program->mProgramObject || !pass.verify())
        {
            ++pass.different;
            return false;
        }
    }
    // Both passes share the VAO and publication cache, including eviction
    // and fence tracking. No borrow extends past this one draw.
    GLuint vao{};
    try
    {
        if (!d.alpha.submit(d.id,mesh,cmd,sample,nullptr,nullptr,1,d.compare.active() ? &vao : nullptr)) return false;
    }
    catch (...) { ++pass.different; return false; }
    if (vao) d.compare.replay(pass,*vb,draw,mesh,cmd,vao,kind,rigged);
    ++pass.issued;
    ++pass.family[kind];
    pass.rigged+=rigged;
    pass.animated+=draw.mTextureMatrix!=nullptr;
    pass.wide+=cmd.indexBytes==4;
    pass.pages+=mesh.token!=0;
    pass.relocated+=mesh.baseVertex!=0 || mesh.indexOffset!=0;
    pass.indices+=cmd.count;
    pass.checks+=sample;
    STOP_GLERROR;
    return true;
}

bool submitAlpha(std::uint64_t id, const render::alpha_owned::Mesh& mesh,
                 const render::alpha_submission::Command& command, bool sample,
                 const render::alpha_owned::Draw* run,unsigned count) noexcept
{
    if (!owner || !id || owner->id!=id) return false;
    try { return owner->alpha.submit(id,mesh,command,sample,&owner->indirect,run,count); }
    catch (...) { ++owner->alpha.stats.declined; return false; }
}

bool submitVolumes(const VolumeDraw* run,unsigned count,unsigned width) noexcept
{
    if (!owner || !owner->id || !owner->window.current() || !run || count<2 || count>64) return false;
    render::gl46::AlphaIndirect::Entry entries[64];
    for (unsigned i=0;i<count;++i)
        entries[i]={run[i].count,1,run[i].first,std::int32_t(run[i].base),i};
    if (!owner->indirect.draw(entries,count,width)) return false;
    ++owner->solidGroups;
    owner->solidCommands+=count;
    return true;
}

render::alpha_owned::Palette alphaPalette(std::uint64_t id, const void* key,
                                         const float* values, unsigned joints) noexcept
{
    if (owner && id && owner->id==id)
        try { return owner->alpha.palette(id,key,values,joints); }
        catch (...) { ++owner->alpha.stats.full; }
    return {};
}
// Pair adjacent samples to distinguish steady reuse from cold admission.
bool needsGeometry() noexcept { return owner && owner->worlds%300<2; }

StallFrame::StallFrame(bool world,bool focus) noexcept
{
    if (!owner || currentFrame) return;
    sample.world=world;
    sample.focus=focus;
    threadStart=threadMicros();
    owner->stalls.begin(sample);
    currentFrame=&sample;
    if (auto* events=teardown::batch()) events->size=events->omitted=0;
}

StallFrame::~StallFrame()
{
    if (currentFrame!=&sample) return;
    const auto* events=teardown::batch();
    currentFrame=nullptr;
    if (!owner) return;
    sample.change(Phase::other,stallNow());
    const auto cpu=threadMicros();
    auto& log=owner->stalls;
    try
    {
        log.finish(sample,threadStart && cpu>=threadStart ? cpu-threadStart : 0);
        if (events && events->size) reportRemovals(*events,sample,log.counts.frames);
    }
    catch (...) {} // Logging during memory pressure must not terminate the viewer.
    log.end=stallNow();
    if (log.end-sample.previous>log.overhead) log.overhead=log.end-sample.previous;
}

void measureAlpha(std::uint32_t accum, std::uint32_t trans, std::uint32_t depth, std::uint32_t opaque)
{
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 stochastic measure");
    StallScope stallMeasure(Phase::measure);
    try
    {
        if (!owner) throw std::logic_error("M5 measurement without display");
        owner->measure.draw({accum,trans,depth,opaque});
        if (++owner->measured==1)
            LL_INFOS("Window") << "M5 stochastic measure display=" << owner->id << " samples=8 outputs=3" << LL_ENDL;
    }
    catch (const std::exception& error) { fail(error); }
}

void open()
{
    if (!selected()) return;
    try
    {
        if (owner || !on_main_thread()) throw std::logic_error("duplicate or foreign window owner");
        checkBoundary();
        owner=std::make_unique<Display>();
        owner->supply={owner->device.identity(),0,supplyMesh,releaseMesh,acquireVolume,releaseVolume};
        llmesh::active=&owner->supply;
        records::start();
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
        StallScope stallAcquire(Phase::acquire);
        if (!owner) throw std::logic_error("no window owner");
        checkBoundary();
        auto& d=*owner;
        cancelWorld();
        d.scene.reset();
        ++d.id;
        if (width<=0 || height<=0) return false;
        d.casters.start(d.worlds);
        if (records::signedOutProbe([&](LLVOVolume& box){
            checkAlphaPublication();
            d.casters.fixture(d.id,box);
        })) d.testFrames=4;
        const auto name=d.surface.acquire(width,height);
        d.alpha.begin(d.id);
        d.pages.begin();
        d.indirect.begin(d.id);
        d.supply.completed=d.device.completed();
        if (currentFrame)
        {
            currentFrame->display=d.id;
            currentFrame->backlog=d.device.nextReceipt().serial-1-d.device.completed();
        }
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

void beforeWorldCull() noexcept
{
    if (!owner || !records::session) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 current inputs");
    try
    {
        records::session->beforeCull(owner->id);
        owner->casters.beforeCull(owner->id);
        owner->live.beforeCull(owner->id);
    }
    catch (...) { records::session->fail(); }
}

void sampleSun(LLCullResult& result,const unsigned* passes,unsigned count,unsigned cascade,
               unsigned width,unsigned height,const float* view,const float* projection) noexcept
{
    if (!owner || !owner->casters.due() || owner->casters.next!=cascade) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 solid sun capture");
    try { owner->casters.capture(owner->id,result,passes,count,cascade,width,height,view,projection); }
    catch (...) { ++owner->casters.failures; owner->casters.reset(); }
}

void drawSun(SunClaims& claims,LLCullResult& result,const unsigned* passes,unsigned count,unsigned cascade,
             unsigned width,unsigned height,const float* view,const float* projection)
{
    if (!owner || cascade>=4 || claims.count) return;
    // One in-flight live slot. Give each cascade several consecutive
    // displays so a nomination can be used on the next pre-cull walk.
    // Reserve comparison displays for the independent parity check.
    if (owner->casters.due() || cascade!=(owner->worlds/5)%4) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 solid sun ownership");
    auto& d=*owner;
    auto& c=d.live;
    ++d.attempts;
    try { if (!d.sun.readyLive()) { ++d.busyLive; return; } }
    catch (const std::exception& error) { fail(error); return; }
    SunCapture::Spans spans;
    SunClaims plan;
    std::uint64_t n=0;
    try
    {
        if (!c.live(d.id,result,passes,count,cascade,width,height,view,projection,spans))
        {
            ++d.incomplete;
            return;
        }
        for (const auto& range:spans)
        {
            if (!plan.add(static_cast<const LLDrawInfo*>(range.draw)))
                throw std::logic_error("invalid live sun plan");
            n+=range.size;
        }
        plan.seal();
    }
    catch (...)
    {
        ++c.failures;
        ++d.incomplete;
        c.reset();
        return;
    }
    LL_PROFILE_GPU_ZONE("M5 solid sun ownership");
    try { if (!d.sun.drawLive(c.batch)) { ++d.busyLive; return; } }
    catch (const std::exception& error) { fail(error); return; }
    std::copy_n(plan.draws.begin(),plan.count,claims.draws.begin());
    claims.count=plan.count;
    ++d.issued;
    d.liveMask|=1ull<<cascade;
    d.draws+=claims.count;
    d.faces+=spans.size();
    d.liveIndices+=n;
    if (d.sun.liveFailed()) fail(std::runtime_error("M5 sun submission failed after issue"));
}

void finishSun(const SunClaims& claims)
{
    if (claims.count!=claims.consumed || !owner)
    {
        fail(std::logic_error("unmatched live sun draws"));
        return;
    }
    owner->skipped+=claims.consumed;
}

void submitWorld()
{
    if (!owner) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 publish world");
    auto& d=*owner;
    try { d.casters.seal(d.id); }
    catch (...) { ++d.casters.failures; d.casters.reset(); }
    records::advance(d.device.nextReceipt().serial,d.device.completed(),d.id);
    d.scene=endWorld();
    if (!d.scene || !d.scene->inputs || d.scene->display!=d.id)
    {
        d.scene.reset();
        if (++d.missing==1) LL_WARNS("Window") << "M5 world packet unavailable" << LL_ENDL;
        return;
    }
    ++d.worlds;
    if (currentFrame)
    {
        currentFrame->draws=d.scene->stats.draws;
        currentFrame->indices=d.scene->stats.indices;
        currentFrame->lights=d.scene->stats.lights;
    }
    const auto* alpha=m5_alpha::latest();
    if (alpha && alpha->view.display==d.id) ++d.withAlpha;
    if ((d.worlds-1)%300<2)
    {
        const auto& s=d.scene->stats;
        LL_INFOS("Window") << "M5 world display=" << d.id << " draws=" << s.draws << " indices=" << s.indices
            << " masked=" << s.masked << " pbr=" << s.pbr << " rigged=" << s.rigged
            << " attachments=" << s.attachments << " poses=" << s.poses << " pending=" << s.pending
            << " lights=" << s.lights << " projectors=" << s.projectors << " faces=" << s.faces
            << " batches=" << s.batches << " packets=" << s.packets << " rejected=" << s.rejected
            << " static_eligible=" << d.scene->inputs->staticEligible
            << " static_sources=" << d.scene->inputs->staticBuffers
            << " static_switches=" << d.scene->inputs->staticSwitches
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
            StallScope stallPresent(Phase::present);
            LL_PROFILE_GPU_ZONE("M5 present");
            if (!owner) throw std::logic_error("no window owner");
            checkBoundary();
            gGL.flush();
            if (auto result=owner->sun.collect()) owner->record(*result);
            if (owner->casters.sealed && owner->casters.batch.display==owner->id)
            {
                LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 solid sun comparison");
                LL_PROFILE_GPU_ZONE("M5 solid sun comparison");
                if (!owner->sun.submit(owner->casters.batch)) ++owner->busy;
                else ++owner->casters.submitted;
                owner->casters.sealed=false;
            }
            if (auto result=owner->geometry.collect()) owner->record(*result);
            if (owner->scene && !owner->scene->inputs->geometry.empty())
            {
                LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M5 static arena");
                StallScope stallArena(Phase::arena);
                LL_PROFILE_GPU_ZONE("M5 static arena");
                if (!owner->geometry.submit(*owner->scene->inputs))
                    LL_INFOS("Window") << "M5 static sample busy display=" << owner->id << LL_ENDL;
            }
            const auto receipt=owner->surface.present();
            if (owner->testFrames && !--owner->testFrames)
                records::presentationProbe(owner->width,owner->height);
            if (++owner->swaps==1)
                LL_INFOS("Window") << "M5 presented serial=" << receipt.serial << LL_ENDL;
        }
        catch (const std::exception& error) { fail(error); return; }
    }
    // Preserve platform vsync and Tracy collection. Only the completed
    // presentation copy can reach the platform back buffer in M5.
    StallScope stallPlatform(Phase::platformSwap);
    window.swapBuffers();
    if (currentFrame) currentFrame->presented=true;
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
        stopLampDiagnostics();
        checkBoundary();
        if (auto result=d.sun.close()) d.record(*result);
        LL_INFOS("Window") << "M5 sun live closed attempts=" << d.attempts << " issued=" << d.issued
            << " draws=" << d.draws << " faces=" << d.faces << " indices=" << d.liveIndices
            << " excluded=" << d.skipped << " mask=" << d.liveMask << " busy=" << d.busyLive
            << " incomplete=" << d.incomplete << " invalid=" << d.live.invalid << " late=" << d.live.late
            << " failures=" << d.live.failures
            << " xyz_checked=" << d.live.xyzChecked << " xyz_different=" << d.live.xyzDifferent << LL_ENDL;
        const auto& c=d.casters;
        LL_INFOS("Window") << "M5 sun closed tries=" << c.tries << " empty=" << c.empty
            << " hinted=" << c.hinted
            << " skipped=" << c.skipped << " invalid=" << c.invalid << " late=" << c.late
            << " over=" << c.over << " failures=" << c.failures << " busy=" << d.busy
            << " compared=" << d.comparisons << " covered=" << d.lit << " mask=" << d.cascades
            << " different=" << d.different << " pixels=" << d.changed
            << " xyz_checked=" << c.xyzChecked << " xyz_different=" << c.xyzDifferent << LL_ENDL;
        if (auto result=d.geometry.close()) d.record(*result);
        d.surface.close();
        d.measure.close();
        LLRenderTarget::sCurFBO=llrender::windowFramebuffer=0;
        const auto last=d.device.nextReceipt().serial-1;
        if (last) d.device.wait({d.device.identity(),last});
        d.opaque.report();
        const auto& a=d.alpha.stats;
        LL_INFOS("Window") << "M5 alpha shared closed supplied=" << a.supplied << " bytes=" << a.bytes
            << " failed=" << a.failed << " arrays=" << a.arrays << " binds=" << a.binds
            << " hits=" << a.hits << " clears=" << a.clears << " released=" << a.released
            << " stale=" << a.stale << " immutable=" << a.immutable
            << " issued=" << a.issued << " declined=" << a.declined
            << " checks=" << a.checks << " different=" << a.mismatches
            << " uploads=" << a.uploads << " reused=" << a.reused << " palette_bytes=" << a.paletteBytes
            << " busy=" << a.busy << " full=" << a.full << LL_ENDL;
        const auto& p=d.pages.stats;
        const auto& i=d.indirect.stats;
        LL_INFOS("Window") << "M5 volume closed pages=" << p.pages << " bytes=" << p.bytes << " peak=" << p.peak
            << " acquired=" << p.acquired << " retired=" << p.retired << " reused=" << p.reused
            << " misses=" << p.misses << " failures=" << p.failures << " live=" << p.live
            << " draws=" << a.arenaDraws << " relocated=" << a.relocated
            << " groups=" << a.groups << " grouped=" << a.grouped << " cross=" << a.cross
            << " direct_groups=" << a.directGroups << " solid_groups=" << d.solidGroups
            << " solid_commands=" << d.solidCommands << " mdi=" << i.submissions << " commands=" << i.commands
            << " busy=" << i.busy << " full=" << i.full << LL_ENDL;
        llmesh::active=nullptr;
        d.indirect.close();
        d.pages.close();
        d.alpha.close();
        records::stop();
        const auto stats=d.device.counters();
        d.device.close();
        d.stalls.summary();
        LL_INFOS("Window") << "M5 device closed frames=" << d.swaps << " surfaces=" << d.changes
            << " retired=" << stats.retirements << " waits=" << stats.waits << " peak_bytes=" << stats.highWater
            << " worlds=" << d.worlds << " missing=" << d.missing << " alpha=" << d.withAlpha
            << " indexed=" << d.ranges << " covered=" << d.covered << " mdi=" << d.batches
            << " retained=" << d.hits << " shared=" << d.shared << " mesh_bytes=" << d.meshBytes
            << " compacted=" << d.compacted << " measured=" << d.measured << LL_ENDL;
        owner.reset();
    }
    catch (const std::exception& error) { fail(error); }
}
#else
StallFrame::StallFrame(bool,bool) noexcept {}
StallFrame::~StallFrame()=default;
void select(const std::string&) noexcept {}
bool selected() noexcept { return false; }
bool active() noexcept { return false; }
std::uint64_t display() noexcept { return 0; }
bool submitAlpha(std::uint64_t, const render::alpha_owned::Mesh&,
                 const render::alpha_submission::Command&, bool,
                 const render::alpha_owned::Draw*,unsigned) noexcept { return false; }
bool submitVolumes(const VolumeDraw*,unsigned,unsigned) noexcept { return false; }
render::alpha_owned::Palette alphaPalette(std::uint64_t,const void*,const float*,unsigned) noexcept { return {}; }
void open() {}
bool begin(int, int) { return true; }
bool needsGeometry() noexcept { return false; }
void measureAlpha(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
void beforeWorldCull() noexcept {}
void sampleSun(LLCullResult&,const unsigned*,unsigned,unsigned,unsigned,unsigned,const float*,const float*) noexcept {}
void drawSun(SunClaims&,LLCullResult&,const unsigned*,unsigned,unsigned,unsigned,unsigned,const float*,const float*) {}
void finishSun(const SunClaims&) {}
void submitWorld() {}
void present(LLWindow& window) { window.swapBuffers(); }
void close() {}
#endif
}
