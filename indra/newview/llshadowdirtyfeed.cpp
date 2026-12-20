/**
 * @file llshadowdirtyfeed.cpp
 * @brief What changed in the scene, as boxes with a cause, for the shadow caches (projector tiles now, point-light faces later)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, version 3 of the License or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE and
 * NOTICE.md in the source tree.
 */

#include "llviewerprecompiledheaders.h"

#include "llshadowdirtyfeed.h"
#include "llshadowbridge.h"

#include <algorithm>

#include "lldrawable.h"
#include "llgltfmaterial.h"
#include "llmaterial.h"
#include "lltextureentry.h"
#include "llspatialpartition.h"
#include "llthread.h"
#include "llviewerobject.h"
#include "llviewerobjectlist.h"
#include "llviewertexture.h"
#include "llvovolume.h"
#include "pipeline.h"
#include "llshadowmotion.h"
#include "llshadowseatstate.h"
#include "llshadowdemandmode.h"
#include "llproxyapi.h"

using namespace llprojectorpool;

// the rule's constants are the viewer's own flags (the unit test checks the rule with these values)
static_assert(kRebuildVolume == LLDrawable::REBUILD_VOLUME && kRebuildTcoord == LLDrawable::REBUILD_TCOORD &&
              kRebuildColor == LLDrawable::REBUILD_COLOR && kRebuildPosition == LLDrawable::REBUILD_POSITION &&
              kRebuildRigged == LLDrawable::REBUILD_RIGGED && kRebuildGeometry == LLDrawable::REBUILD_GEOMETRY &&
              kRebuildAll == LLDrawable::REBUILD_ALL, "llprojectorpool's rebuild flags are LLDrawable's");

namespace
{
    // All of this is main-thread state; the one thing another thread may touch is sOffThread (an atomic flag).
    DirtyList sList;
    llshadowmotion::Journal<LLUUID> sMotion;
    struct MotionTotals
    {
        U32 frames=0, ordinary=0, ordinaryStable=0, largeStable=0, capacity=0, rejected=0;
        U32 failed[size_t(llshadowmotion::Check::Count)]{};
        void add(const llshadowmotion::Sample& s)
        {
            ordinary+=s.ordinary;
            ordinaryStable+=s.ordinaryStable;
            largeStable+=s.largeStable;
            capacity+=s.capacity;
            rejected+=s.paired-s.inspected-s.capacity;
            if (++frames==64)
            {
                LL_INFOS("ProjectorShadows") << "FixedGuardV1 frames=" << frames
                    << " ordinary=" << ordinary << " ordinaryStable=" << ordinaryStable
                    << " largeStable=" << largeStable << " capacity=" << capacity
                    << " rejected=" << rejected
                    << " owner=" << failed[size_t(llshadowmotion::Check::Owner)]
                    << " membership=" << failed[size_t(llshadowmotion::Check::Membership)]
                    << " rigid=" << failed[size_t(llshadowmotion::Check::Rigid)]
                    << " special=" << failed[size_t(llshadowmotion::Check::Special)]
                    << " geometry=" << failed[size_t(llshadowmotion::Check::Geometry)]
                    << " material=" << failed[size_t(llshadowmotion::Check::Material)]
                    << " stream=" << failed[size_t(llshadowmotion::Check::Stream)]
                    << " size=" << failed[size_t(llshadowmotion::Check::Size)] << LL_ENDL;
                *this={};
            }
        }
    } sMotionTotals;
    bool sValidateMotion = false;
    bool sDemandMotion = false;
    const std::vector<DirtyBox>* sApplied = nullptr;
    U32 sAppliedFrame = 0;
    bool sHaveFrame = false;
    U32 sShifts = 0; // agent-space shifts seen (main thread)
    std::atomic<bool> sOffThread{ false };
    bool sForced = false;
    Cause sForcedCause = Cause::Other;
    // the roots of the lamps each pool holds tiles for (compared, never dereferenced): one list per owner and their sorted union,
    // which is what the hooks test
    llprojectorpool::OwnerLists<const LLViewerObject*> sLampRoots;

