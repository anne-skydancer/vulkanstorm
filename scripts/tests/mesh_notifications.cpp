// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise both real callbacks with the same request, streaming and delivery
// bodies as mesh_delivery. Stand-ins count work at the avatar/renderer boundary.
#include "before_volume.inc"

struct Counts
{
    int complexity = 0, shadow = 0, overrides = 0, settle = 0, dirty = 0;
} hits;
struct LLVOAvatar
{
    int updates = 0;
    void addAttachmentOverridesForObject(void*) { ++hits.overrides; }
    void notifyAttachmentMeshLoaded() { ++hits.settle; ++updates; }
};
using LLControlAvatar = LLVOAvatar;
struct LLXform { enum { SILHOUETTE = 1 }; };
struct LLDrawable
{
    enum EDrawableFlags { REBUILD_GEOMETRY = 4, REBUILD_VOLUME = 2, REBUILD_POSITION = 1, IN_REBUILD_Q = 8 };
    int bits = 0;
    bool isDead() const { return false; }
    void setChanged(int) {}
    LLPointer<LLDrawable> getVObj() { return this; }
    void setState(int state) { bits |= state; }
    bool isState(int state) const { return (bits & state) != 0; }
};
struct LLShadowDirtyFeed
{
    static void noteMeshLoaded(void*) { ++hits.shadow; }
    static void noteRebuild(void*, U32) { ++hits.dirty; }
};
struct LLPipeline
{
    bool assertInitialized() { return true; }
    std::vector<LLDrawable*> mBuildQ1;
    void markRebuild(LLDrawable*, LLDrawable::EDrawableFlags);
} gPipeline;
#include "rebuild.inc"
#include "volume_members.inc"
    bool mSculptChanged = false, mSkinInfoUnavaliable = false, animated = false;
    const LLMeshSkinInfo* mSkinInfo = nullptr;
    const LLMeshSkinInfo* getSkinInfo() const { return mSkinInfo; }
    LLDrawable drawable;
    LLDrawable* mDrawable = &drawable;
    LLVOAvatar avatar, control;
    LLVOAvatar* getAvatar() { return &avatar; }
    LLControlAvatar* getControlAvatar() { return &control; }
    bool isAnimatedObject() const { return animated; }
    void updateVisualComplexity()
    {
        assert(!meshLock && !resultLock && mSculptChanged);
        ++hits.complexity;
        if (changed) changed();
    }
    void notifyMeshLoaded();
    void markMeshLoaded();
    void finishMeshLoaded();
    void notifySkinInfoLoaded(const LLMeshSkinInfo*, bool = false);
#include "after_volume.inc"
#include "notify.inc"

struct Pass
{
    LLMeshRepository& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLMeshSkinInfo skin;
    LLVolume decoded;
    int geometry = 0, skins = 0, draws = 0;

    explicit Pass(int id) : skin{id}, decoded{{id}, 2}
    {
        repo.mDeliveryLog = {};
        repo.mThread = &worker;
        assert(has_skin_bindings(skin));
        decoded.fill(3);
        hits = {};
    }

    void consume()
    {
        worker.notifyLoadedMeshes();
        geometry += int(repo.mDeliveryLog.pass.callbacks);
        skins += int(repo.mDeliveryLog.pass.skins);
        draws += int(gPipeline.mBuildQ1.size());
        for (auto* drawable : gPipeline.mBuildQ1) drawable->bits = 0;
        gPipeline.mBuildQ1.clear();
    }

    ~Pass()
    {
        assert(!worker.mStream.size() && repo.mSkinInFlight.empty());
        repo.mSkinMap.erase(skin.mMeshID);
        repo.mThread = nullptr;
    }
};

