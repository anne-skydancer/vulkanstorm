// SPDX-License-Identifier: GPL-3.0-or-later
// scene_admission.py extracts the cache and region methods into this fixture.
#include "llsceneadmission.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <set>
#include <vector>

using U32 = std::uint32_t;
using S32 = std::int32_t;
using F32 = float;
using llscene::Admission;
template<class T> using LLPointer = T*;
#define llmax std::max
#define llassert assert
#define llassert_always assert
#define LL_PROFILE_ZONE_SCOPED
#define LL_WARNS() Sink{}
#define LL_ENDL 0
struct Sink { template<class T> Sink& operator<<(T) { return *this; } };

// No terrain, network, real camera or GL resources.
struct LLTimer { F32 getElapsedTimeF32() const { return 0.f; } };
int gSavedSettings;
template<class T> struct LLCachedControl
{
    LLCachedControl(int, const char*, T) {}
    operator bool() const { return false; }
};
struct LLTerrainMaterials { enum class Type { PBR }; };
struct Surface
{
    LLTerrainMaterials::Type getMaterialType() const { return LLTerrainMaterials::Type::PBR; }
    template<bool> void idleUpdate(F32) {}
    void idleUpdate() {}
};
struct LLVector3
{
    F32 mV[3]{};
    LLVector3 operator-(const LLVector3&) const { return {}; }
    F32 lengthSquared() const { return 0.f; }
};
struct LLVector4a { void load3(const F32*) {} };
struct LLViewerCamera
{
    enum eCameraID { CAMERA_WORLD, CAMERA_OTHER };
    inline static eCameraID sCurCameraID = CAMERA_OTHER;
    static LLViewerCamera* getInstance() { static LLViewerCamera camera; return &camera; }
    LLVector3 getOrigin() const { return {}; }
};
struct AgentCamera { F32 mDrawDistance = 128.f; } gAgentCamera;
struct LLViewerOctreeEntryData
{
    inline static U32 frame = 10;
    static U32 getCurrentFrame() { return frame; }
};

struct LLViewerRegion;
struct LLViewerOctreeGroup;
struct LLQuaternion {};
struct LLViewerObject
{
    U32 getLocalID() const { return 0; }
    void setRegion(LLViewerRegion*) { assert(false); }
    static void unpackParentID(const U32* data, U32& id) { id = *data; }
    static U32 extractSpatialExtents(const U32* data, LLVector3&, LLVector3&, LLQuaternion&) { return *data; }
};
struct LLDrawable
{
    LLViewerRegion* region = nullptr;
    LLViewerRegion* getRegion() const { return region; }
    LLViewerObject* getVObj() const { return nullptr; }
};

// The same address models a cache entry and its octree slot. Ownership is
// external so a replaced ID can coexist with a stale, still allocated slot.
struct LLVOCacheEntry
{
#include "states.inc"
    using vocache_entry_map_t = std::map<U32, LLVOCacheEntry*>;
    using vocache_entry_set_t = std::set<LLVOCacheEntry*>;
    using vocache_entry_priority_list_t = std::set<LLVOCacheEntry*, CompareVOCacheEntry>;
    vocache_entry_set_t mChildrenList;
    U32 mLocalID = 0, mParentID = 0, mState = INACTIVE, mLastCameraUpdated = 0;
    static constexpr U32 sMinFrameRange = 1;
    static constexpr F32 sRearFarRadius = 64.f;
    bool valid = true, reject = false;
    F32 contribution = 2.f;
    S32 index = 0;
    LLViewerOctreeGroup* group = nullptr;
    LLDrawable drawable;
    U32 incomingParent = 0;

