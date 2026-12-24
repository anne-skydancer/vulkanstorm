// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "recorder.h"
#include "avatar_probe.h"
#include "scene.h"
#include "tilt.h"

#include "../llagent.h"
#include "llavatarjoint.h"
#include "../lldrawable.h"
#include "../llface.h"
#include "../llfetchedgltfmaterial.h"
#include "llgltfmaterial.h"
#include "llmaterial.h"
#include "../llspatialpartition.h"
#include "../llstartup.h"
#include "lltextureentry.h"
#include "llview.h"
#include "../llviewercamera.h"
#include "../llviewerdisplay.h"
#include "../llviewerobjectlist.h"
#include "../llviewertexture.h"
#include "../llviewerwindow.h"
#include "../llvoavatar.h"
#include "../llvovolume.h"
#include "../pipeline.h"
#include "control_source.h"
#include "mesh_source.h"
#include "body_source.h"
#include "mesh_order.h"
#include "swatch_source.h"
#include "schedule_trace.h"
#include "llframetimer.h"

#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <glm/gtc/type_ptr.hpp>
#include <set>

extern bool gCubeSnapshot;

namespace render_extract
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static int scheduleRecording() noexcept
{
    static const int mode=[] {
#if LL_WINDOWS
        wchar_t value[2]{};
        size_t length=0;
        if (_wgetenv_s(&length,value,std::size(value),L"VKSTORM_SCHEDULE") || length!=2) return 0;
#else
        const char* value=std::getenv("VKSTORM_SCHEDULE");
        if (!value || !value[0] || value[1]) return 0;
#endif
        // The archived mode-1 diagnostic has its own pinned executable.
        return value[0]=='3' ? 3 : value[0]=='2' ? 2 : 0;
    }();
    return llshadowadmission::policy(gGLManager.mGLVersion).currentPose ? mode : 0;
}

namespace
{
Real3 xyz(const LLVector3& v) { return {v.mV[0], v.mV[1], v.mV[2]}; }
Real4 quat(const LLQuaternion& q) { return {q.mQ[0], q.mQ[1], q.mQ[2], q.mQ[3]}; }
Real3 rgb(const LLColor3& c) { return {c.mV[0], c.mV[1], c.mV[2]}; }
Real4 rgba(const LLColor4& c) { return {c.mV[0], c.mV[1], c.mV[2], c.mV[3]}; }
struct Session
{
    fs::path folder;
    Ids<LLUUID> objects;
    std::map<LLUUID, Word> assets;
    std::future<void> writer;
    Clock::time_point next{};
    Word startup = 0, world = 0;
    bool geometry = false;
    bool stopped = false;

    Word asset(const LLUUID& id)
    {
        if (id.isNull()) return 0;
        return assets.try_emplace(id, static_cast<Word>(assets.size()+1)).first->second;
    }
    void drain()
    {
        if (writer.valid()) writer.get();
    }
};

// The capture is main-context only. A busy timer slot drops a timing
// observation instead of stalling the viewer. Drain before context release.
struct OverlayTrace
{
    struct Row
    {
        Word frame=0;
        bool valid=false, measure=false;
        Word visits=0, bodies=0, draws=0;
        Word repairs=0, failed=0, avatars=0, pairs=0, pointPairs=0, pointVisits=0, peak=0;
        double repairMs=0;
        GLint64 submitted=-1;
        llshadowadmission::Stats stats;
        double gpuMs=-1;
    };
    struct Query { GLuint id[2]{}, primitives=0; bool sampled=false; size_t display=0; };
    // Display-local identities only. No raw avatar or lamp identifiers are written.
    std::set<std::uintptr_t> avatars;
    std::set<std::pair<Word,std::uintptr_t>> pairs;
    bool quality=false;
    static constexpr GLenum submittedTarget=0x82EF; // GL_PRIMITIVES_SUBMITTED, core 4.6
    std::array<Query,16> ring{};
    std::vector<Row> rows;
    size_t cursor=0;
    bool started=false, counting=false;

    void collect(Query& q, bool block)
    {
        if (!q.display) return;
        GLuint64 ready=0,lo=0,hi=0;
        if (!block)
        {
            glGetQueryObjectui64v(q.id[1],GL_QUERY_RESULT_AVAILABLE,&ready);
            if (!ready) return;
            if (q.sampled)
            {
                glGetQueryObjectui64v(q.primitives,GL_QUERY_RESULT_AVAILABLE,&ready);
                if (!ready) return;
            }
        }
        glGetQueryObjectui64v(q.id[0],GL_QUERY_RESULT,&lo);
        glGetQueryObjectui64v(q.id[1],GL_QUERY_RESULT,&hi);
        if (hi>=lo && q.display<=rows.size()) rows[q.display-1].gpuMs=double(hi-lo)*1.e-6;
        if (q.sampled && q.display<=rows.size())
        {
            GLuint64 total=0;
            glGetQueryObjectui64v(q.primitives,GL_QUERY_RESULT,&total);
            rows[q.display-1].submitted=static_cast<GLint64>(total);
        }
        q.sampled=false;
        q.display=0;
    }