    inline U32 owner_index(LLShadowDirtyFeed::Owner owner)
    {
        return owner == LLShadowDirtyFeed::Owner::Projectors ? 0u : 1u;
    }
    std::atomic<U32> sMoverObjects{ 0 };           // objects flagged as movers since the feed started (the bit is sticky)

    Aabb to_aabb(const LLVector4a* ext)
    {
        Aabb b;
        for (int i = 0; i < 3; ++i)
        {
            b.lo[i] = ext[0].getF32ptr()[i];
            b.hi[i] = ext[1].getF32ptr()[i];
        }
        return b;
    }

    // the drawable types whose changes dirty a lamp's tile: prims and trees (the shadow render-type mask also lists avatars, the
    // dynamic layer, and water, which casts nothing). Grass and terrain are left out on purpose: their geometry follows the
    // camera's distance (the grass blade count in LLVOGrass::updateGeometry, the terrain patch's render stride in
    // LLSurfacePatch::updateVisibility), so counting them would redraw tiles as the camera moves. A tile keeps the grass and
    // the terrain it was drawn with (a known limit: a terraform or a grass patch edit shows in a tile when something else
    // redraws it; doc/shadows/projector-shadow-pool.md).
    bool casting_type(LLDrawable* drawable)
    {
        const S32 type = drawable->getRenderType();
        return type == LLPipeline::RENDER_TYPE_VOLUME || type == LLPipeline::RENDER_TYPE_TREE;
    }

    // a face whose silhouette in a shadow depends on its texture, material or UVs: blended, alpha-masked or carrying an alpha
    // channel. An opaque face's texture never shows in a depth tile, so its changes (and its animated textures) are not counted.
    bool alpha_face(LLVOVolume* volume, U8 face)
    {
        const LLTextureEntry* te = volume->getTE(face);
        if (!te)
        {
            return false;
        }
        if (te->getColor().mV[VALPHA] < 0.999f)
        {
            return true;
        }
        const LLMaterialPtr material = te->getMaterialParams();
        if (material.notNull())
        {
            const U8 mode = material->getDiffuseAlphaMode();
            if (mode == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND || mode == LLMaterial::DIFFUSE_ALPHA_MODE_MASK)
            {
                return true;
            }
            // NONE and EMISSIVE never go to the alpha pool and never mask (LLPipeline::getPoolTypeFromTE: only the face's own
            // alpha counts, tested above), so the shadow pass draws the face opaque whatever its texture carries
            if (mode == LLMaterial::DIFFUSE_ALPHA_MODE_NONE || mode == LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE)
            {
                return false;
            }
        }
        // setNumTEs can notify us while later faces still await their overrides.
        // Keep the tile dirty until we know the resolved silhouette.
        if (!te->isGLTFRenderMaterialReady())
        {
            return true;
        }
        const LLGLTFMaterial* gltf = te->getGLTFRenderMaterial();
        if (gltf && gltf->mAlphaMode != LLGLTFMaterial::ALPHA_MODE_OPAQUE)
        {
            return true;
        }
        const LLViewerTexture* image = volume->getTEImage(face);
        return image && (image->getComponents() == 4 || image->getComponents() == 2); // not yet loaded: unknown, counted when it finishes (LLFace::dirtyTexture)
    }

    bool anyAlphaFace(LLVOVolume* volume)
    {
        const U8 faces = volume->getNumTEs();
        for (U8 i = 0; i < faces; ++i)
        {
            if (alpha_face(volume, i))
            {
                return true;
            }
        }
        return false;
    }

    // Stores `now` in the object's POOL_ALPHA_FACE bit and returns what it held. `known` says whether the bit had been written
    // since tracking last started (POOL_ALPHA_KNOWN; setTracking clears it on every object when tracking switches on): an object
    // that predates tracking has an unknown "was", which texturedDirties treats as possibly alpha. Main thread only.
    bool swapAlphaBit(LLVOVolume* volume, bool now, bool& known)
    {
        const U8 flags = volume->mPoolFlags;
        known = (flags & LLViewerObject::POOL_ALPHA_KNOWN) != 0;
        const bool was = (flags & LLViewerObject::POOL_ALPHA_FACE) != 0;
        volume->mPoolFlags = (U8)((flags | LLViewerObject::POOL_ALPHA_KNOWN) & ~LLViewerObject::POOL_ALPHA_FACE);
        if (now)
        {
            volume->mPoolFlags |= LLViewerObject::POOL_ALPHA_FACE;
        }
        return was;
    }
}