    void setState(U32);
    void setParentID(U32);
    void addChild(LLVOCacheEntry*);
    void removeChild(LLVOCacheEntry*);
    void removeAllChildren();
    LLVOCacheEntry* getChild();
    void clearState(U32 bits) { mState &= ~bits; }
    U32 getState() const { return mState & LOW_BITS; }
    bool isState(U32 value) const { return getState() == value; }
    bool isValid() const { return valid; }
    void setValid(bool value) { valid = value; }
    U32* getDP() { return &incomingParent; }
    void setBoundingInfo(const LLVector3&, const LLVector3&) {}
    void setOctreeEntry(LLVOCacheEntry*) { assert(false); }
    void removeOctreeEntry() { drawable.region = nullptr; }
    U32 getLocalID() const { return mLocalID; }
    U32 getParentID() const { return mParentID; }
    S32 getNumOfChildren() const { return static_cast<S32>(mChildrenList.size()); }
    void setVisible() {}
    U32 getVisible() const { return LLViewerOctreeEntryData::frame; }
    void resetVisible() {}
    void updateParentBoundingInfo(LLVOCacheEntry*) {}
    static F32 getSquaredPixelThreshold(bool) { return 1.f; }
    void calcSceneContribution(const LLVector4a&, bool, U32, F32) {}
    void setSceneContribution(F32 area) { contribution = area; }
    F32 getSceneContribution() const { return contribution; }
    LLVOCacheEntry* getEntry() { return this; }
    LLViewerOctreeGroup* getGroup() const { return group; }
    bool hasVOCacheEntry() const { return true; }
    LLVOCacheEntry* getVOCacheEntry() { return this; }
    S32 getBinIndex() const { return index; }
    bool hasDrawable() const { return drawable.region != nullptr; }
    LLDrawable* getDrawable() { return &drawable; }
};

struct LLViewerOctreeGroup
{
    std::vector<LLVOCacheEntry*> slots;
    void insert(LLVOCacheEntry& entry)
    {
        entry.index = static_cast<S32>(slots.size());
        entry.group = this;
        slots.push_back(&entry);
    }
    int getNumRefs() const { return 3; }
    bool getOctreeNode() const { return true; }
    bool isEmpty() const { return slots.empty(); }
    auto getDataBegin() const { return slots.begin(); }
    auto getDataEnd() const { return slots.end(); }
};
struct LLVOCachePartition
{
    U32 mCullHistory = 0;
    void setCullHistory(bool);
    bool isFrontCull() const { return true; }
    void resetOccluders() {}
    bool retry() const { return (mCullHistory & 1u) != 0; }
};
struct RegionData
{
#include "queues.inc"
    U32 mLastCameraUpdate = 0;
    LLVector3 mLastCameraOrigin;
    std::set<U32> mGLTFOverridesLLSD;
    Surface* mCompositionp = nullptr;
    Surface* mLandp = nullptr;
};
struct LLViewerRegion
{
    LLVOCachePartition partition;
    Surface land;
    RegionData data{};
    RegionData* mImpl = &data;
    Surface* mParcelOverlay = nullptr;
    LLVOCacheEntry* mLastVisitedEntry = nullptr;
    using orphan_list_t = std::map<U32, std::vector<U32>>;
    orphan_list_t mOrphanMap;
    std::set<U32> roots;
    bool mDead = false, mPaused = false, mCacheDirty = false, mExtrasCacheDirty = false;
    U32 mLastUpdate = 0;
    inline static bool sVOCacheCullingEnabled = true;
    inline static S32 sNewObjectCreationThrottle = 1;
    inline static S32 sLastCameraUpdated = 0;
    LLViewerRegion() { data.mVOCachePartition = &partition; data.mLandp = &land; }
    LLVector3 getOriginAgent() const { return {}; }
    void killInvisibleObjects(F32) {}
    bool isNonCacheableObjectCreated(U32) { return false; }
    void addToVOCacheTree(LLVOCacheEntry* entry) { roots.insert(entry->getLocalID()); }
    void removeFromVOCacheTree(LLVOCacheEntry* entry) { roots.erase(entry->getLocalID()); }
    void decodeBoundingInfo(LLVOCacheEntry*);
    void killCacheEntry(LLVOCacheEntry*, bool = false);
    void killCacheEntry(U32);
    LLVOCacheEntry* getCacheEntry(U32, bool = true);
    bool addVisibleGroup(LLViewerOctreeGroup*);
    void addActiveCacheEntry(LLVOCacheEntry*);
    void addVisibleChildCacheEntry(LLVOCacheEntry*, LLVOCacheEntry*);
    U32 admissionAge(U32) const;
    bool updateVisibleEntries(Admission&);
    void createVisibleObjects(Admission&, bool);
    LLViewerObject* addNewObject(LLVOCacheEntry*);
    void idleUpdate(F32, Admission&);
    void lightIdleUpdate();
    void clearVOCacheFromMemory();
};

struct ObjectList
{
    LLViewerObject object;
    std::vector<U32> attempts;
    LLViewerObject* processObjectUpdateFromCache(LLVOCacheEntry* entry, LLViewerRegion*)
    {
        assert(LLViewerCamera::sCurCameraID == LLViewerCamera::CAMERA_WORLD);
        attempts.push_back(entry->getLocalID());
        return entry->reject ? nullptr : &object;
    }
} gObjectList;

