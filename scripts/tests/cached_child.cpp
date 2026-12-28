// SPDX-License-Identifier: GPL-3.0-or-later
// Parent IDs are already decoded. Scene construction, visibility and the
// octree are stand-ins. Routing, membership, removal and activation are
// extracted from the viewer by cached_child.py.
#ifdef NDEBUG
#error Enable assertions for this fixture
#endif
#include <cassert>
#include <cstdio>
#include <set>
#include <map>
#include <vector>
#define llassert assert
#define llassert_always assert
using U32 = unsigned;
using S32 = int;
struct LLVector3
{
};
struct LLQuaternion
{
};
struct LLViewerRegion;
struct LLViewerObject
{
    U32 getLocalID() const
    {
        assert(false);
        return 0;
    }
    void setRegion(LLViewerRegion*) { assert(false); }
    static void unpackParentID(U32*, U32&) { assert(false); }
    static U32 extractSpatialExtents(U32* p, LLVector3&, LLVector3&, LLQuaternion&) { return *p; }
};
struct LLDrawable
{
    LLViewerRegion* getRegion()
    {
        assert(false);
        return nullptr;
    }
    LLViewerObject* getVObj()
    {
        assert(false);
        return nullptr;
    }
};
struct Octree
{
    bool drawn = false;
    bool hasDrawable() { return drawn; }
    LLDrawable* getDrawable()
    {
        assert(false);
        return nullptr;
    }
};
struct LLVOCacheEntry
{
#include "states.inc"
    using vocache_entry_set_t = std::set<LLVOCacheEntry*>;
    using vocache_entry_map_t = std::map<U32, LLVOCacheEntry*>;
    vocache_entry_set_t mChildrenList;
    U32 mLocalID, mParentID = 0, mState = INACTIVE, incoming;
    Octree leaf;
    LLVOCacheEntry(U32 id, U32 parent) : mLocalID(id), incoming(parent) {}
    bool valid = true;
    bool isValid() const { return valid; }
    void setValid(bool value) { valid = value; }
    void removeOctreeEntry() {}
    unsigned enqueues = 0, boundsUpdates = 0;
    U32 getParentID() const { return mParentID; }
    U32 getLocalID() const { return mLocalID; }
    Octree* getEntry() { return &leaf; }
    U32* getDP() { return &incoming; }
    void setState(U32 s)
    {
        mState = s;
        if (s == IN_QUEUE)
            ++enqueues;
    }
    void setOctreeEntry(Octree*) { assert(false); }
    void setBoundingInfo(LLVector3, LLVector3) {}
    void updateParentBoundingInfo(LLVOCacheEntry*) { ++boundsUpdates; }
    void resetVisible() {}
    void setVisible() {}
    bool getGroup() { return false; }
    void setParentID(U32);
    void removeAllChildren();
    void addChild(LLVOCacheEntry*);
    void removeChild(LLVOCacheEntry*);
    LLVOCacheEntry* getChild();
    int getNumOfChildren() const { return int(mChildrenList.size()); }
};
struct ObjectList
{
    void processObjectUpdateFromCache(LLVOCacheEntry*, LLViewerRegion*) { assert(false); }
} gObjectList;
struct Impl
{
    LLVOCacheEntry::vocache_entry_map_t mCacheMap;
    std::set<U32> mNonCacheableCreatedList, mGLTFOverridesLLSD;
    LLVOCacheEntry::vocache_entry_set_t mVisibleEntries, mWaitingSet, mActiveSet;
};
struct LLViewerRegion
{
    using orphan_list_t = std::map<U32, std::vector<U32>>;
    Impl data;
    Impl* mImpl = &data;
    orphan_list_t mOrphanMap;
    bool mDead = false, sVOCacheCullingEnabled = true;
    LLVOCacheEntry* getCacheEntry(U32, bool = true);
    void addVisibleChildCacheEntry(LLVOCacheEntry*, LLVOCacheEntry*);
    void addActiveCacheEntry(LLVOCacheEntry*);
    void findOrphans(U32);
    bool isNonCacheableObjectCreated(U32);
    void removeFromVOCacheTree(LLVOCacheEntry*) {}
    void addToVOCacheTree(LLVOCacheEntry*) {}
    void killCacheEntry(U32) { assert(false); }
    void killCacheEntry(LLVOCacheEntry*, bool);
    void addNewObject(LLVOCacheEntry*) { assert(false); }
    void decodeBoundingInfo(LLVOCacheEntry*);
    LLViewerRegion* getRegion() { return this; }
    void activate(LLVOCacheEntry* vo_entry)
    {
        vo_entry->leaf.drawn = true;

#include "activate.inc"
    }
};
#include "children.inc"
#include "region.inc"

