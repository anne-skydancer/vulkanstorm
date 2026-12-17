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

#include <algorithm>
#include <unordered_map>

#include "lldrawable.h"
#include "llgltfmaterial.h"
#include "llmaterial.h"
#include "lltextureentry.h"
#include "llspatialpartition.h"
#include "llthread.h"
#include "lltimer.h"
#include "llviewerobject.h"
#include "llviewerobjectlist.h"
#include "llviewertexture.h"
#include "llvovolume.h"
#include "pipeline.h"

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
    DirtyList sMovers; // where the movers moved (Cause::Edit: the one being edited, else Cause::Mover); read by the live layer
    const std::vector<DirtyBox>* sMoversApplied = nullptr;
    // the movers: the linksets whose root moved within kMoverRestSeconds, by root object (compared, never dereferenced), with the time
    // of the last move and the linkset's last box (agent space). Main thread only.
    struct MoverState
    {
        F64 last = 0.0;
        Aabb box;
    };
    std::unordered_map<const LLViewerObject*, MoverState> sMoving;
    const std::vector<DirtyBox>* sApplied = nullptr;
    U32 sAppliedFrame = 0;
    bool sHaveFrame = false;
    U32 sShifts = 0; // agent-space shifts seen (main thread)
    U64 sMoverExpired = 0;  // rested movers released (main thread)
    U64 sMoverDeferred = 0; // rested movers held back a frame by the per-frame cap (main thread)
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

    // the linksets the live layer owns or leaves alone: worn things and animesh are the avatars' (the dynamic layer's own rules)
    bool isWornOrAnimated(const LLViewerObject* root)
    {
        return root->isAttachment() || root->isHUDAttachment() || root->isAnimatedObject() || root->isAvatar();
    }

    // the lamp whose tile is being drawn owns this linkset: the fixture, in the fixed layer whatever its state
    bool isLampsOwn(const LLViewerObject* root, const LLDrawable* lights_drawable)
    {
        const LLViewerObject* lamp = lights_drawable ? lights_drawable->getVObj() : nullptr;
        const LLViewerObject* lamp_root = lamp ? lamp->getRootEdit() : nullptr;
        return lamp_root && lamp_root == root;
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
void LLShadowDirtyFeed::setTracking(Owner owner, bool on)
{
    if (!on_main_thread())
    {
        return; // the owners are main-thread caches; nothing changes off it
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
            sList.pushEverything(); // a hook ran off the main thread: whatever it changed is unknown
            sMovers.pushEverything();
        }
        // the movers that rested: the fixed layer draws them again, so the tiles that lack them go stale once
        const F64 now = LLTimer::getTotalSeconds();
        // (at most kMoverExpiriesPerFrame a frame: the rest wait for the next one)
        U32 expired = 0;
        for (auto it = sMoving.begin(); it != sMoving.end();)
        {
            if (moverRested(now, it->second.last))
            {
                if (expired >= kMoverExpiriesPerFrame)
                {
                    ++sMoverDeferred;
                    ++it;
                    continue;
                }
                ++expired;
                ++sMoverExpired;
                sList.push(it->second.box, Cause::Edit);
                it = sMoving.erase(it);
            }
            else
            {
                ++it;
            }
        }
        sApplied = &sList.swapForApply();
        sMoversApplied = &sMovers.swapForApply();
        sAppliedFrame = frame;
        sHaveFrame = true;
    }
    return sApplied ? *sApplied : none;
}

// static
const std::vector<DirtyBox>& LLShadowDirtyFeed::moverBoxes()
{
    static const std::vector<DirtyBox> none;
    return sHaveFrame && sMoversApplied ? *sMoversApplied : none;
}

// static
bool LLShadowDirtyFeed::moversEverything()
{
    return sHaveFrame && sMovers.everything();
}

// static
bool LLShadowDirtyFeed::everything()
{
    return sHaveFrame && sList.everything();
}

// static
void LLShadowDirtyFeed::reset()
{
    sList.clear();
    sMovers.clear();
    sMoving.clear();
    sApplied = nullptr;
    sMoversApplied = nullptr;
    sHaveFrame = false;
    sOffThread.store(false);
    sLampRoots.clearAll();
}