#include "admission.inc"

struct Scene : LLViewerRegion
{
    // Keep siblings in one array so the viewer's pointer tie-break is deterministic.
    std::array<LLVOCacheEntry, 16> entries;
    std::array<LLViewerOctreeGroup, 2> groups;
    Scene() { sNewObjectCreationThrottle = 1; }
    LLVOCacheEntry& add(U32 id, LLVOCacheEntry* parent = nullptr)
    {
        auto& entry = entries.at(id);
        entry.mLocalID = id;
        data.mCacheMap[id] = &entry;
        if (parent)
        {
            entry.mParentID = parent->mLocalID;
            parent->addChild(&entry);
        }
        return entry;
    }
    void activate(LLVOCacheEntry& entry)
    {
        // LLDrawable::init runs after an accepted cache request.
        entry.drawable.region = this;
        addActiveCacheEntry(&entry);
        if (entry.getNumOfChildren()) addVisibleChildCacheEntry(&entry, nullptr);
    }
    void reparent(LLVOCacheEntry& entry, U32 id)
    {
        entry.incomingParent = id;
        LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_WORLD;
        decodeBoundingInfo(&entry);
        LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_OTHER;
    }
    void visit(Admission& budget, std::initializer_list<U32> expected)
    {
        ++LLViewerOctreeEntryData::frame;
        gObjectList.attempts.clear();
        idleUpdate(.01f, budget);
        assert(LLViewerCamera::sCurCameraID == LLViewerCamera::CAMERA_OTHER);
        assert(data.mWaitingList.empty() && data.mVisibleGroups.empty());
        assert(gObjectList.attempts == std::vector<U32>(expected));
    }
    void turn(std::initializer_list<U32> expected, S32 limit = 1)
    {
        sNewObjectCreationThrottle = limit;
        Admission budget(limit, Admission::Clock::now() + std::chrono::hours(1));
        visit(budget, expected);
    }
};

static void linkset()
{
    Scene scene;
    auto& parent = scene.add(1);
    auto& first = scene.add(2, &parent);
    scene.add(3, &parent);
    scene.add(4, &parent);
    scene.groups[0].insert(parent);
    scene.addVisibleGroup(&scene.groups[0]);
    scene.turn({1});
    assert(parent.isState(LLVOCacheEntry::WAITING) && scene.data.mPendingParents.empty());
    scene.turn({});
    scene.activate(parent);
    first.reject = true;
    scene.turn({2});
    assert(parent.getNumOfChildren() == 2 && first.isState(LLVOCacheEntry::IN_QUEUE));
    scene.turn({3});
    scene.turn({4});
    first.reject = false;
    scene.turn({2});
    scene.turn({});
    assert(scene.data.mPendingParents.empty() && scene.data.mVisibleEntries.empty());
    assert(scene.data.mWaitingSet.size() == 3 && !scene.partition.retry());
}

static void rootsAndChildren()
{
    Scene scene;
    auto& parent = scene.add(1);
    scene.add(2, &parent).reject = true;
    scene.activate(parent);
    scene.groups[0].insert(scene.add(3));
    scene.entries[3].contribution = 0.f;
    scene.groups[0].insert(scene.add(4));
    scene.entries[4].reject = true;
    scene.groups[0].insert(scene.add(5));
    scene.groups[1].insert(scene.add(6));
    // An always-rejected child and root must not block later bins or groups.
    for (U32 id : {4u, 5u, 6u})
    {
        for (int turn = 0; turn < 4; ++turn)
        {
            for (auto& group : scene.groups) scene.addVisibleGroup(&group);
            scene.turn({turn == 3 ? id : 2u});
            assert(scene.partition.retry());
        }
    }
    assert(scene.entries[3].isState(LLVOCacheEntry::INACTIVE));
    assert(scene.data.mWaitingSet.size() == 2);
}