    void begin()
    {
        counting=true;
        auto& q=ring[cursor];
        collect(q,false);
        if (q.display) return;
        if (!q.id[0]) glGenQueries(2,q.id);
        if (!q.id[0] || !q.id[1]) return;
        glQueryCounter(q.id[0],GL_TIMESTAMP);
        if (quality)
        {
            GLint active=0, bits=0;
            glGetQueryiv(submittedTarget,GL_CURRENT_QUERY,&active);
            glGetQueryiv(submittedTarget,GL_QUERY_COUNTER_BITS,&bits);
            if (!active && bits>0)
            {
                if (!q.primitives) glGenQueries(1,&q.primitives);
                if (q.primitives)
                {
                    glBeginQuery(submittedTarget,q.primitives);
                    q.sampled=true;
                }
            }
        }
        started=true;
    }
    void end(const llshadowadmission::Stats& stats)
    {
        counting=false;
        auto& row=rows.back();
        row.valid=true;
        row.stats=stats;
        if (quality)
        {
            row.avatars=static_cast<Word>(avatars.size());
            row.pairs=static_cast<Word>(pairs.size());
            avatars.clear();
            pairs.clear();
        }
        if (!started) return;
        auto& q=ring[cursor];
        if (q.sampled) glEndQuery(submittedTarget);
        glQueryCounter(q.id[1],GL_TIMESTAMP);
        q.display=rows.size();
        started=false;
        cursor=(cursor+1)%ring.size();
    }
    void release()
    {
        if (started && ring[cursor].sampled) glEndQuery(submittedTarget);
        for (auto& q:ring)
        {
            collect(q,true);
            if (q.id[0]) glDeleteQueries(2,q.id);
            if (q.primitives) glDeleteQueries(1,&q.primitives);
            q={};
        }
        started=false;
    }
    void save(const fs::path& folder, size_t count, bool complete)
    {
        release();
        std::ofstream out;
        out.exceptions(std::ios::failbit|std::ios::badbit);
        out.open(folder/"schedule.csv",std::ios::binary);
        out<<"display,frame,mode,lamps,faces,selected,fallback,restored,draws,cpu_ms,stale,gpu_ms,groups,invalid,rollbacks,by_time,by_count,churn";
        if (complete) out<<",full,caster_visits,body_dispatches,body_draws";
        if (quality) out<<",point_repairs,failed_repairs,repair_ms,casters,caster_lamp_pairs,point_pairs,point_visits,peak_face,primitives";
        out<<'\n';
        for (size_t i=0;i<count;++i)
        {
            const auto& r=rows.at(i);
            const auto& s=r.stats;
            out<<i+1<<','<<r.frame<<','<<(!r.valid?"missing":r.measure?"measure":"timing")
               <<','<<s.lamps<<','<<s.faces<<','<<s.selected<<','<<s.fallback<<','<<s.restored
               <<','<<s.draws<<','<<s.cpuMs<<','<<s.stale<<','<<r.gpuMs<<','<<s.groups<<','<<s.invalid
               <<','<<s.rollbacks<<','<<s.byTime<<','<<s.byCount<<','<<s.churn;
            if (complete) out<<",1,"<<r.visits<<','<<r.bodies<<','<<r.draws;
            if (quality) out<<','<<r.repairs<<','<<r.failed<<','<<r.repairMs<<','<<r.avatars<<','<<r.pairs
                            <<','<<r.pointPairs<<','<<r.pointVisits<<','<<r.peak<<','<<r.submitted;
            out<<'\n';
        }
        out.close();
    }
};

struct Trace
{
    Session session;
    bool schedule=false, complete=false;
    OverlayTrace overlay;
    Sample sample;
    std::vector<MeshObject> meshes;
    Swatches textures;
    std::deque<TiltFrame> angles;
    std::ofstream avatar;
    std::ofstream whole;
    std::ofstream layouts;
    LightLayouts submitted;
    TiltFrame frame;
    // Independent namespace so frame-rate observations cannot change packet IDs.
    std::map<LLUUID, Word> lamps;
    bool lighting = false;
    bool snapshot = false;
    bool gathered = false;
    Word token(const LLDrawable* light)
    {
        if (!light || !light->getVObj()) return 0;
        const auto id = static_cast<Word>(lamps.size()+1);
        auto it = lamps.try_emplace(light->getVObj()->getID(), id).first;
        if (lamps.size() > 65536) throw std::length_error("light trace limit");
        return it->second;
    }
};

thread_local Trace* current = nullptr; // non-owning, only between scope enter/leave
thread_local Trace* watching = nullptr;
thread_local TiltFrame* activeFrame = nullptr;

Trace* configured()
{
    static thread_local std::unique_ptr<Trace> trace = []() -> std::unique_ptr<Trace> {
#if LL_WINDOWS
        wchar_t value[32768];
        size_t length = 0;
        if (_wgetenv_s(&length, value, std::size(value), L"VKSTORM_EXTRACT") || length <= 1) return {};
#else
        const char* value = std::getenv("VKSTORM_EXTRACT");
        if (!value || !*value) return {};
#endif
        fs::path folder(value);
        if (!folder.is_absolute() || !fs::is_directory(folder) || !fs::is_empty(folder)) return {};
        auto t = std::make_unique<Trace>();
        t->session.folder = std::move(folder);
        const int recording=scheduleRecording();
        t->schedule=recording!=0;
        t->complete=t->schedule;
        t->overlay.quality=recording==3;
        if (t->schedule) t->overlay.rows.reserve(maxTiltFrames);
#if LL_WINDOWS
        wchar_t probe[2]{};
        t->session.geometry = !_wgetenv_s(&length,probe,std::size(probe),L"VKSTORM_GEOMETRY") &&
                              length==2 && probe[0]==L'1';
        if (t->session.geometry) armSwatches();
        if (!_wgetenv_s(&length, probe, std::size(probe), L"VKSTORM_AVATAR_PROBE") &&
            length == 2 && probe[0] == L'1')
        {
            if (!_wgetenv_s(&length,probe,std::size(probe),L"VKSTORM_WHOLE") && length==2 && probe[0]==L'1')
            {
                t->whole.open(t->session.folder / "whole.bin", std::ios::binary);
                t->whole.write("M1WA\1\0\0\0",8);
            }
            else t->avatar.open(t->session.folder / "avatar.csv", std::ios::binary);
            t->layouts.open(t->session.folder / "layouts.bin", std::ios::binary);
        }
#endif
        return t;
    }();
    return trace.get();
}

void fail(Trace* t) noexcept
{
    if (t && t->session.geometry) stopSwatches();
    if (t) t->session.stopped = true;
    LL_WARNS("RenderExtract") << "Scene recording stopped after a failed sample" << LL_ENDL;
}

void widget(S32 depth, const LLRect& r, S32 x, S32 y) noexcept
{
    if (!current || current->session.stopped) return;
    try
    {
        current->sample.ui.push_back({depth, r.mLeft+x, r.mBottom+y, r.getWidth(), r.getHeight()});
    }
    catch (...) { fail(current); }
}

Face material(Session& session, LLViewerObject& object, LLFace& face)
{
    Face out;
    out.pool = face.getPoolType();
    out.vertices = face.getGeomCount();
    out.indices = face.getIndicesCount();
    const int offset = face.getTEOffset();
    if (offset < 0 || offset >= object.getNumTEs()) return out;
    const auto index = static_cast<U8>(offset);
    const auto* te = object.getTE(index);
    if (!te) return out;
    out.family = 1;
    out.flags = te->getFullbright() ? 1u : 0u;
    out.glow = te->getGlow();
    out.base = rgba(te->getColor());
    out.texture = session.asset(te->getID());
    out.uv = {te->getScaleS(), te->getScaleT(), te->getOffsetS(), te->getOffsetT(), te->getRotation()};
    if (auto* pbr = te->getGLTFRenderMaterial())
    {
        out.family = 3;
        out.alpha = static_cast<Word>(pbr->mAlphaMode);
        out.cutoff = pbr->mAlphaCutoff;
        out.base = rgba(pbr->mBaseColor);
        out.emissive = rgb(pbr->mEmissiveColor);
        out.metallic = pbr->mMetallicFactor;
        out.roughness = pbr->mRoughnessFactor;
        if (pbr->mDoubleSided) out.flags |= 2;
        constexpr auto base = LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR;
        out.texture = session.asset(pbr->mTextureId[base]);
        const auto& uv = pbr->mTextureTransform[base];
        out.uv = {uv.mScale.mV[0], uv.mScale.mV[1], uv.mOffset.mV[0], uv.mOffset.mV[1], uv.mRotation};
    }
    else
    {
        // LLFace::getTexture() can toggle the displayed texture. Read the TE binding only.
        if (auto* image = object.getTEImage(index))
        {
            out.mip = image->getDiscardLevel();
            if (image->getComponents() == 3) out.alpha = 0;
        }
        auto legacy = te->getMaterialParams();
        if (legacy.notNull())
        {
            out.family = 2;
            auto mode = legacy->getDiffuseAlphaMode();
            out.alpha = mode <= 2 ? static_cast<Word>(mode) : 3u;
            if (mode == LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE) out.flags |= 4;
            out.cutoff = legacy->getAlphaMaskCutoff()/255.f;
        }
        if (out.base[3] < 1.f) out.alpha = 1;
    }
    return out;
}

void bounds(Object& out, LLDrawable& d)
{
    auto* group = d.getSpatialGroup();
    auto* partition = group ? group->getSpatialPartition() : nullptr;
    auto* bridge = partition ? partition->asBridge() : nullptr;
    // Local child extents cannot be used directly in agent space. Take the whole bridge.
    LLDrawable* source = bridge ? static_cast<LLDrawable*>(bridge) : &d;
    // BUILT is set by drawable geometry updates. A bridge publishes its AABB via
    // partition insertion instead. Require a live, indexed outer entry in that case.
    auto* outer = source->getSpatialGroup();
    if (partition && source->getEntry() && !source->isDead() && !d.isNew() &&
        (!bridge || (outer && !outer->isDead() && !group->isDead())))
    {
        const auto* ext = source->getSpatialExtents();
        bool valid = true;
        for (int i=0; i<3; ++i)
        {
            out.low[i] = ext[0].getF32ptr()[i];
            out.high[i] = ext[1].getF32ptr()[i];
            valid &= std::isfinite(out.low[i]) && std::isfinite(out.high[i]) && out.low[i] <= out.high[i];
        }
        if (valid && (!bridge || out.low != out.high)) return;
    }
    out.low = out.high = out.trs.position;
    out.flags |= BoundsUnknown;
}

void pose(Object& out, LLVOAvatar& avatar)
{
    out.flags |= Avatar;
    if (avatar.isControlAvatar()) out.flags |= Control;
    if (avatar.isImpostor()) out.flags |= Impostor;
    const auto& bones = avatar.getSkeleton();
    out.pose.reserve(bones.size());
    for (auto* bone : bones)
    {
        if (!bone) { out.flags |= PoseUnknown; continue; }
        auto* parent = bone->getParent();
        out.pose.push_back({bone->getJointNum(), parent ? parent->getJointNum() : -1,
                            {xyz(bone->getPosition()), quat(bone->getRotation()), xyz(bone->getScale())}});
    }
    if (out.pose.empty()) out.flags |= PoseUnknown;
}

void emitter(Session& session, Object& out, LLVOVolume& volume, bool registered)
{
    out.flags |= Light;
    out.light.color = rgb(volume.getLightLinearColor());
    out.light.radius = volume.getLightRadius();
    out.light.falloff = volume.getLightFalloff();
    if (volume.isLightSpotlight())
    {
        out.flags |= Projector;
        out.light.cone = xyz(volume.getSpotLightParams());
        out.light.cookie = session.asset(volume.getLightTextureID());
    }
    if (registered && !(out.flags & (Hidden|Hud)) && (out.flags & Enabled) &&
        (!(out.flags & Attached) || LLPipeline::sRenderAttachedLights) && out.light.radius > 0)
        out.flags |= Eligible;
}

// Only reference a copied upload for this particular world binding.
// No fetching, GL readback or change to the live raw image lifetime.
void baseSamples(Swatches& samples, LLVOVolume& volume, const Object& obj, const MeshObject& m)
{
    for (const auto& part:m.parts)
    {
        if (samples.size()>=swatchLimit) return;
        if (part.face>=obj.faces.size()) continue;
        const auto token=obj.faces[part.face].texture;
        if (!token || samples.count(token)) continue;
        const auto* face=volume.mDrawable->getFace(static_cast<S32>(part.face));
        const S32 index=face ? face->getTEOffset() : -1;
        if (index<0 || index>=volume.getNumTEs()) continue;
        const U8 teIndex=static_cast<U8>(index);
        const auto* te=volume.getTE(teIndex);
        if (!te) continue;
        const LLViewerFetchedTexture* image=nullptr;
        if (auto* material=te->getGLTFRenderMaterial())
        {
            auto* pbr=dynamic_cast<const LLFetchedGLTFMaterial*>(material);
            if (!pbr || pbr->mBaseColorTexture.isNull() ||
                pbr->mBaseColorTexture->getID()!=pbr->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR])
                continue;
            image=pbr->mBaseColorTexture.get();
        }
        else
        {
            image=dynamic_cast<const LLViewerFetchedTexture*>(volume.getTEImage(teIndex));
            if (!image || image->getID()!=te->getID()) continue;
        }
        if (const auto* bytes=uploadedSwatch(*image)) samples.emplace(token,*bytes);
    }
}

