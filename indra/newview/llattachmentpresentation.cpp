// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmentpresentationstats.h"
#include "lldrawable.h"
#include "llspatialpartition.h"
#include "llviewercamera.h"
#include "llviewerjointattachment.h"
#include "llvoavatar.h"
#include "pipeline.h"

#include <memory>
#include <ostream>

namespace LLAttachmentPresentation
{
namespace
{
// All registration, display and reporting happen on the viewer thread.
// Shared-context workers have no table and sampling stays false on them.
thread_local std::unique_ptr<Detail::Table> table;
thread_local const LLVOAvatar* image_owner = nullptr;
thread_local bool image_rig = false;

bool worldView()
{
    return Detail::worldView(LLViewerCamera::sCurCameraID == LLViewerCamera::CAMERA_WORLD,
        LLPipeline::sShadowRender, LLPipeline::sReflectionRender, LLPipeline::sRenderingHUDs,
        LLPipeline::sImpostorRender);
}

Detail::Bridges sample(LLVOAvatar& avatar)
{
    Detail::Bridges b;
    b.frame = table->views.last;
    b.loaded = avatar.isFullyLoaded();
    // LLDrawable::isVisible() can write the visibility stamp. Read the
    // octree entry directly instead. A stamp alone does not identify a pass.
    b.wearer_stamped = avatar.mDrawable.notNull() &&
        avatar.mDrawable->LLViewerOctreeEntryData::isVisible();
    unsigned joints = 0, roots = 0;
    for (const auto& entry : avatar.mAttachmentPoints)
    {
        if (++joints > 128) { b.truncated = true; break; }
        auto* joint = entry.second;
        if (!joint || joint->getIsHUDAttachment()) continue;
        // LLDrawable's bridge accessor is read-only but not const-qualified.
        for (auto& root : joint->mAttachedObjects)
        {
            if (++roots > 64) { b.truncated = true; return b; }
            if (root.isNull() || root->isDead()) continue;
            ++b.roots;
            if (root->mDrawable.isNull()) continue;
            auto* bridge = root->mDrawable->getSpatialBridge();
            if (!bridge) continue;
            ++b.present;
            if (!bridge->mDrawableType) continue;
            ++b.enabled;
            if (bridge->LLViewerOctreeEntryData::isVisible()) ++b.stamped;
        }
    }
    return b;
}
}

void start(std::chrono::steady_clock::time_point epoch)
{
    table = std::make_unique<Detail::Table>();
    table->epoch = epoch;
}

void stop()
{
    sampling = false;
    if (table) table->active = false;
}

void arrive(LLVOAvatar& avatar)
{
    if (table && table->active) table->arrive(&avatar);
    else forget(avatar);
}

void forget(LLVOAvatar& avatar)
{
    if (table) table->forget(&avatar);
}

ViewScope::ViewScope(bool eligible, const LLVOAvatar* owner)
: mPrevious(sampling), mPreviousRig(image_rig), mPreviousOwner(image_owner)
{
    image_owner = owner;
    image_rig = false;
    sampling = eligible && table && table->active;
    if (sampling && !owner && worldView()) table->views.mark(gFrameCount);
}

ViewScope::~ViewScope()
{
    sampling = mPrevious;
    image_owner = mPreviousOwner;
    image_rig = mPreviousRig;
}

void submitted(const LLVOAvatar* avatar)
{
    if (image_owner)
    {
        // Impostor generation itself sets sShadowRender. Exclude its second,
        // depth-only pass. A rig in an image is never a direct world draw.
        if (avatar == image_owner && LLPipeline::sImpostorRender &&
            !LLPipeline::sImpostorRenderAlphaDepthPass) image_rig = true;
        return;
    }
    if (!worldView()) return;
    if (auto* slot = table->find(avatar))
    {
        if (slot->value.direct.mark(gFrameCount)) table->firstRig(slot->value);
    }
}

void skipped(const LLVOAvatar* avatar, Skip why)
{
    if (!sampling || image_owner || !avatar || !worldView()) return;
    if (auto* slot = table->find(avatar)) slot->value.skip(gFrameCount, why);
}

void imageReady(const LLVOAvatar* avatar)
{
    if (!sampling || avatar != image_owner) return;
    if (auto* slot = table->find(avatar))
    {
        slot->value.madeImage(gFrameCount, image_rig);
    }
}

void billboard(const LLVOAvatar* avatar, unsigned vertices)
{
    if (!sampling || image_owner || !worldView()) return;
    if (auto* slot = table->find(avatar))
    {
        if (vertices)
        {
            slot->value.display(gFrameCount);
            table->firstRig(slot->value);
        }
        else slot->value.skip(gFrameCount, Skip::IncompleteImage);
    }
}

unsigned firstRigMs(const LLVOAvatar& avatar)
{
    const auto* slot = table ? table->find(&avatar) : nullptr;
    return slot ? slot->value.first_rig_ms : UINT32_MAX;
}

void append(std::ostream& out, LLVOAvatar& avatar)
{
    if (!table) return;
    auto* slot = table->find(&avatar);
    out << " draw_active=" << unsigned(table->active) << " draw_tracked=" << unsigned(slot != nullptr);
    if (!slot) return;
    auto& e = slot->value;
    if (table->active) e.bridges = sample(avatar);
    const auto& b = e.bridges;
    const auto frame = table->views.last;
    out << " draw_frame=" << frame << " draw_sample=" << b.frame
        << " draw_loaded=" << unsigned(b.loaded) << " draw_visible=" << unsigned(b.wearer_stamped)
        << " draw_roots=" << b.roots << " draw_bridges=" << b.present
        << " draw_enabled=" << b.enabled << " draw_stamped=" << b.stamped
        << " draw_truncated=" << unsigned(b.truncated)
        << " draw_route=" << unsigned(e.route(frame))
        << " draw_gap=" << unsigned(e.gap(frame, table->views.count != 0))
        << " draw_direct=" << e.direct.count << " draw_direct_last=" << e.direct.last
        << " draw_images=" << e.image.count << " draw_image_last=" << e.image.last
        << " draw_impostor=" << e.billboard.count << " draw_impostor_last=" << e.billboard.last
        << " draw_fresh=" << e.fresh << " draw_retained=" << e.retained
        << " draw_with_rig=" << e.with_rig
        << " draw_skips=" << e.skipped.count << " draw_first_skip=" << unsigned(e.first_skip);
}
}