static void crowd(int order, int count)
{
    const int id = 490000 + order * 2000 + count;
    Pass pass(id);
    std::deque<LLVOVolume> objects;
    for (int i = 0; i < count; ++i)
    {
        auto& obj = objects.emplace_back(groupFor(id, i % 4));
        obj.animated = i % 2 != 0;
        assert(pass.repo.add(obj, 2) && pass.repo.add(obj, -1));
    }
    pass.repo.dispatch(0, 20);
    if (order == 2)
    {
        pass.worker.completeSkin(pass.skin);
        pass.consume();
    }
    pass.worker.complete(pass.decoded);
    if (order == 1) pass.consume();
    if (order != 2) pass.worker.completeSkin(pass.skin);
    pass.consume();
    const int times = order ? 2 : 1;
    for (auto& obj : objects)
    {
        assert(obj.getSkinInfo() == &pass.skin && obj.mSculptChanged && obj.getVolume()->isMeshAssetLoaded());
        assert(obj.avatar.updates == (obj.animated ? 0 : times) && obj.control.updates == (obj.animated ? times : 0));
        assert(!obj.refs && !pass.repo.isAskedFor(obj));
    }
    const int n = times * count;
    assert(pass.geometry == count && pass.skins == count && pass.draws == n);
    assert(hits.complexity == n && hits.overrides == n && hits.settle == n && hits.shadow == n && hits.dirty == n);
    std::printf("%s,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", order == 0 ? "same" : order == 1 ? "mesh-first" : "skin-first",
                count, pass.geometry, pass.skins, hits.complexity, hits.overrides, hits.settle, hits.shadow, hits.dirty, pass.draws);
}

// A geometry-only callback cancels a different object's skin subscription,
// changes its asset or kills it. Never lose a surviving geometry notification.
static void interrupted(int mode)
{
    const int id = 510000 + mode;
    Pass pass(id);
    LLVOVolume both(groupFor(id, 0)), mesh(groupFor(id, 1)), skinOnly(groupFor(id, 2));
    assert(pass.repo.add(both, 2) && pass.repo.add(both, -1));
    assert(pass.repo.add(mesh, 2) && pass.repo.add(skinOnly, -1));
    pass.repo.dispatch(0, 20);
    mesh.changed = [&] {
        assert(gPipeline.mBuildQ1.front() == both.mDrawable && both.avatar.updates == 0);
        if (mode == 0) pass.repo.remove(both, -1);
        if (mode == 1) both.change(*groupFor(id + 100, 0));
        if (mode == 2) both.dead = true;
    };
    pass.worker.complete(pass.decoded);
    pass.worker.completeSkin(pass.skin);
    pass.consume();
    assert(mesh.avatar.updates == 1 && !mesh.getSkinInfo() && skinOnly.avatar.updates == 1);
    assert(skinOnly.getSkinInfo() == &pass.skin && skinOnly.retried == 1);
    assert(both.avatar.updates == (mode == 0 || mode == 3) && both.getSkinInfo() == (mode == 3 ? &pass.skin : nullptr));
    assert(pass.geometry == 2 && pass.skins == (mode == 3 ? 2 : 1) && !both.refs);
}

static void splitPass(bool stale)
{
    const int id = 520000 + stale;
    Pass pass(id);
    LLVOVolume obj(groupFor(id, 0));
    assert(pass.repo.add(obj, 2) && pass.repo.add(obj, -1));
    pass.repo.dispatch(0, 20);
    LLFrameTimer::held = true;
    ++LLFrameTimer::count;
    if (!stale) pass.worker.mStreamFrame = LLFrameTimer::count;
    pass.worker.complete(pass.decoded);
    LLMeshSkinInfo obsolete{id};
    if (stale) pass.worker.mSkinInfoQ.push_back({&obsolete, pass.worker.claimSkin(id) + 1});
    else pass.worker.completeSkin(pass.skin);
    pass.consume();
    assert(obj.avatar.updates == 1 && pass.geometry == int(stale) && pass.skins == int(!stale));
    assert(pass.worker.mStream.size() == size_t(!stale));
    if (stale) pass.worker.completeSkin(pass.skin);
    ++LLFrameTimer::count;
    pass.consume();
    assert(obj.avatar.updates == 2 && obj.getSkinInfo() == &pass.skin && pass.geometry == 1 && pass.skins == 1);
    LLFrameTimer::held = false;
}