std::atomic<U32> LLShadowDirtyFeed::sTracking{ 0 };

const llshadowmotion::Sample& llshadowmotion::applied()
{
    return sMotion.sample;
}

LLShadowDirtyFeed::CauseScope::CauseScope(Cause cause) : mHad(sForced), mPrev(sForcedCause)
{
    sForced = true;
    sForcedCause = cause;
}

LLShadowDirtyFeed::CauseScope::~CauseScope()
{
    sForced = mHad;
    sForcedCause = mPrev;
}

// static
void LLShadowDirtyFeed::setTracking(Owner owner, bool on, bool sparse)
{
    if (!on_main_thread())
    {
        return; // the owners are main-thread caches; nothing changes off it
    }
    if (owner==Owner::Projectors)
    {
        if (sValidateMotion && !(on && sparse))
        {
            sMotion.cancel(sList);
            sMotionTotals={};
        }
        sValidateMotion=on && sparse;
        sDemandMotion=sValidateMotion && (llshadowdemand::viewer() || llproxy::enabled());
    }
    const U32 bit = static_cast<U32>(owner);
    const U32 was = sTracking.load(std::memory_order_relaxed);
    const U32 now = llprojectorpool::ownerMaskAfter(was, bit, on);
    sTracking.store(now, std::memory_order_relaxed);
    const llprojectorpool::OwnerEdge edge = llprojectorpool::ownerEdge(was, now);
    if (!on)
    {
        sLampRoots.clear(owner_index(owner));
        if (edge == llprojectorpool::OwnerEdge::Last)
        {
            reset(); // the last owner is gone: nobody reads the pending boxes
        }
    }
    else if (edge == llprojectorpool::OwnerEdge::First)
    {
        // the alpha bits are only kept while tracking: forget them all, so the first change of each object after this pushes
        // once (conservatively) and then knows. A walk over the object list, once per switch-on of the first owner (a second
        // owner joins bits that were written for the first, which hold for any reader).
        const S32 count = gObjectList.getNumObjects();
        for (S32 i = 0; i < count; ++i)
        {
            if (LLViewerObject* object = gObjectList.getObject(i))
            {
                object->mPoolFlags &= (U8)~LLViewerObject::POOL_ALPHA_KNOWN;
            }
        }
    }
}

// static
const std::vector<DirtyBox>& LLShadowDirtyFeed::beginFrame(U32 frame)
{
    static const std::vector<DirtyBox> none;
    if (!on_main_thread())
    {
        return none;
    }
    if (!sHaveFrame || sAppliedFrame != frame)
    {
        if (sOffThread.exchange(false))
        {
            sMotion.cancel(sList);
            sList.pushEverything(); // a hook ran off the main thread: whatever it changed is unknown
        }
        sMotion.finish(sList,[](const auto& id,const auto* root,auto& bytes,auto& bounds,bool ordinary) {
            llshadowmotion::Check check{};
            const bool ok=llshadowmotion::snapshot(id,root,bytes,bounds,ordinary,check);
            if (ok && !sDemandMotion && bytes.size()>65536)
            {
                ++sMotionTotals.failed[size_t(llshadowmotion::Check::Size)];
                return false;
            }
            if (!ok) ++sMotionTotals.failed[size_t(check)];
            return ok;
        });
        if (sValidateMotion) sMotionTotals.add(sMotion.sample);
        sApplied = &sList.swapForApply();
        sAppliedFrame = frame;
        sHaveFrame = true;
    }
    return sApplied ? *sApplied : none;
}

// static
bool LLShadowDirtyFeed::everything()
{
    return sHaveFrame && sList.everything();
}