// Capture only on the owning display thread. The raw pointer work list
// never crosses gather(). Prefer close objects under the per-sample cap.
void gatherMeshes(Trace& t, const std::map<LLUUID,LLViewerObject*>& census)
{
    struct Work { LLViewerObject* p; const Object* o; Key control; bool missing; };
    std::vector<Work> work;
    size_t i=0;
    for (auto& entry:census)
    {
        const auto& o=t.sample.objects.at(i++);
        if (o.flags & (Hidden|Hud) || !(o.flags & Enabled)) continue;
        if (!(o.flags & Avatar) && !entry.second->mDrawable->getVOVolume()) continue;
        Work job{entry.second,&o,{},false};
        if (!(o.flags&Avatar))
        {
            if (auto* control=entry.second->getControlAvatar())
            {
                auto it=census.find(control->getID());
                if (it==census.end() || it->second!=control) job.missing=true;
                else job.control=t.session.objects.touch(it->first,t.sample.tick);
            }
        }
        work.push_back(job);
    }
    orderMeshes(work,t.frame.eye);
    MeshBudget budget;
    MeshStreams streams;
    t.meshes.reserve(work.size());
    for (const auto& job:work)
    {
        auto& m=t.meshes.emplace_back();
        m.key=job.o->key;
        m.parent=job.o->skeleton;
        if (auto* avatar=job.p->asAvatar())
        {
            if (job.o->flags & PoseUnknown) m.issues |= MeshNoPose;
            if (job.o->flags & Control)
            {
                m.kind=ControlGeometry;
                captureControl(*avatar,census,t.session.objects,t.sample.tick,m);
            }
            else
            {
                m.kind=BodyGeometry;
                captureBody(*avatar,m,budget);
            }
        }
        else if (auto* volume=job.p->mDrawable->getVOVolume())
        {
            // Rigid children can share the animated root without the
            // drawable Rigged flag. Cross-check against the controller.
            if (job.missing) m.issues |= MeshCoverage;
            if (job.control.slot) m.parent=job.control;
            if (job.o->flags & PoseUnknown) m.issues |= MeshNoPose;
            captureVolume(*volume,m,budget,streams);
            baseSamples(t.textures,*volume,*job.o,m);
            for (auto& part:m.parts)
                if (part.face>=job.o->faces.size()) m.issues |= MeshCoverage;
        }
    }
}
} // namespace

