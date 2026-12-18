// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "recorder.h"
#include "scene.h"

#include "../llagent.h"
#include "llavatarjoint.h"
#include "../lldrawable.h"
#include "../llface.h"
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

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

extern bool gCubeSnapshot;

namespace render_extract
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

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

struct Trace
{
    Session session;
    Sample sample;
    bool snapshot = false;
    bool gathered = false;
};

thread_local Trace* current = nullptr; // non-owning, only between scope enter/leave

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
        return t;
    }();
    return trace.get();
}

void fail(Trace* t) noexcept
{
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
    if (partition && source->getEntry() && !source->isNew() && !source->isDead())
    {
        const auto* ext = source->getSpatialExtents();
        bool valid = true;
        for (int i=0; i<3; ++i)
        {
            out.low[i] = ext[0].getF32ptr()[i];
            out.high[i] = ext[1].getF32ptr()[i];
            valid &= std::isfinite(out.low[i]) && std::isfinite(out.high[i]) && out.low[i] <= out.high[i];
        }
        if (valid) return;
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
} // namespace

Scope::Scope(bool world, bool snapshot) noexcept
{
    if (current) return;
    try
    {
        Trace* t = configured();
        if (!t || t->session.stopped || !gViewerWindow) return;
        auto& s = t->session;
        if (s.writer.valid())
        {
            if (s.writer.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            s.drain();
        }
        auto now = Clock::now();
        if (world && LLStartUp::getStartupState() != STATE_STARTED) return;
        if (world ? s.world >= 12 : (s.startup >= 5 || s.world)) return;
        if ((!world || s.world) && now < s.next) return;
        const auto w = gViewerWindow->getWindowWidthRaw(), h = gViewerWindow->getWindowHeightRaw();
        if (w <= 0 || h <= 0) return;
        t->sample = Sample{};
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
    if (!owner) return;
    LLView::sDrawObserver = nullptr;
    current = nullptr;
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
                else out.flags |= Incomplete;
            }
            frame.objects.push_back(std::move(out));
        }
        current->gathered = true;
    }
    catch (...) { fail(current); }
}

void Scope::finish() noexcept
{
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
        s.next = Clock::now() + std::chrono::seconds(s.world > 4 ? 10 : 2);
        s.writer = std::async(std::launch::async, [dest, sample = std::move(t.sample)]() mutable {
            auto bytes = encode(std::move(sample), 1);
            auto temp = dest;
            temp += ".partial";
            std::ofstream file;
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.open(temp, std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            file.close();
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
            t->session.drain();
        }
    }
    catch (...) { fail(nullptr); }
}
} // namespace render_extract