// static
void LLShadowDirtyFeed::reset()
{
    sMotion.reset();
    sMotionTotals={};
    sList.clear();
    sApplied = nullptr;
    sHaveFrame = false;
    sOffThread.store(false);
    sLampRoots.clearAll();
}

// static
void LLShadowDirtyFeed::push(const Aabb& box, Cause cause, Source source)
{
    sList.push(box, sForced ? sForcedCause : cause, source);
}

// static
ObjectFlags LLShadowDirtyFeed::flagsOf(const LLViewerObject* object)
{
    ObjectFlags f;
    if (object)
    {
        f.physical = object->flagUsePhysics();
        f.mover = (object->mPoolFlags & LLViewerObject::POOL_MOVER) != 0;
    }
    return f;
}

// static
bool LLShadowDirtyFeed::extentsOf(LLDrawable* drawable, Aabb& out)
{
    if (!drawable)
    {
        return false;
    }
    // inside a bridge (an active linkset) the drawable's own extents are in the bridge's space: the bridge's are agent space
    if (!drawable->isSpatialBridge())
    {
        LLSpatialGroup* group = drawable->getSpatialGroup();
        LLSpatialPartition* part = group ? group->getSpatialPartition() : nullptr;
        LLSpatialBridge* bridge = part ? part->asBridge() : nullptr;
        if (bridge)
        {
            drawable = bridge;
        }
    }
    if (!drawable->getEntry())
    {
        return false; // never put into an octree: no extents
    }
    const LLVector4a* ext = drawable->getSpatialExtents();
    if (!ext)
    {
        return false;
    }
    out = to_aabb(ext);
    // a drawable whose extents were never computed has the empty box at the origin: it says nothing about where it is
    bool empty = true;
    for (int i = 0; i < 3; ++i)
    {
        empty = empty && out.lo[i] == 0.f && out.hi[i] == 0.f;
    }
    return !empty;
}

// static
bool LLShadowDirtyFeed::skipped(LLDrawable* drawable, LLViewerObject* object)
{
    if (!object || !casting_type(drawable))
    {
        return true;
    }
    // the dynamic layer, worn things, HUD, animated objects: not fixed casters
    if (object->isAvatar() || object->isAttachment() || object->isHUDAttachment() || object->isAnimatedObject() || object->getAvatar())
    {
        return true;
    }
    // flexible prims and client-spun parts change every frame without a message: they cast with the pose of the last render
    if (object->isFlexible() || !object->getAngularVelocity().isExactlyZero())
    {
        return true;
    }
    LLViewerObject* root = object->getRootEdit();
    if (!root)
    {
        root = object;
    }
    const ObjectFlags of = flagsOf(object), rf = flagsOf(root);
    // The same rule as the tile's cull (bridgeCasts): a mover or physical linkset is out of the fixed layer only while it is
    // active (bridged); at rest it is drawn like any fixed caster, and its changes push.
    const auto* owner = llshadowbridge::activityOwner(drawable, object, root);
    if (!owner) return false; // unknown bridge, keep the extent and the last known state
    const bool active = owner->isActive();
    const bool lamp = sLampRoots.contains(static_cast<const LLViewerObject*>(root));
    const bool prior = (object->mPoolFlags & LLViewerObject::POOL_ACTIVE) != 0;
    bool next = prior;
    const bool skip = llshadowbridge::skip(of, rf, active, lamp, next);
    if (next != prior)
    {
        if (next) object->mPoolFlags |= LLViewerObject::POOL_ACTIVE;
        else object->mPoolFlags &= (U8)~LLViewerObject::POOL_ACTIVE;
    }
    return skip;
}

// static
void LLShadowDirtyFeed::setLampRoots(Owner owner, std::vector<const LLViewerObject*>& roots)
{
    if (!on_main_thread())
    {
        return;
    }
    sLampRoots.set(owner_index(owner), roots); // sorted and de-duplicated; the union is rebuilt only when this owner's list changed
}

// static
U32 LLShadowDirtyFeed::shifts()
{
    return sShifts;
}

// static
U32 LLShadowDirtyFeed::moverObjects()
{
    return sMoverObjects.load(std::memory_order_relaxed);
}

