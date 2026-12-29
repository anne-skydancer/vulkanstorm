// SPDX-License-Identifier: GPL-3.0-or-later
// Parent IDs are already decoded. Scene construction, visibility and the
// octree are stand-ins. Routing, membership, removal and activation are
// extracted from the viewer by cached_child.py.
#ifdef NDEBUG
#error Enable assertions for this fixture
#endif
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string_view>
#include <set>
#include <map>
#include <vector>
#include "../../indra/newview/llattachmentidentity.h"
#define llassert assert
#define llassert_always assert
using U32 = unsigned;
using U8 = unsigned char;
using S32 = int;
struct LLVector3
{
};
struct LLQuaternion
{
};
struct LLViewerRegion;
constexpr U32 U32_MAX = ~0u;
constexpr U32 LL_MAX_OUT_PACKET_ID = 0x01000000;
struct LLUUID
{
    static constexpr U32 null = 0;
    U32 value = 0;
    bool isNull() const { return value == null; }
    bool notNull() const { return value != null; }
    bool operator<(const LLUUID& rhs) const { return value < rhs.value; }
    bool operator==(const LLUUID&) const = default;
};
struct LLDataPackerBinaryBuffer;
namespace LLAttachmentTraffic
{
enum class Miss { Missing, CRC, Forced };
void miss(LLViewerRegion* region, U32 local, Miss) { assert(region && local); }
}
namespace LLAttachmentDelivery
{
unsigned invalidations = 0;
void checkCacheSlot(LLViewerRegion*, U32, U32, const LLDataPackerBinaryBuffer* incoming)
{
    if (!incoming) ++invalidations;
}
enum class Step { CacheRemoved, CacheHit, ActiveCache, ValidCache, CacheOrder, Duplicate };
enum class Unkeyed { CrcMiss, CacheMiss };
unsigned rejected = 0, cache_hits = 0, misses = 0;
void packed(LLViewerRegion* region, U32 local, const LLDataPackerBinaryBuffer* dp, Step step)
{
    assert(region && local && dp);
    rejected += step == Step::CacheOrder;
    cache_hits += step == Step::CacheHit;
}
void unkeyed(Unkeyed) { ++misses; }
enum class Route { Ordinary, Compressed, Cached };
unsigned receipts = 0, retirements = 0;
U32 last_local = 0, last_parent = 0, last_packet = 0;
LLUUID last_object;
Route last_route = Route::Ordinary;
void receipt(LLViewerRegion* instance, U32 local, const LLUUID& id, U32 parent, U32 packet, Route route)
{
    assert(instance && !id.isNull());
    ++receipts;
    last_object = id;
    last_local = local;
    last_parent = parent;
    last_packet = packet;
    last_route = route;
}
void retire(LLViewerRegion* instance, U32 local, const LLUUID& id, Step step)
{
    assert(step == Step::CacheRemoved);
    assert(instance && local && !id.isNull());
    ++retirements;
}
}
struct LLDataPackerBinaryBuffer
{
    U32 parent, local, crc = 100;
    LLUUID uuid{42};
};
struct Message
{
    U32 packet = 0;
    U32 getCurrentRecvPacketID() const { return packet; }
} message;
Message* gMessageSystem = &message;
#define LL_DEBUGS(tag) if (false) std::cerr
#define LL_ENDL std::endl
namespace LLStatViewer { constexpr int OBJECT_CACHE_HIT_RATE = 0; }
namespace LLUnits { struct Ratio { static int fromValue(int x) { return x; } }; }
void record(int, int) {}