static void ownershipChanges()
{
    Scene scene;
    auto& parent = scene.add(1);
    auto& child = scene.add(2, &parent);
    scene.activate(parent);
    child.reject = true;
    scene.turn({2});
    // The parent left the scene after its child was expanded. Restore
    // the link, then require a fresh activation before retrying the child.
    scene.data.mActiveSet.erase(&parent);
    parent.drawable.region = nullptr;
    parent.setState(LLVOCacheEntry::INACTIVE);
    scene.turn({});
    assert(child.isState(LLVOCacheEntry::INACTIVE) && parent.getNumOfChildren() == 1);
    scene.activate(parent);
    child.reject = false;
    scene.turn({2});

    // The first cache ID is replaced between gathering and creation.
    // Neither the old nor the new owner can consume a token from that hint.
    scene.groups[0].insert(scene.add(3));
    scene.groups[0].insert(scene.add(4));
    scene.addVisibleGroup(&scene.groups[0]);
    Admission budget(2, Admission::Clock::now() + std::chrono::hours(1));
    const bool deferred = scene.updateVisibleEntries(budget);
    assert(scene.data.mWaitingList.size() == 2);
    LLVOCacheEntry replacement;
    replacement.mLocalID = 3;
    scene.data.mCacheMap[3] = &replacement;
    gObjectList.attempts.clear();
    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_WORLD;
    scene.createVisibleObjects(budget, deferred);
    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_OTHER;
    assert(gObjectList.attempts == std::vector<U32>{4});
    assert(budget.take() && !budget.open() && replacement.isState(LLVOCacheEntry::INACTIVE));
}

static void suspensionAndReset()
{
    Scene scene;
    auto& parent = scene.add(1);
    auto& child = scene.add(2, &parent);
    scene.activate(parent);
    scene.turn({}, 0);
    assert(parent.getNumOfChildren() == 1 && scene.partition.retry());
    assert(scene.admissionAge(LLViewerOctreeEntryData::frame) > 0);
    scene.turn({2});
    scene.activate(child);
    scene.groups[0].insert(scene.add(3));
    scene.groups[0].insert(scene.add(4));
    scene.addVisibleGroup(&scene.groups[0]);
    scene.turn({3});
    assert(scene.data.mScanEntry == 4);
    scene.groups[1].insert(scene.add(5));
    scene.addVisibleGroup(&scene.groups[1]);
    scene.turn({5}); // the old group's cursor grants no visibility

    auto& newer = scene.add(6);
    scene.add(7, &newer);
    scene.activate(newer);
    auto& orphan = scene.add(8);
    orphan.mParentID = 99; // an already visible, non-cacheable parent
    scene.addVisibleChildCacheEntry(nullptr, &orphan);
    scene.addVisibleGroup(&scene.groups[0]);
    scene.data.mWaitingList.insert(&scene.entries[4]);
    scene.mLastVisitedEntry = &parent;
    scene.data.mScanEntry = 4;
    scene.clearVOCacheFromMemory();
    assert(!scene.mLastVisitedEntry && !scene.data.mScanEntry && scene.data.mChildAfter == RegionData::ChildKey{});
    assert(scene.data.mWaitingSet.empty() && scene.data.mActiveSet.empty());
    assert(scene.data.mVisibleEntries.empty() && scene.data.mPendingParents.empty());
    assert(scene.data.mVisibleGroups.empty() && scene.data.mWaitingList.empty());
    LLVOCacheEntry replacement;
    replacement.mLocalID = 4;
    scene.data.mCacheMap[4] = &replacement;
    scene.turn({});
    assert(replacement.isState(LLVOCacheEntry::INACTIVE));
}

static void activeReparent()
{
    Scene scene;
    auto& former = scene.add(1);
    auto& owner = scene.add(2, &former);
    auto& first = scene.add(3, &owner);
    auto& second = scene.add(4, &owner);
    auto& next = scene.add(5);
    scene.activate(former);
    scene.activate(owner); // direct arrival before the former root expands
    scene.activate(next);
    scene.reparent(owner, 5);
    assert(!former.getNumOfChildren() && owner.getNumOfChildren() == 2);
    assert(owner.getParentID() == 5 && first.getParentID() == 2 && second.getParentID() == 2);
    scene.turn({}, 0);
    assert(owner.getNumOfChildren() == 2); // the update didn't bypass admission
    scene.turn({3});
    scene.reparent(owner, 0);
    assert(owner.getNumOfChildren() == 1 && second.getParentID() == 2);
    scene.turn({4});
    scene.turn({});
    assert(!owner.getNumOfChildren() && scene.data.mPendingParents.empty());
}