static void redirect()
{
    const int id = 530000;
    Pass pass(id);
    LLVOVolume obj(groupFor(id, 0, 1));
    obj.requested = 1;
    assert(pass.repo.add(obj, 1) && pass.repo.add(obj, 2) && pass.repo.add(obj, -1));
    pass.repo.dispatch(0, 20);
    pass.repo.headers[id].mLodSize = {0, 0, 1, 1};
    obj.changed = [&] {
        if (obj.missing && !obj.getSkinInfo()) obj.change(*groupFor(id, 0, 2));
        else assert(obj.getSkinInfo() == &pass.skin && obj.getVolume()->isMeshAssetLoaded());
    };
    pass.worker.complete(pass.decoded);
    pass.worker.fail(*obj.getVolume());
    pass.worker.completeSkin(pass.skin);
    pass.consume();
    assert(obj.missing == 1 && obj.avatar.updates == 1 && obj.getVolume()->detail == 2 && !obj.retried);
}

static void reordered()
{
    Pass pass(540000);
    std::deque<LLMeshSkinInfo> skins;
    std::deque<LLVolume> results;
    std::deque<LLVOVolume> objects;
    for (int i = 0; i < 32; ++i)
    {
        const int id = 540000 + i;
        skins.emplace_back(id);
        auto& obj = objects.emplace_back(groupFor(id, 0));
        auto& result = results.emplace_back(obj.getVolume()->getParams(), 2);
        result.fill(5);
        assert(pass.repo.add(obj, 2) && pass.repo.add(obj, -1));
        pass.worker.complete(result);
    }
    pass.repo.dispatch(0, 100);
    for (auto it = skins.rbegin(); it != skins.rend(); ++it) pass.worker.completeSkin(*it);
    pass.consume();
    assert(pass.geometry == 32 && pass.skins == 32 && hits.complexity == 32 && pass.draws == 32);
    for (size_t i = 0; i < objects.size(); ++i)
    {
        assert(objects[i].getSkinInfo() == &skins[i] && objects[i].avatar.updates == 1 && !objects[i].refs);
        pass.repo.mSkinMap.erase(skins[i].mMeshID);
    }
}

static void multipleLevels()
{
    Pass pass(550000);
    LLVOVolume obj(groupFor(550000, 0));
    LLVolume alternate{obj.getVolume()->getParams(), 1};
    alternate.fill(3);
    assert(pass.repo.add(obj, 1) && pass.repo.add(obj, 2) && pass.repo.add(obj, -1));
    pass.repo.dispatch(0, 20);
    pass.worker.complete(alternate);
    pass.worker.complete(pass.decoded);
    pass.worker.completeSkin(pass.skin);
    pass.consume();
    // Two distinct geometry publications, one skin, and a single drawable.
    assert(pass.geometry == 2 && pass.skins == 1 && pass.draws == 1 && obj.avatar.updates == 2);
    assert(obj.getSkinInfo() == &pass.skin && groupFor(550000, 0, 1)->isMeshAssetLoaded());
}

int main()
{
    std::puts("order,subscribers,mesh_callbacks,skin_callbacks,complexity_calls,override_calls,avatar_notifications,shadow_notifications,rebuild_calls,queued_drawables");
    for (int order = 0; order < 3; ++order)
        for (int n : {1, 72, 1024}) crowd(order, n);
    for (int i = 0; i < 4; ++i) interrupted(i);
    splitPass(true);
    splitPass(false);
    redirect();
    reordered();
    multipleLevels();
    assert(!LLVOVolume::alive);
    std::puts("mesh notifications passed");
}