// static
void LLShadowDirtyFeed::push(const Aabb& box, Cause cause)
{
    sList.push(box, sForced ? sForcedCause : cause);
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
LLShadowDirtyFeed::Rule LLShadowDirtyFeed::ruleFor(LLDrawable* drawable, LLViewerObject* object)
{
    if (!object || !casting_type(drawable))
    {
        return Rule::NotCaster;
    }
    // the dynamic layer, worn things, HUD, animated objects: not fixed casters
    if (object->isAvatar() || object->isAttachment() || object->isHUDAttachment() || object->isAnimatedObject() || object->getAvatar())
    {
        return Rule::NotCaster;
    }
    // flexible prims and client-spun parts change every frame without a message: they cast with the pose of the last render
    if (object->isFlexible() || !object->getAngularVelocity().isExactlyZero())
    {
        return Rule::NotCaster;
    }
    // A hook may fire on the linkset's bridge drawable: it shares the root's viewer object, so everything is keyed by the root object.
    LLViewerObject* root = object->getRootEdit();
    if (!root)
    {
        root = object;
    }
    if (sLampRoots.contains(static_cast<const LLViewerObject*>(root)))
    {
        return Rule::Fixed; // the lamp's own linkset is the fixture: in the fixed layer whatever it does
    }
    // A root already in the mover list stays a mover until it has rested. Otherwise only real motion promotes it: the hook's object
    // or the root carries LLXform::MOVED (set by a move, cleared when the drawable's move update ends). isActive() ("moved once,
    // ever") and being a bridge do not count: a rested linkset's rebuild hooks (the LOD pin's forceLOD, a mesh load, a shape edit,
    // the partition move) are ordinary edits of a fixed caster, not a new move.
    const bool moving = sMoving.count(root) != 0 || object->isChanged(LLXform::MOVED) || root->isChanged(LLXform::MOVED);
    return moving ? Rule::Mover : Rule::Fixed;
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
U64 LLShadowDirtyFeed::moverExpired()
{
    return sMoverExpired;
}

// static
U64 LLShadowDirtyFeed::moverExpiryDeferred()
{
    return sMoverDeferred;
}

// static
U32 LLShadowDirtyFeed::shifts()
{
    return sShifts;
}

// static
void LLShadowDirtyFeed::noteMoved(LLDrawable* drawable, LLViewerObject* object)
{
    Aabb box;
    if (!extentsOf(drawable, box))
    {
        return;
    }
    const LLViewerObject* root = object->getRootEdit();
    if (!root)
    {
        root = object;
    }
    // the edge where the linkset becomes a mover: the tiles that hold its old shadow go stale once, as the ghost (a mover box
    // wins the cause of a tile another box of the frame hit first)
    MoverState& state = sMoving[root];
    const bool becomes = state.last == 0.0;
    state.last = LLTimer::getTotalSeconds();
    state.box = box;
    if (becomes)
    {
        sList.push(box, Cause::Mover); // not push(): a CauseScope (the LOD pin's) must not turn the ghost into another cause
    }
    sMovers.push(box, object->isSelected() || root->isSelected() ? Cause::Edit : Cause::Mover);
}

// static
void LLShadowDirtyFeed::noteDrawable(LLDrawable* drawable, Cause cause)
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
    const Rule rule = ruleFor(drawable, object);
    if (rule == Rule::NotCaster || rule == Rule::Mover)
    {
        if (volume)
        {
            volume->mPoolFlags &= (U8)~LLViewerObject::POOL_ALPHA_KNOWN; // not kept for objects out of the fixed layer
        }
        if (rule == Rule::Mover)
        {
            noteMoved(drawable, object);
        }
        return;
    }
    if (volume)
    {
        bool known;
        swapAlphaBit(volume, anyAlphaFace(volume), known); // keep the "had an alpha face" bit current at every rebuild, put and edit
    }
    pushExtents(drawable, cause);
}

// static
void LLShadowDirtyFeed::pushExtents(LLDrawable* drawable, Cause cause)
{
    Aabb box;
    if (extentsOf(drawable, box))
    {
        push(box, cause);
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
        noteDrawable(drawable, Cause::Edit);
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
        noteDrawable(volume->mDrawable.get(), Cause::Edit);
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
    const Rule rule = ruleFor(drawable, volume);
    if (rule == Rule::NotCaster || rule == Rule::Mover)
    {
        volume->mPoolFlags &= (U8)~LLViewerObject::POOL_ALPHA_KNOWN;
        return;
    }
    const bool now = anyAlphaFace(volume);
    bool known;
    const bool was = swapAlphaBit(volume, now, known);
    if (texturedDirties(was, now, known))
    {
        pushExtents(drawable, Cause::Edit);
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
    sList.translatePending(offset.mV[VX], offset.mV[VY], offset.mV[VZ]);
    sMovers.translatePending(offset.mV[VX], offset.mV[VY], offset.mV[VZ]);
    for (auto& entry : sMoving)
    {
        for (int i = 0; i < 3; ++i)
        {
            entry.second.box.lo[i] += offset.mV[i];
            entry.second.box.hi[i] += offset.mV[i];
        }
    }
}

// static
bool LLShadowDirtyFeed::bridgeMoves(const LLDrawable* bridge_root, const LLDrawable* lights_drawable)
{
    const LLViewerObject* root = bridge_root ? bridge_root->getVObj() : nullptr;
    return root && !isWornOrAnimated(root) && !isLampsOwn(root, lights_drawable) && sMoving.count(root) != 0;
}