static void childMovesBeforeAndAfterExpansion()
{
    Scene scene;
    auto& owner = scene.add(1);
    auto& queued = scene.add(2, &owner);
    auto& unexpanded = scene.add(3, &owner);
    auto& active = scene.add(4);
    auto& waiting = scene.add(5);
    scene.activate(owner);
    scene.activate(active);
    waiting.setState(LLVOCacheEntry::WAITING);
    scene.data.mWaitingSet.insert(&waiting);
    queued.reject = true;
    scene.turn({2});
    assert(owner.getNumOfChildren() == 1);
    scene.reparent(queued, 4);
    scene.reparent(unexpanded, 5);
    assert(!owner.getNumOfChildren() && waiting.getNumOfChildren() == 1);
    assert(!scene.data.mVisibleEntries.count({1, 2}) && scene.data.mVisibleEntries.count({4, 2}));
    scene.killCacheEntry(1);
    assert(queued.isValid() && unexpanded.isValid());
    queued.reject = false;
    scene.turn({2});
    scene.turn({});
    scene.activate(waiting);
    scene.turn({3});
    assert(queued.getParentID() == 4 && unexpanded.getParentID() == 5);
}

static void retiredLinkset()
{
    Scene scene;
    auto& owner = scene.add(1);
    auto& queued = scene.add(2, &owner);
    auto& pending = scene.add(3, &owner);
    scene.activate(owner);
    queued.reject = true;
    scene.turn({2});
    scene.reparent(owner, 9);
    scene.killCacheEntry(1);
    assert(!queued.isValid() && !pending.isValid());
    assert(scene.data.mPendingParents.empty() && scene.data.mVisibleEntries.empty());
    LLVOCacheEntry replacement;
    replacement.mLocalID = 1;
    scene.data.mCacheMap[1] = &replacement;
    scene.activate(replacement);
    queued.reject = false;
    scene.turn({});
    assert(!replacement.getNumOfChildren());
}

static void rootSwapAndStaleOrphan()
{
    Scene scene;
    auto& owner = scene.add(1);
    auto& child = scene.add(2, &owner);
    scene.activate(owner);
    scene.reparent(owner, 2); // the update detaching 2 has not arrived
    scene.turn({});
    scene.reparent(child, 0);
    assert(scene.roots.count(2) && !child.getParentID() && scene.data.mVisibleEntries.empty());
    scene.groups[0].insert(child);
    scene.addVisibleGroup(&scene.groups[0]);
    scene.turn({2});
    auto& orphan = scene.add(3);
    scene.reparent(orphan, 4);
    scene.reparent(orphan, 5);
    auto& former = scene.add(4);
    auto& current = scene.add(5);
    scene.reparent(former, 0);
    scene.reparent(current, 0);
    assert(!former.getNumOfChildren() && current.getNumOfChildren() == 1);
    scene.activate(current);
    scene.turn({3});
}

static void sharedAndUnlimited()
{
    Scene a, b;
    a.groups[0].insert(a.add(1));
    b.groups[0].insert(b.add(2));
    a.addVisibleGroup(&a.groups[0]);
    b.addVisibleGroup(&b.groups[0]);
    Admission last(1, Admission::Clock::now() + std::chrono::hours(1));
    a.visit(last, {1});
    b.visit(last, {});
    assert(b.partition.retry());
    b.addVisibleGroup(&b.groups[0]);
    b.lightIdleUpdate();
    assert(b.data.mVisibleGroups.empty() && b.partition.retry());
    b.addVisibleGroup(&b.groups[0]);
    b.turn({2});
    for (S32 mode : {-2, -1})
    {
        Scene scene;
        LLViewerRegion::sNewObjectCreationThrottle = mode;
        auto& parent = scene.add(1);
        scene.add(2, &parent);
        scene.add(3, &parent);
        scene.activate(parent);
        assert(!parent.getNumOfChildren() && scene.data.mVisibleEntries.size() == 2);
        scene.groups[0].insert(scene.add(4));
        scene.groups[0].insert(scene.add(5));
        scene.entries[5].contribution = 20.f;
        scene.addVisibleGroup(&scene.groups[0]);
        Admission unlimited(mode, Admission::Time{});
        scene.visit(unlimited, {2, 3, 5, 4});
    }
}

int main()
{
    linkset();
    rootsAndChildren();
    ownershipChanges();
    activeReparent();
    childMovesBeforeAndAfterExpansion();
    retiredLinkset();
    rootSwapAndStaleOrphan();
    suspensionAndReset();
    sharedAndUnlimited();
    std::puts("PASS live region admission, reparent, root swap, retirement, ID reuse, cache reset and shared limits");
}