Scope::Scope(bool world, bool snapshot) noexcept
{
    if (current || watching) return;
    try
    {
        Trace* t = configured();
        if (!t || t->session.stopped || !gViewerWindow) return;
        auto& s = t->session;
        if (world && LLStartUp::getStartupState() != STATE_STARTED) return;
        if (world && !snapshot && t->angles.size() < maxTiltFrames)
        {
            watching = t;
            tracking = true;
        }
        // No census copies during a scheduler walk, including the timing interval.
        if (world && t->schedule) return;
        if (s.writer.valid())
        {
            if (s.writer.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            s.drain();
        }
        auto now = Clock::now();
        if (world ? s.world >= 12 : (s.startup >= 5 || s.world)) return;
        if ((!world || s.world) && now < s.next) return;
        const auto w = gViewerWindow->getWindowWidthRaw(), h = gViewerWindow->getWindowHeightRaw();
        if (w <= 0 || h <= 0) return;
        t->sample = Sample{};
        t->meshes.clear();
        t->textures.clear();
        t->sample.tick = s.startup + s.world + 1;
        t->sample.world = world;
        t->sample.width = static_cast<Word>(w);
        t->sample.height = static_cast<Word>(h);
        t->snapshot = snapshot;
        t->gathered = !world;
        current = t;
        owner = true;
        LLView::sDrawObserver = widget;
    }
    catch (...) { fail(current); }
}

Scope::~Scope()
{
    if (tracking)
    {
        activeFrame = nullptr;
        watching = nullptr;
    }
    if (!owner) return;
    LLView::sDrawObserver = nullptr;
    current = nullptr;
}

void Scope::camera(const LLCamera& cam) noexcept
{
    if (!tracking || watching->session.stopped) return;
    watching->lighting = false;
    auto& frame = watching->frame;
    frame = TiltFrame{};
    using Millis = std::chrono::duration<double, std::milli>;
    frame.utcMs = Millis(std::chrono::system_clock::now().time_since_epoch()).count();
    frame.steadyMs = Millis(Clock::now().time_since_epoch()).count();
    if (watching->schedule)
    {
        const auto i=watching->angles.size();
        auto& rows=watching->overlay.rows;
        rows.resize(i+1);
        rows[i]={};
        rows[i].frame=LLFrameTimer::getFrameCount();
        rows[i].measure=watching->complete || !i || frame.steadyMs-watching->angles.front().steadyMs<100000.;
    }
    frame.sample = owner ? watching->sample.tick : 0;
    const auto origin = gAgent.getPosGlobalFromAgent(LLVector3::zero);
    frame.origin = {origin.mdV[0], origin.mdV[1], origin.mdV[2]};
    frame.eye = xyz(cam.getOrigin());
    frame.at = xyz(cam.getAtAxis());
    frame.up = xyz(cam.getUpAxis());
    frame.fov = cam.getView();
    frame.aspect = cam.getAspect();
    frame.nearPlane = cam.getNear();
    frame.farPlane = cam.getFar();
    frame.shadowMethod = LLPipeline::RenderShadowMethod;
    frame.shadowDetail = LLPipeline::RenderShadowDetail;
    activeFrame = &frame;
}

std::ostream* avatarTrace(unsigned& display) noexcept
{
    if (!activeFrame || !watching || !watching->avatar.is_open() || !watching->avatar.good()) return nullptr;
    display = static_cast<unsigned>(watching->angles.size()) + 1;
    return &watching->avatar;
}

std::ostream* wholeTrace(unsigned& display) noexcept
{
    if (!activeFrame || !watching || !watching->whole.is_open() || !watching->whole.good() ||
        gGLManager.mGLVersion<4.59f || (watching->schedule && !watching->overlay.rows.back().measure)) return nullptr;
    display=static_cast<unsigned>(watching->angles.size())+1;
    return &watching->whole;
}

// The reference redraw happens outside this scope. Only count actual live work.
static OverlayTrace::Row* liveRow() noexcept
{
    return activeFrame && watching && watching->complete && watching->overlay.counting
        ? &watching->overlay.rows.back() : nullptr;
}

void pointRepairs(unsigned count,unsigned failed,double ms) noexcept
{
    if (activeFrame && watching && watching->overlay.quality)
    {
        auto& r=watching->overlay.rows.back();
        r.repairs+=count; r.failed+=failed; r.repairMs+=ms;
    }
}

void casterVisits(unsigned lamp,bool point,const LLVOAvatar* const* avatars,unsigned count)
{
    auto* r=liveRow();
    if (!r) return;
    r->visits+=count;
    auto& o=watching->overlay;
    if (!o.quality) return;
    r->peak=std::max(r->peak,count);
    if (point) r->pointVisits+=count;
    for (unsigned i=0;i<count;++i)
    {
        auto key=reinterpret_cast<std::uintptr_t>(avatars[i]);
        o.avatars.insert(key);
        if (o.pairs.emplace(lamp,key).second && point) ++r->pointPairs;
    }
}
void bodyDispatch() noexcept { if (auto* r=liveRow()) ++r->bodies; }
void bodyDraw() noexcept { if (auto* r=liveRow()) ++r->draws; }

void beginOverlay() noexcept
{
    if (activeFrame && watching && watching->schedule) watching->overlay.begin();
}

void endOverlay(const llshadowadmission::Stats& stats) noexcept
{
    if (activeFrame && watching && watching->schedule) watching->overlay.end(stats);
}

void releaseOverlayTimers() noexcept
{
    if (auto* t=configured(); t && t->schedule) t->overlay.release();
}

bool beginLights(const float* viewMatrix, int width, int height, bool pool) noexcept
{
    if (!activeFrame || activeFrame->localMode || width <= 0 || height <= 0) return false;
    auto& frame = *activeFrame;
    const auto projection = get_current_projection(); // CPU copy of gGLProjection
    std::copy_n(viewMatrix, 16, frame.modelview.begin());
    std::copy_n(glm::value_ptr(projection), 16, frame.eyeProjection.begin());
    frame.width = static_cast<Word>(width);
    frame.height = static_cast<Word>(height);
    frame.localMode = pool ? 3u : (frame.shadowDetail > 1 ? 2u : 1u);
    watching->lighting = true;
    return true;
}

void candidate(Path path, const LLDrawable* light, const float* center, float radius, const float* color) noexcept
{
    if (!activeFrame || !watching->lighting) return;
    try { activeFrame->routes.at(static_cast<size_t>(path)).add(watching->token(light), center, radius, color); }
    catch (...) { fail(watching); watching->lighting = false; }
}

void shadowSlot(unsigned index, const LLDrawable* light, const LLDrawable* target, float weight) noexcept
{
    if (!activeFrame || !watching->lighting || activeFrame->localMode != 2 || index >= 2) return;
    try
    {
        activeFrame->selected[index] = watching->token(light);
        activeFrame->target[index] = watching->token(target);
        activeFrame->weight[index] = weight;
    }
    catch (...) { fail(watching); watching->lighting = false; }
}

void tile(bool point, unsigned lamp, unsigned face, unsigned x, unsigned y, unsigned size,
          unsigned drawn, unsigned layer, float fov, float width, float height) noexcept
{
    if (!activeFrame || !watching->lighting || activeFrame->localMode != 3) return;
    (point ? activeFrame->pointTiles : activeFrame->spotTiles).add(lamp, face, x, y, size, drawn, layer);
    if (watching->layouts.is_open())
    {
        try { watching->submitted.add(point, lamp, face, size, fov, width, height); }
        catch (...) { fail(watching); }
    }
}

void endLights() noexcept
{
    if (watching) watching->lighting = false;
}

void cascade(unsigned index, const float* direction, const float* splits,
             const float* viewMatrix, const float* projection, bool reused) noexcept
{
    if (activeFrame) activeFrame->fit(index, direction, splits, viewMatrix, projection, reused);
}

void mainAlpha(bool requested, bool supported, bool attempted, bool drew) noexcept
{
    if (activeFrame) activeFrame->route(requested, supported, attempted, drew);
}

void view(const LLCamera& camera, bool hud) noexcept
{
    if (!current || current->session.stopped) return;
    try
    {
        View v;
        v.camera = static_cast<Word>(LLViewerCamera::sCurCameraID);
        v.flags = static_cast<Word>(hud) | (LLPipeline::sShadowRender << 1) | (LLPipeline::sReflectionRender << 2)
                | (LLPipeline::sImpostorRender << 3) | (LLPipeline::sUnderWaterRender << 4)
                | (LLPipeline::sRenderDeferred << 5) | (current->snapshot << 6)
                | (gCubeSnapshot << 7) | (LLPipeline::sRenderAttachedLights << 8);
        v.eye = xyz(camera.getOrigin());
        v.at = xyz(camera.getAtAxis());
        v.left = xyz(camera.getLeftAxis());
        v.up = xyz(camera.getUpAxis());
        v.fov = camera.getView();
        v.aspect = camera.getAspect();
        v.nearPlane = camera.getNear();
        v.farPlane = camera.getFar();
        for (Word i=1; i<LLPipeline::NUM_RENDER_TYPES; ++i)
            if (gPipeline.hasRenderType(i)) v.mask.push_back(i);
        current->sample.views.push_back(std::move(v));
    }
    catch (...) { fail(current); }
}

void Scope::gather() noexcept
{
    if (!owner || current->session.stopped) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M1 scene extraction");
    try
    {
        auto& s = current->session;
        auto& frame = current->sample;
        const auto origin = gAgent.getPosGlobalFromAgent(LLVector3::zero);
        frame.origin = {origin.mdV[0], origin.mdV[1], origin.mdV[2]};
        std::set<const LLDrawable*> nearby;
        for (const auto& light : gPipeline.mNearbyLights)
            nearby.insert(light.drawable.get());
        // Take the object list, including potential casters outside all camera culls.
        // Resolve links against that census without extending the life of missing parents.
        std::map<LLUUID, LLViewerObject*> census;
        const auto count = gObjectList.getNumObjects();
        for (int i=0; i<count; ++i)
        {
            auto* p = gObjectList.getObject(i);
            if (p && p->getID().notNull() && p->mDrawable.notNull() && !p->mDrawable->isDead())
                census.emplace(p->getID(), p);
        }
        frame.objects.reserve(census.size());
        for (const auto& [id, p] : census)
        {
            auto* d = p->mDrawable.get();
            Object out;
            out.key = s.objects.touch(id, frame.tick);
            out.type = static_cast<Word>(d->getRenderType());
            out.lod = p->getLOD();
            out.visibleStamp = d->getVisible() == static_cast<Word>(LLDrawable::getCurrentFrame());
            out.nearby = nearby.count(d) != 0;
            if (out.type < LLPipeline::NUM_RENDER_TYPES && gPipeline.hasRenderType(out.type)) out.flags |= Enabled;
            if (d->isState(LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE)) out.flags |= Hidden;
            if (d->isNew()) out.flags |= Incomplete;
            if (p->isHUDAttachment()) out.flags |= Hud;
            if (p->isAttachment()) out.flags |= Attached;
            if (d->isState(LLDrawable::RIGGED)) out.flags |= Rigged;
            out.trs = {xyz(p->getRenderPosition()), quat(p->getRenderRotation()), xyz(p->getScale())};
            bounds(out, *d);
            if (auto* avatar = p->asAvatar()) pose(out, *avatar);
            else if (out.flags & (Attached | Rigged))
            {
                auto* parent = p->getAvatar();
                if (parent && census.count(parent->getID()))
                    out.skeleton = s.objects.touch(parent->getID(), frame.tick);
                else out.flags |= PoseUnknown;
            }
            if (auto* volume = d->getVOVolume(); volume && volume->getIsLight())
                emitter(s, out, *volume, gPipeline.mLights.count(d) != 0);
            for (int i=0; i<d->getNumFaces(); ++i)
            {
                if (auto* face = d->getFace(i)) out.faces.push_back(material(s, *p, *face));
                else
                {
                    out.flags |= Incomplete;
                    // Mesh parts retain the original drawable face index.
                    if (s.geometry) out.faces.emplace_back();
                }
            }
            frame.objects.push_back(std::move(out));
        }
        if (s.geometry) gatherMeshes(*current,census);
        current->gathered = true;
    }
    catch (...) { fail(current); }
}

void Scope::finish() noexcept
{
    if (tracking && activeFrame)
    {
        activeFrame->doneMs = std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
        try
        {
            if (!watching->session.stopped)
            {
                watching->angles.push_back(*activeFrame);
                if (watching->layouts.is_open())
                    watching->submitted.flush(watching->layouts, Word(watching->angles.size()), *activeFrame);
            }
        }
        catch (...) { fail(watching); }
        activeFrame = nullptr;
    }
    if (!owner || !current->gathered || current->session.stopped) return;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("M1 publish sample");
    auto& t = *current;
    auto& s = t.session;
    try
    {
        // At most one immutable sample in flight. No waits on the frame path.
        auto dest = s.folder / (std::to_string(t.sample.tick)+".m1");
        if (t.sample.world) ++s.world;
        else ++s.startup;
        if (s.geometry && s.world==12) stopSwatches();
        s.next = Clock::now() + std::chrono::seconds((s.geometry && s.world) || s.world>4 ? 10 : 2);
        s.writer = std::async(std::launch::async, [dest, sample = std::move(t.sample),
                              geometry=s.geometry, meshes=std::move(t.meshes),
                              textures=std::move(t.textures)]() mutable {
            const auto tick=sample.tick;
            auto bytes = encode(std::move(sample), 1);
            auto temp = dest;
            temp += ".partial";
            std::ofstream file;
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.open(temp, std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            file.close();
            if (geometry)
            {
                auto companion=dest;
                companion+="g";
                auto staging=companion;
                staging+=".partial";
                file.open(staging,std::ios::binary);
                writeMeshes(file,tick,bytes,std::move(meshes),textures);
                file.close();
                fs::rename(staging,companion);
            }
            // The census rename commits the pair. A partial write cannot
            // appear as a complete sample to a concurrent local reader.
            fs::rename(temp, dest);
        });
        LLView::sDrawObserver = nullptr;
        owner = false;
        current = nullptr;
    }
    catch (...) { fail(current); }
}

void stop() noexcept
{
    try
    {
        if (auto* t = configured())
        {
            t->session.stopped = true;
            if (t->schedule) t->overlay.save(t->session.folder,t->angles.size(),t->complete);
            if (t->session.geometry) stopSwatches();
            if (t->whole.is_open())
            {
                drainAvatarLights();
                t->whole.close();
            }
            if (t->avatar.is_open())
            {
                drainAvatarLights();
                t->avatar.close();
            }
            if (t->layouts.is_open()) t->layouts.close();
            t->session.drain();
            if (!t->angles.empty())
            {
                // This stream is private and bounded. No per-frame filesystem work.
                const auto temp = t->session.folder / "angles.partial";
                std::ofstream file;
                file.exceptions(std::ios::failbit | std::ios::badbit);
                file.open(temp, std::ios::binary);
                Encoder e;
                tiltHeader(e, t->angles.size());
                for (const auto& frame : t->angles)
                {
                    frame.emit(e);
                    file.write(reinterpret_cast<const char*>(e.bytes.data()), static_cast<std::streamsize>(e.bytes.size()));
                    e.bytes.clear();
                }
                file.close();
                fs::rename(temp, t->session.folder / "angles.bin");
                t->angles.clear();
            }
        }
    }
    catch (...) { fail(nullptr); }
}
} // namespace render_extract