// static
void LLShadowDirtyFeed::noteDrawable(LLDrawable* drawable, Cause cause, Source source)
{
    if (!tracking() || !drawable)
    {
        return;
    }
    if (!on_main_thread())
    {
        sOffThread.store(true);
        return;
    }
    LLViewerObject* object = drawable->getVObj();
    LLVOVolume* volume = drawable->getVOVolume();
    if (skipped(drawable, object))
    {
        if (volume)
        {
            volume->mPoolFlags &= (U8)~LLViewerObject::POOL_ALPHA_KNOWN; // not kept for objects out of the fixed layer
        }
        return;
    }
    if (volume)
    {
        bool known;
        swapAlphaBit(volume, anyAlphaFace(volume), known); // keep the "had an alpha face" bit current at every rebuild, put and edit
    }
    if (sValidateMotion && !sForced && cause==Cause::Edit &&
        (source==Source::Move || (source==Source::Partition && drawable->isSpatialBridge())))
    {
        LLViewerObject* root=object->getRootEdit();
        Aabb old;
        if (root && !root->isDead() && !sLampRoots.contains(root) &&
            (!drawable->isSpatialBridge() ||
             (root==object && root->mDrawable && root->mDrawable->getSpatialBridge()==drawable)) &&
            extentsOf(drawable,old) &&
            sMotion.defer(root->getID(),root,old,source,drawable->isSpatialBridge(),
                          llshadowmotion::SeatScope::forced==root,llshadowmotion::ParentScope::fromAvatar,
                          sDemandMotion && source==Source::Move && drawable->isSpatialBridge() &&
                          !llshadowmotion::SeatScope::forced && !llshadowmotion::ParentScope::fromAvatar))
            return;
    }
    pushExtents(drawable, cause, source);
}

// static
void LLShadowDirtyFeed::pushExtents(LLDrawable* drawable, Cause cause, Source source)
{
    Aabb box;
    if (extentsOf(drawable, box))
    {
        push(box, cause, source);
    }
}

// static
void LLShadowDirtyFeed::noteRebuild(LLDrawable* drawable, U32 rebuild_flag)
{
    if (!tracking())
    {
        return;
    }
    if (rebuildDirties(rebuild_flag))
    {
        noteDrawable(drawable, Cause::Edit, Source::Rebuild);
    }
}

// static
void LLShadowDirtyFeed::noteMeshLoaded(LLVOVolume* volume)
{
    if (!tracking() || !volume || !on_main_thread())
    {
        return;
    }
    volume->mPoolFlags |= LLViewerObject::POOL_MESH_LOADED;
    if (volume->mDrawable.notNull())
    {
        noteDrawable(volume->mDrawable.get(), Cause::Edit, Source::Mesh);
    }
}

// static
bool LLShadowDirtyFeed::meshLoaded(const LLDrawable* drawable)
{
    const LLViewerObject* object = drawable ? drawable->getVObj() : nullptr;
    return object && (object->mPoolFlags & LLViewerObject::POOL_MESH_LOADED) != 0;
}

// static
void LLShadowDirtyFeed::clearMeshLoaded(const LLDrawable* drawable)
{
    LLViewerObject* object = drawable ? const_cast<LLDrawable*>(drawable)->getVObj().get() : nullptr;
    if (object)
    {
        object->mPoolFlags &= ~LLViewerObject::POOL_MESH_LOADED;
    }
}

// static
void LLShadowDirtyFeed::noteTextured(LLDrawable* drawable)
{
    if (!tracking() || !drawable || !on_main_thread())
    {
        return;
    }
    LLVOVolume* volume = drawable->getVOVolume();
    if (!volume)
    {
        return;
    }
    // Callers differ: some run before the change is applied (LLVOVolume::setTEColor), most after. So the prim's state at this
    // call may be the old one or the new one; the stored bit is what the feed last saw. The tile is stale if either had an
    // alpha face (a face turned opaque closes a hole the cached tile still has).
    if (skipped(drawable, volume))
    {
        volume->mPoolFlags &= (U8)~LLViewerObject::POOL_ALPHA_KNOWN;
        return;
    }
    const bool now = anyAlphaFace(volume);
    bool known;
    const bool was = swapAlphaBit(volume, now, known);
    if (texturedDirties(was, now, known))
    {
        pushExtents(drawable, Cause::Edit, Source::Texture);
    }
}