struct LLViewerObject
{
    LLViewerRegion* region;
    U32 local;
    bool dead = false;
    bool mDrawable = false;
    bool isDead() const { return dead; }
    U32 getLocalID() const { return local; }
    LLViewerRegion* getRegion() const { return region; }
    void setRegion(LLViewerRegion*) { assert(false); }
    void loadFlags(U32) { assert(false); }
    using DP = LLDataPackerBinaryBuffer;
    static void unpackUUID(DP* p, LLUUID& id, const char*) { id = p->uuid; }
    static void unpackU32(DP* p, U32& value, std::string_view key)
    {
        value = key == "LocalID" ? p->local : p->crc;
    }
    static void unpackParentID(DP* p, U32& parent) { parent = p->parent; }
    static U32 extractSpatialExtents(DP* p, LLVector3&, LLVector3&, LLQuaternion&) { return p->parent; }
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
    LLDrawable* getDrawable() const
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
    U32 mLocalID, mParentID = 0, mState = INACTIVE;
    LLDataPackerBinaryBuffer incoming;
    bool mCancelledChild = false;
    U32 mLastCachePacket = U32_MAX;
    U32 mPairPacket = U32_MAX, mContentPacket = U32_MAX;
    bool mValid = true;
#include "pair.inc"
    Octree leaf;
    LLVOCacheEntry(U32 id, U32 parent) : mLocalID(id), incoming{parent, id} {}
    LLVOCacheEntry(U32 id, U32, LLDataPackerBinaryBuffer& dp) : mLocalID(id), incoming(dp) {}
    bool isChild() const { return mParentID > 0; }
    bool acceptCachePacket(U32, bool = false);
    U32 getCRC() const { return incoming.crc; }
    void updateEntry(U32, LLDataPackerBinaryBuffer& dp) { incoming = dp; }
    void recordDupe() {}
    void recordHit() {}
    void setUpdateFlags(U32) {}
    void removeOctreeEntry() {}
    unsigned enqueues = 0, boundsUpdates = 0;
    U32 getParentID() const { return mParentID; }
    U32 getLocalID() const { return mLocalID; }
    Octree* getEntry() { return &leaf; }
    LLDataPackerBinaryBuffer* getDP() { return &incoming; }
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
    LLViewerObject* previous = nullptr;
    LLViewerObject* findObject(LLUUID id) { return id.value == 42 ? previous : nullptr; }
    void killObject(LLViewerObject* obj) { obj->dead = true; }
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
    void killCacheEntry(LLVOCacheEntry*, bool = false, U32 = U32_MAX);
    bool retireReplacedEntry(LLVOCacheEntry*, const LLUUID&, U32);
    void unlinkCachedChild(LLVOCacheEntry*);
    void cancelPendingChild(U32, U32);
    void addToCreatedList(U32);
    bool updateCacheEntry(U32, LLViewerObject*&, const LLUUID&);
    LLViewerObject deferred{this, 2};
    unsigned requests = 0;
    LLViewerObject* addNewObject(LLVOCacheEntry* entry)
    {
        ++requests;
        entry->setState(LLVOCacheEntry::WAITING);
        data.mWaitingSet.insert(entry);
        return &deferred;
    }
    enum eCacheUpdateResult { CACHE_UPDATE_DUPE, CACHE_UPDATE_ADDED, CACHE_UPDATE_CHANGED, CACHE_UPDATE_CONFLICT };
    enum { CACHE_MISS_TYPE_NONE, CACHE_MISS_TYPE_TOTAL, CACHE_MISS_TYPE_CRC };
    unsigned mRegionCacheHitCount = 0;
    bool expecting_miss = false;
    void addCacheMiss(U32, int) { assert(expecting_miss); }
    eCacheUpdateResult cacheFullUpdate(LLDataPackerBinaryBuffer&, U32);
    bool probeCache(U32, U32, U32, unsigned char&);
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
struct Agent
{
    LLViewerRegion* region = nullptr;
    LLViewerRegion* getRegion() const { return region; }
} gAgent;

// The standard mapped path proceeds to scene object destruction outside this fixture.
static void unmappedKill(LLViewerRegion* regionp, U32 local_id, U32 packet, bool delete_object = true)
{
    U32 id = LLUUID::null;
    Message notice{packet};
    Message* mesgsys = &notice;
    do
    {
#include "unmapped.inc"
    } while (false);
}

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
    LLDataPackerBinaryBuffer moved{a.other.getLocalID(), a.child.getLocalID(), 101};
    a.cacheFullUpdate(moved, 0);
    if (invalidate)
    {
        a.parent.setValid(true);
        a.parent.incoming.parent = 0; // the cache slot now describes a world object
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

static void conversion(U32 state)
{
    Arrival a;
    a.arrive(a.parent, state);
    a.decodeBoundingInfo(&a.child);
    LLViewerObject* existing = state == Entry::WAITING ? &a.deferred : nullptr;
    assert(a.updateCacheEntry(2, existing, LLUUID{42}) && existing == &a.deferred);
    assert(a.requests == (state == Entry::WAITING ? 0u : 1u));
    assert(!a.getCacheEntry(2) && a.isNonCacheableObjectCreated(2));
    assert(a.parent.getNumOfChildren() == 0 && !a.scheduled());
    a.findOrphans(2);
    a.findOrphans(2);
    assert(a.scheduled() && a.child.enqueues == 1);
    Entry late{5, 2};
    a.decodeBoundingInfo(&late);
    assert(late.enqueues == 1);

    // Replacement full updates must not adopt a prior occupant's linkset.
    Arrival replacement;
    replacement.arrive(replacement.parent, state);
    replacement.decodeBoundingInfo(&replacement.child);
    LLViewerObject* none = nullptr;
    assert(replacement.updateCacheEntry(2, none, LLUUID{99}) && !none);
    replacement.findOrphans(2);
    assert(!replacement.scheduled() && !replacement.child.isValid() && replacement.requests == 0);

    Arrival move;
    move.arrive(move.parent, state);
    move.arrive(move.other, Entry::WAITING);
    move.decodeBoundingInfo(&move.child);
    auto* current = &move.deferred;
    assert(move.updateCacheEntry(2, current, LLUUID{})); // terse with no full ID
    move.child.incoming.parent = 4;
    move.decodeBoundingInfo(&move.child);
    move.findOrphans(2);
    assert(!move.scheduled());
    move.checkOnce(move.other);

    // Reparent after the old parent has already handed off to the queue.
    a.arrive(a.other, Entry::WAITING);
    a.child.incoming.parent = 4;
    a.decodeBoundingInfo(&a.child);
    assert(!a.scheduled() && a.other.getNumOfChildren() == 1);
    a.activate(&a.other);
    assert(a.scheduled() && a.child.enqueues == 2);
}

static void cancellation(bool probe)
{
    Arrival a;
    a.arrive(a.parent, Entry::WAITING);
    LLDataPackerBinaryBuffer notice{2, 3};
    auto announce = [&](U32 packet)
    {
        message.packet = packet;
        if (probe)
        {
            U8 miss = 99;
            assert(a.probeCache(3, 100, 0, miss) && miss == LLViewerRegion::CACHE_MISS_TYPE_NONE);
        }
        else
        {
            a.cacheFullUpdate(notice, 0);
        }
    };
    message.packet = LL_MAX_OUT_PACKET_ID - 4;
    a.child.setValid(false);
    namespace delivery = LLAttachmentDelivery;
    const auto before = delivery::receipts;
    announce(message.packet);
    assert(delivery::receipts == before + 1 && delivery::last_local == 3 && delivery::last_parent == 2);
    assert(delivery::last_object == LLUUID{42} && delivery::last_packet == message.packet);
    assert(delivery::last_route == (probe ? delivery::Route::Cached : delivery::Route::Compressed));
    assert(a.parent.getNumOfChildren() == 1);
    gAgent.region = &a;
    auto& pending = LLAttachmentIdentity::pending<LLUUID>();
    pending.visit(&a, 1.);
    pending.remember(LLUUID{42}, message.packet, "pending");
    unmappedKill(nullptr, 3, LL_MAX_OUT_PACKET_ID - 2);
    unmappedKill(&a, 3, LL_MAX_OUT_PACKET_ID - 2, false);
    Arrival elsewhere;
    unmappedKill(&elsewhere, 3, LL_MAX_OUT_PACKET_ID - 2);
    unmappedKill(&a, 3, LL_MAX_OUT_PACKET_ID - 6);
    assert(a.child.isValid());
    assert(!pending.empty() && !pending.superseded(LLUUID{42}, message.packet));
    const auto retired = delivery::retirements;
    unmappedKill(&a, 3, LL_MAX_OUT_PACKET_ID - 2);
    unmappedKill(&a, 3, LL_MAX_OUT_PACKET_ID - 2);
    assert(delivery::retirements == retired + 1);
    const auto cancelled = pending.take(LLUUID{42}, 1);
    assert(cancelled.packet == LL_MAX_OUT_PACKET_ID - 2 && cancelled.field.empty());
    pending.leave(&a);
    gAgent.region = nullptr;
    assert(!a.child.isValid() && a.parent.getNumOfChildren() == 0);
    const auto stale_before = delivery::rejected;
    const auto hits_before = delivery::cache_hits;
    announce(LL_MAX_OUT_PACKET_ID - 3);
    assert(delivery::rejected == stale_before + 1);
    assert(delivery::cache_hits == hits_before + (probe ? 1u : 0u));
    LLViewerObject* stale = nullptr;
    assert(!a.updateCacheEntry(3, stale, LLUUID{42}) && !stale);
    assert(!a.child.isValid()); // retransmission before the kill
    assert(delivery::receipts == before + 1);
    announce(1);
    announce(2);
    unmappedKill(&a, 3, LL_MAX_OUT_PACKET_ID - 1); // old removal after wrap
    assert(a.child.isValid() && a.parent.getNumOfChildren() == 1);
    a.checkOnce(a.parent);
    unmappedKill(&a, 3, 3); // scheduled, before object creation
    assert(!a.scheduled() && !a.child.isValid());
    announce(4);
    assert(a.scheduled() && a.child.enqueues == 2);
}

static void replaceParent(U32 state, bool compressed, bool early, U32 crc = 101)
{
    Arrival a;
    if (early) a.decodeBoundingInfo(&a.child);
    a.arrive(a.parent, state);
    if (!early) a.decodeBoundingInfo(&a.child);
    gObjectList.previous = &a.deferred;
    message.packet = 20;
    if (compressed)
    {
        LLDataPackerBinaryBuffer replacement{1, 2, crc, LLUUID{99}};
        assert(a.cacheFullUpdate(replacement, 0) == LLViewerRegion::CACHE_UPDATE_CHANGED);
        assert(a.parent.getDP()->uuid == LLUUID{99});
        assert(a.parent.isValid() && a.parent.isState(Entry::IN_QUEUE));
        a.activate(&a.parent);
    }
    else
    {
        LLViewerObject* none = nullptr;
        assert(a.updateCacheEntry(2, none, LLUUID{99}) && !none);
    }
    a.findOrphans(2);
    assert(!a.scheduled() && !a.child.isValid());
    assert(a.deferred.dead == (state == Entry::WAITING));
    gObjectList.previous = nullptr;
}

static void sameChecksumReuse(bool valid)
{
    namespace delivery = LLAttachmentDelivery;
    Arrival a;
    a.arrive(a.parent, Entry::WAITING);
    a.arrive(a.other, Entry::WAITING);
    if (valid) a.decodeBoundingInfo(&a.child);
    else a.child.setValid(false);
    const auto before = delivery::receipts;
    LLDataPackerBinaryBuffer replacement{4, 3, 100, LLUUID{99}};
    message.packet = 201;
    assert(a.cacheFullUpdate(replacement, 0) == LLViewerRegion::CACHE_UPDATE_CHANGED);
    assert(a.child.getDP()->uuid == LLUUID{99} && a.child.getCRC() == 100);
    assert(a.child.getContentPacket() == 201);
    assert(a.parent.getNumOfChildren() == 0 && a.other.getNumOfChildren() == 1);
    assert(delivery::receipts == before + 1 && delivery::last_object == LLUUID{99});
    assert(delivery::last_local == 3 && delivery::last_parent == 4);

    // Neither a real duplicate nor an older occupant can undo the handoff.
    message.packet = 202;
    assert(a.cacheFullUpdate(replacement, 0) == LLViewerRegion::CACHE_UPDATE_DUPE);
    assert(a.child.getContentPacket() == 201);
    LLDataPackerBinaryBuffer late{2, 3, 100, LLUUID{42}};
    message.packet = 200;
    const auto rejected = delivery::rejected;
    a.cacheFullUpdate(late, 0);
    assert(delivery::rejected == rejected + 1 && delivery::receipts == before + 1);
    assert(a.child.getDP()->uuid == LLUUID{99} && a.other.getNumOfChildren() == 1);
    message.packet = 203;
    U8 miss = 0;
    assert(a.probeCache(3, 100, 0, miss));
    assert(a.child.getPairPacket() == 203 && a.child.getContentPacket() == 201);
    a.activate(&a.parent);
    assert(!a.scheduled());
    a.checkOnce(a.other);
}

static void protectedIdentity()
{
    namespace delivery = LLAttachmentDelivery;
    for (U32 state : {Entry::ACTIVE, Entry::WAITING})
    {
        Arrival a;
        a.child.setState(state);
        a.child.leaf.drawn = true;
        const auto before = delivery::receipts;
        const auto invalidated = delivery::invalidations;
        LLDataPackerBinaryBuffer notice{2, 3, 100, LLUUID{99}};
        message.packet = 201;
        assert(a.cacheFullUpdate(notice, 0) == LLViewerRegion::CACHE_UPDATE_CONFLICT);
        assert(a.child.getDP()->uuid == LLUUID{42} && a.child.isState(state));
        assert(delivery::receipts == before);
        assert(delivery::invalidations == invalidated + 1);
        notice.uuid = LLUUID{42};
        assert(a.cacheFullUpdate(notice, 0) == LLViewerRegion::CACHE_UPDATE_DUPE);
        assert(delivery::invalidations == invalidated + 1);
    }
    Arrival a;
    a.child.setValid(false);
    LLDataPackerBinaryBuffer invalid{2, 3, 100, LLUUID{}};
    assert(a.cacheFullUpdate(invalid, 0) == LLViewerRegion::CACHE_UPDATE_CONFLICT);
    assert(!a.child.isValid() && a.child.getDP()->uuid == LLUUID{42});
    a.child.incoming.local = 9;
    LLDataPackerBinaryBuffer valid{2, 3, 100, LLUUID{42}};
    assert(a.cacheFullUpdate(valid, 0) == LLViewerRegion::CACHE_UPDATE_CHANGED);
    assert(a.child.getDP()->local == 3 && a.child.isValid());
}

static void orderedRemoval(bool newer)
{
    Arrival a;
    a.arrive(a.parent, Entry::IN_QUEUE);
    assert(a.parent.acceptCachePacket(10));
    a.child.setValid(false);
    LLDataPackerBinaryBuffer child{2, 3};
    message.packet = newer ? 13 : 11;
    a.cacheFullUpdate(child, 0);
    unmappedKill(&a, 2, 12);
    assert(!a.parent.isValid());
    assert(a.child.isValid() == newer);
    message.packet = 11;
    a.cacheFullUpdate(child, 0); // stale retransmission
    assert(a.child.isValid() == newer);
    message.packet = 14;
    LLDataPackerBinaryBuffer parent{1, 2};
    a.cacheFullUpdate(parent, 0);
    a.activate(&a.parent);
    assert(a.scheduled() == newer);
}

static void cancellationStress()
{
    Arrival a;
    a.child.setValid(false);
    LLDataPackerBinaryBuffer notice{2, 3};
    for (U32 packet = 0; packet < 2000; packet += 2)
    {
        message.packet = packet;
        a.cacheFullUpdate(notice, 0);
        assert(a.mOrphanMap.at(2).size() == 1);
        unmappedKill(&a, 3, packet + 1);
        assert(a.mOrphanMap.empty() && !a.child.isValid());
    }
    message.packet = LL_MAX_OUT_PACKET_ID / 2 + 3000;
    a.cacheFullUpdate(notice, 0);
    assert(a.child.isValid() && a.mOrphanMap.at(2).size() == 1);
}

static void protectedEntries()
{
    Arrival a;
    a.arrive(a.parent, Entry::WAITING);
    unmappedKill(&a, 2, 10);
    assert(a.parent.isValid());
    a.activate(&a.parent);
    unmappedKill(&a, 2, 11);
    assert(a.parent.isValid());
    unmappedKill(&a, 3, 12); // no known parent yet
    assert(a.child.isValid());
    a.child.setParentID(2);
    a.child.leaf.drawn = true;
    unmappedKill(&a, 3, 13);
    assert(a.child.isValid());
}

int main()
{
    {
        Arrival a;
        a.expecting_miss = true;
        const auto hits = LLAttachmentDelivery::cache_hits;
        const auto misses = LLAttachmentDelivery::misses;
        U8 miss = 0;
        assert(!a.probeCache(3, 200, 0, miss) && miss == LLViewerRegion::CACHE_MISS_TYPE_CRC);
        assert(!a.probeCache(89, 100, 0, miss) && miss == LLViewerRegion::CACHE_MISS_TYPE_TOTAL);
        assert(LLAttachmentDelivery::misses == misses + 2 && LLAttachmentDelivery::cache_hits == hits);
    }
    for (U32 state : {Entry::IN_QUEUE, Entry::WAITING})
    {
        deferred(state);
        conversion(state);
        for (bool compressed : {false, true})
        {
            replaceParent(state, compressed, true);
            replaceParent(state, compressed, false);
        }
        replaceParent(state, true, true, 100);
        replaceParent(state, true, false, 100);
        reparent(state, false);
        reparent(state, true);
    }

    sameChecksumReuse(false);
    sameChecksumReuse(true);
    protectedIdentity();
    cancellation(false);
    cancellation(true);
    // A non-cacheable parent can disappear between removal and reannouncement.
    Arrival lost;
    lost.data.mNonCacheableCreatedList.insert(2);
    lost.decodeBoundingInfo(&lost.child);
    lost.data.mNonCacheableCreatedList.erase(2);
    unmappedKill(&lost, 3, 10);
    message.packet = 11;
    LLDataPackerBinaryBuffer notice{2, 3};
    lost.cacheFullUpdate(notice, 0);
    lost.findOrphans(2);
    assert(lost.scheduled());

    cancellationStress();
    protectedEntries();
    orderedRemoval(true);
    orderedRemoval(false);

    Arrival early;
    early.decodeBoundingInfo(&early.child);
    assert(early.mOrphanMap.count(2) == 1);
    early.arrive(early.parent, Entry::IN_QUEUE);
    early.findOrphans(2);
    assert(!early.scheduled() && early.mOrphanMap.empty());
    assert(early.parent.getNumOfChildren() == 1);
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

    std::puts("Cached delivery, reparenting, conversion, cancellation, packet wrap and ID reuse passed");
}