using Entry = LLVOCacheEntry;
struct Arrival : LLViewerRegion
{
    Entry parent{2, 1}, child{3, 2}, other{4, 1};

    Arrival()
    {
        data.mNonCacheableCreatedList.insert(1); // wearer
        data.mCacheMap[3] = &child;
    }

    void arrive(Entry& root, U32 state)
    {
        data.mCacheMap[root.getLocalID()] = &root;
        decodeBoundingInfo(&root);
        assert(root.isState(Entry::IN_QUEUE));
        if (state == Entry::WAITING)
        {
            root.setState(state);
            data.mWaitingSet.insert(&root);
        }
        if (state == Entry::ACTIVE)
        {
            activate(&root);
        }
    }

    bool scheduled() { return data.mVisibleEntries.count(&child) != 0; }

    void checkOnce(Entry& root)
    {
        activate(&root);
        assert(scheduled() && child.isState(Entry::IN_QUEUE));
        assert(root.getNumOfChildren() == 0);
        decodeBoundingInfo(&child);
        activate(&root);
        assert(child.enqueues == 1);
    }
};

static void reparent(U32 state, bool invalidate)
{
    Arrival a;
    a.arrive(a.parent, state);
    a.arrive(a.other, Entry::WAITING);
    a.decodeBoundingInfo(&a.child);
    if (invalidate)
    {
        a.killCacheEntry(&a.parent, false);
        assert(!a.parent.isValid());
    }
    a.child.incoming = a.other.getLocalID();
    a.decodeBoundingInfo(&a.child);
    if (invalidate)
    {
        a.parent.setValid(true);
        a.parent.incoming = 0; // the cache slot now describes a world object
        a.decodeBoundingInfo(&a.parent);
        assert(a.child.getParentID() == a.other.getLocalID());
    }
    a.activate(&a.parent);
    assert(!a.scheduled() && a.child.enqueues == 0);
    assert(a.child.getParentID() == a.other.getLocalID());
    a.checkOnce(a.other);
}

static void deferred(U32 state)
{
    Arrival a;
    a.arrive(a.parent, state);
    for (int i = 0; i < 10; ++i)
    {
        a.decodeBoundingInfo(&a.child);
    }
    assert(!a.scheduled() && a.child.isState(Entry::INACTIVE));
    assert(a.parent.boundsUpdates == 0);
    assert(a.parent.getNumOfChildren() == 1 && a.mOrphanMap.empty());
    a.checkOnce(a.parent);

    Arrival killed;
    killed.arrive(killed.parent, state);
    killed.decodeBoundingInfo(&killed.child);
    killed.killCacheEntry(&killed.child, false);
    assert(killed.parent.getNumOfChildren() == 0);
    killed.activate(&killed.parent);
    assert(!killed.scheduled());

    for (U32 busy : {Entry::IN_QUEUE, Entry::WAITING})
    {
        Arrival pending;
        pending.arrive(pending.parent, state);
        pending.child.setParentID(2);
        pending.child.setState(busy);
        pending.decodeBoundingInfo(&pending.child);
        assert(pending.parent.getNumOfChildren() == 0);
        pending.activate(&pending.parent);
        assert(pending.child.isState(busy) && !pending.scheduled());
    }
}

int main()
{
    for (U32 state : {Entry::IN_QUEUE, Entry::WAITING})
    {
        deferred(state);
        reparent(state, false);
        reparent(state, true);
    }

    Arrival early;
    early.decodeBoundingInfo(&early.child);
    assert(early.mOrphanMap.count(2) == 1);
    early.arrive(early.parent, Entry::IN_QUEUE);
    early.findOrphans(2);
    assert(early.scheduled() && early.mOrphanMap.empty());
    early.checkOnce(early.parent);

    Arrival inactive;
    inactive.parent.setParentID(1);
    inactive.data.mCacheMap[2] = &inactive.parent;
    inactive.decodeBoundingInfo(&inactive.child);
    assert(inactive.parent.getNumOfChildren() == 1 && !inactive.scheduled());
    assert(inactive.parent.boundsUpdates == 1);
    inactive.addVisibleChildCacheEntry(nullptr, &inactive.parent);
    inactive.checkOnce(inactive.parent);

    Arrival live;
    live.arrive(live.parent, Entry::ACTIVE);
    live.decodeBoundingInfo(&live.child);
    assert(live.scheduled() && live.parent.getNumOfChildren() == 0);
    live.checkOnce(live.parent);

    std::puts("Cached child delivery, duplicates, cancellation and reparenting passed");
}