// static
void LLShadowDirtyFeed::noteShift(const LLVector3& offset)
{
    if (!tracking())
    {
        return;
    }
    if (!on_main_thread())
    {
        sOffThread.store(true);
        return;
    }
    // Boxes pushed after this call in the same shift would be in the wrong space for the drawables not yet shifted. The only
    // hook LLDrawable::shiftPos fires is the REBUILD_ALL of a static drawable that is not a prim, a tree or terrain (grass),
    // and grass is not a casting type (casting_type), so none follows for the types that count.
    ++sShifts;
    sMotion.cancel(sList);
    sList.translatePending(offset.mV[VX], offset.mV[VY], offset.mV[VZ]);
}

// static
bool LLShadowDirtyFeed::bridgeCasts(const LLDrawable* bridge_root, const LLDrawable* lights_drawable)
{
    const LLViewerObject* root = bridge_root ? bridge_root->getVObj() : nullptr;
    if (!root)
    {
        return true;
    }
    // only the active linksets of fixed things: an avatar's attachments and animesh are the dynamic layer's
    if (root->isAttachment() || root->isHUDAttachment() || root->isAnimatedObject() || root->isAvatar())
    {
        return true;
    }
    bool lights_own = false;
    if (lights_drawable)
    {
        const LLViewerObject* lamp = lights_drawable->getVObj();
        const LLViewerObject* lamp_root = lamp ? lamp->getRootEdit() : nullptr;
        lights_own = lamp_root && lamp_root == root;
    }
    return castsFixed(flagsOf(root), lights_own);
}

// static
void LLShadowDirtyFeed::noteServerUpdate(LLViewerObject* object, bool pos_changed, bool rot_changed, bool velocity, bool omega)
{
    if (!object || object->isAvatar() || !on_main_thread())
    {
        return;
    }
    const bool created_seen = (object->mPoolFlags & LLViewerObject::POOL_CREATED_SEEN) != 0;
    object->mPoolFlags |= LLViewerObject::POOL_CREATED_SEEN;

    ObjectFlags before;
    before.physical = (object->mPoolFlags & LLViewerObject::POOL_PHYSICAL) != 0;
    before.mover = (object->mPoolFlags & LLViewerObject::POOL_MOVER) != 0;

    ServerUpdate u;
    u.created_seen = created_seen;
    u.selected = object->isSelected();
    u.pos_changed = pos_changed;
    u.rot_changed = rot_changed;
    u.velocity = velocity;
    u.omega = omega;
    u.is_root = object->isRootEdit();

    ObjectFlags after = before;
    after.physical = object->flagUsePhysics();
    after.mover = before.mover || becomesMover(u);
    if (after.physical)
    {
        object->mPoolFlags |= LLViewerObject::POOL_PHYSICAL;
    }
    else
    {
        object->mPoolFlags &= ~LLViewerObject::POOL_PHYSICAL;
    }
    if (after.mover)
    {
        if (!before.mover)
        {
            sMoverObjects.fetch_add(1, std::memory_order_relaxed);
        }
        object->mPoolFlags |= LLViewerObject::POOL_MOVER;
    }

    // the transition: the object leaves (or enters) the fixed layer, so the tiles that hold it are drawn once more. The extents
    // pushed are where it was drawn: this runs before the drawable's own move is applied.
    if (layerTransition(before, after) && tracking())
    {
        LLDrawable* drawable = object->mDrawable.get();
        if (drawable && casting_type(drawable))
        {
            // a root with a bridge is drawn from the bridge: its extents are the linkset's
            LLDrawable* source = drawable->getSpatialBridge() ? static_cast<LLDrawable*>(drawable->getSpatialBridge()) : drawable;
            Aabb box;
            if (extentsOf(source, box))
            {
                push(box, Cause::Mover, Source::Server);
            }
        }
    }
}
