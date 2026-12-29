// SPDX-License-Identifier: GPL-3.0-or-later
// Extracted viewer parenting, scene links and orphan lists. The decoded packet,
// renderer, selection, region and UUID table are stand-ins.
#ifdef NDEBUG
#error Enable assertions for this fixture
#endif
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <vector>
#include "../../indra/newview/llattachmentidentity.h"

using U32 = unsigned;
using U64 = uint64_t;
using S32 = int;
using LLUUID = unsigned;
#define llassert assert
#define LL_DEBUGS(...) if (false) std::cerr
#define LL_WARNS(...) std::cerr
#define LL_ENDL std::endl
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK
enum { OUT_FULL, OUT_TERSE_IMPROVED, OUT_FULL_COMPRESSED, OUT_FULL_CACHED };
enum { MOVED = 1, SILHOUETTE = 2 };
namespace LLXform { enum { MOVED = 1, SILHOUETTE = 2 }; }
struct LLViewerObject;
struct LLDrawable
{
    enum { FORCE_INVISIBLE, REBUILD_ALL, REBUILD_VOLUME };
    bool invisible = false, ready = true;
    bool notNull() const { return ready; }
    bool isActive() const { return false; }
    bool isDead() const { return false; }
    bool getVObj() const { return true; }
    bool isState(int) const { return invisible; }
    void setState(int) { invisible = true; }
    void clearState(int) { invisible = false; }
    LLDrawable* operator->() { return this; }
};
struct Pipeline
{
    void markMoved(LLDrawable&, bool = true) {}
    void markRebuild(LLDrawable&, int) {}
} gPipeline;
struct Host
{
    U32 getAddress() const { return 1; }
    U32 getPort() const { return 1; }
};
struct LLViewerRegion
{
    Host getHost() { return {}; }
    void findOrphans(U32) {}
    void addCacheMissFull(U32) { assert(false); }
} region;
struct Message
{
    U32 packet = 0;
    U32 getSenderIP() const { return 1; }
    U32 getSenderPort() const { return 1; }
    U32 getCurrentRecvPacketID() const { return packet; }
} message;
Message* gMessageSystem = &message;
struct LLPrimitive
{
    LLViewerObject* mParent = nullptr;
    LLViewerObject* getParent() { return mParent; }
    bool setParent(LLViewerObject* p) { mParent = p; return true; }
};
struct LLViewerObject : LLPrimitive
{
    using child_list_t = std::vector<LLViewerObject*>;
    child_list_t mChildList;
    LLViewerRegion* mRegionp = &region;
    LLDrawable mDrawable;
    LLUUID mID;
    U32 mLocalID, mLatestRecvPacketID = LLAttachmentIdentity::NONE, mSeatCount = 0;
    bool mOrphaned = false, hidden = false, mbCanSelect = true, attachment = false;
    U32 mAttachmentMetadataPacket = LLAttachmentIdentity::NONE;
    U32 cached_packet = LLAttachmentIdentity::NONE, cached_content = LLAttachmentIdentity::NONE;
    struct AgentPtr { LLViewerObject* get() const { return nullptr; } } gAgentAvatarp;
    bool isAttachment() const { return attachment; }
    void visit(LLViewerRegion* regionp)
    {
#include "visit.inc"
        mRegionp = regionp;
    }
    explicit LLViewerObject(U32 id) : mID(id), mLocalID(id) {}
    LLUUID getID() const { return mID; }
    U32 getLocalID() const { return mLocalID; }
    LLViewerRegion* getRegion() const { return mRegionp; }
    bool isDead() const { return false; }
    bool isOrphaned() const { return mOrphaned; }
    bool isAvatar() const { return false; }
    bool isSelected() const { return false; }
    bool isOnMap() const { return false; }
    bool onActiveList() const { return false; }
    void setOnActiveList(bool) {}
    void afterReparent() {}
    int getPCodeString() const { return 0; }
    int getPositionGlobal() const { return 0; }
    int getPositionAgent() const { return 0; }
    void hideExtraDisplayItems(bool value) { hidden = value; }
    void setChanged(int) {}
    bool setDrawableParent(LLDrawable&) { return true; }
    bool setDrawableParent(LLDrawable*) { return true; }
    bool setParent(LLViewerObject*);
    void addChild(LLViewerObject*);
    void removeChild(LLViewerObject*);
    U32 update(U32 parent_id, U32 packet, int update_type = OUT_FULL);
};
#include "links.inc"
struct LLSelectNode { bool mIndividualSelection = false; };
struct LLSelectMgr
{
    static LLSelectMgr* getInstance() { static LLSelectMgr obj; return &obj; }
    LLSelectMgr* getSelection() { return this; }
    LLSelectNode* findNode(LLViewerObject*) { return nullptr; }
    void deselectObjectAndFamily(LLViewerObject*) {}
    void selectObjectAndFamily(LLViewerObject*) {}
};
struct LLViewerObjectList
{
    struct OrphanInfo
    {
        OrphanInfo();
        OrphanInfo(U64, LLUUID);
        bool operator==(const OrphanInfo&) const;
        bool operator!=(const OrphanInfo&) const;
        U64 mParentInfo;
        LLUUID mChildInfo;
    };
    std::map<LLUUID, LLViewerObject*> mUUIDObjectMap;
    std::set<LLUUID> mDeadObjects;
    std::vector<U64> mOrphanParents;
    std::vector<OrphanInfo> mOrphanChildren;
    S32 mNumOrphans = 0;
    size_t mNumDeadObjects = 0;
    void removeFromLocalIDTable(LLViewerObject*) {}
    void removeFromActiveList(LLViewerObject*) {}
    void removeFromMap(LLViewerObject*) {}
    void killObject(LLViewerObject*) { assert(false); }
    void getUUIDFromLocal(LLUUID& id, U32 local, U32, U32) { id = local; }
    U64 getIndex(U32 local, U32 ip, U32) { return (U64(ip) << 32) | local; }
    LLViewerObject* findObject(LLUUID id)
    {
        auto it = mUUIDObjectMap.find(id);
        return it == mUUIDObjectMap.end() ? nullptr : it->second;
    }
    void arrive(LLViewerObject& object)
    {
        mUUIDObjectMap[object.getID()] = &object;
        findOrphans(&object, 1, 1);
    }
    void cleanupReferences(LLViewerObject*);
    void cancelOrphan(LLViewerObject*);
    void orphanize(LLViewerObject*, U32, U32, U32);
    void findOrphans(LLViewerObject*, U32, U32);
} gObjectList;
namespace LLAttachmentDelivery
{
enum class Route { Ordinary, Compressed, Cached };
enum class Step { LiveOrder };
unsigned rejected = 0;
void note(LLViewerRegion* instance, U32 local, const LLUUID& id, Step step)
{
    assert(instance == &region && id == local && step == Step::LiveOrder);
    ++rejected;
}
unsigned receipts = 0, waits = 0, resolutions = 0, retirements = 0;
U32 received_local = 0, received_parent = 0, received_packet = 0;
Route received_route = Route::Cached;
LLViewerRegion* expected_region = &region;
void receipt(LLViewerRegion* instance, U32 local, const LLUUID& id, U32 parent, U32 packet, Route route)
{
    assert(instance == expected_region && id == local);
    ++receipts;
    received_local = local;
    received_parent = parent;
    received_packet = packet;
    received_route = route;
}
void wait(LLViewerObject* child, U32 parent)
{
    assert(child->isOrphaned() && parent);
    ++waits;
}
void resolved(LLViewerObject* child, LLViewerObject* parent)
{
    assert(!child->isOrphaned() && child->getParent() == parent);
    ++resolutions;
}
void retire(LLViewerRegion* instance, U32 local, const LLUUID& id)
{
    assert(instance == &region && id == local);
    ++retirements;
}
}
#include "orphan.inc"
#include "cleanup.inc"

U32 LLViewerObject::update(U32 parent_id, U32 packet, int update_type)
{
    message.packet = packet;
    Message* mesgsys = update_type == OUT_FULL_CACHED ? nullptr : &message;
    LLViewerObject* cur_parentp = getParent();
    U32 retval = 0;
#include "parenting.inc"
    return b_changed_status;
}

int main()
{
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { ++failures; std::cerr << "FAIL " << what << '\n'; }
    };
    namespace delivery = LLAttachmentDelivery;
    namespace identity = LLAttachmentIdentity;
    static_assert(identity::older(0x00fffffe, 1) && !identity::older(1, 0x00fffffe));
    static_assert(identity::older(0, 1) && !identity::older(0x00fffffe, identity::NONE));
    static_assert(!identity::older(10, 10) && !identity::older(10, 10 + identity::REORDER_WINDOW));
    static_assert(identity::isItemField("AttachItemID STRING RW SV 1"));
    static_assert(identity::isItemField("  AttachItemID\tSTRING"));
    static_assert(!identity::isItemField("AttachItemID2 STRING RW SV 1"));
    identity::PendingPairs<LLUUID> pairs;
    int visit = 0, neighbor = 0;
    pairs.visit(&visit, 1.);
    pairs.remember(1, 0x00fffffe, "first");
    pairs.remember(1, 1, {});
    pairs.remember(1, 0x00ffffff, "stale");
    check(pairs.superseded(1, 0x00ffffff), "removal covers a late pair across packet wrap");
    const auto removal = pairs.take(1, 2);
    check(removal.packet == 1 && removal.field.empty() && pairs.empty(), "removal consumed once");
    pairs.remember(2, 4, "current");
    pairs.leave(&neighbor);
    check(pairs.take(2, identity::NONE).packet == identity::NONE && !pairs.empty(),
          "unconfirmed disk replay cannot steal a live early pair");
    check(pairs.take(2, 3).field == "current", "unrelated region departure preserves early identity");
    pairs.remember(3, 5, "old");
    pairs.visit(&visit, 2.);
    check(pairs.empty(), "same region address, fresh visit");
    pairs.remember(4, 6, "old");
    pairs.leave(&visit);
    check(pairs.empty(), "departure clears early identity");
    pairs.visit(&visit, 3.);
    pairs.remember(5, 6, "old");
    check(pairs.take(5, 6 + identity::REORDER_WINDOW).packet == identity::NONE, "ancient identity excluded");
    pairs.remember(6, 8, "old");
    pairs.forget(6);
    pairs.remember(6, 9, std::string(257, 'x'));
    check(pairs.empty(), "retirement and oversized field");
    for (U32 id = 1; id <= 1024; ++id) pairs.remember(id, id, "valid");
    U32 retained = 0;
    for (U32 id = 1; id <= 1024; ++id)
        if (pairs.take(id, 1025).packet != identity::NONE) ++retained;
    check(retained == 256 && pairs.empty(), "bounded pre-root storage");
    // Exercise the real metadata and packed-state decisions without a network or drawable.
    struct Circuit
    {
        U32 packet, host;
        U32 getCurrentRecvPacketID() const { return packet; }
        U32 getSender() const { return host; }
        U32 getHost() const { return 1; }
        const Circuit* getRegion() const { return this; }
        const Circuit* get() const { return this; }
        bool accepts(U32 latest, U32 metadata, bool live, U32& point, bool self = true,
                     U32 cached_content = LLAttachmentIdentity::NONE) const
        {
            const auto* mesgsys = live ? this : nullptr;
            const U32 cached_packet = packet, mLatestRecvPacketID = latest, mAttachmentMetadataPacket = metadata;
            const auto& gAgentAvatarp = *this;
            const auto* cur_parentp = self ? this : nullptr;
            auto& mAttachmentState = point;
            constexpr U32 state = 3;
#include "metadata.inc"
            return accept_names;
        }
    };
    U32 point = 0;
    constexpr auto unknown = identity::NONE;
    check(!Circuit{unknown, 1}.accepts(unknown, unknown, false, point, false) && point == 3,
          "cold disk cache supplies state without authorizing item identity");
    point = 1;
    check(!Circuit{9, 1}.accepts(10, unknown, true, point) && point == 1, "stale live packed state");
    check(!Circuit{11, 2}.accepts(10, unknown, true, point) && point == 1, "wrong region source");
    check(!Circuit{11, 1}.accepts(10, 10, false, point) && point == 1, "CRC cannot overwrite current self state");
    check(Circuit{11, 1}.accepts(10, unknown, false, point) && point == 1, "confirmed identity fills only a gap");
    check(!Circuit{12, 1}.accepts(10, 10, false, point, true, 9) && point == 1,
          "new CRC does not make old packed metadata newer");
    check(Circuit{12, 1}.accepts(10, 10, false, point, true, 11) && point == 3,
          "new full compressed metadata reaches an existing root");
    point = 1;
    check(!Circuit{12, 1}.accepts(2, 1, false, point, true, 0x00ffffff) && point == 1,
          "new CRC does not make old packed metadata newer over wrap");
    check(Circuit{11, 1}.accepts(10, 10, true, point) && point == 3, "new live update can move an attachment");
    for (int type : {OUT_FULL, OUT_FULL_COMPRESSED, OUT_FULL_CACHED})
    {
        gObjectList = {};
        LLViewerObject child(3), old(1), current(2);
        gObjectList.arrive(child);
        const auto before = delivery::receipts;
        child.update(1, 1, type);
        child.update(1, 2, type);
        if (type == OUT_FULL_CACHED)
        {
            check(delivery::receipts == before, "cached creation does not record a second receipt");
        }
        else
        {
            const auto route = type == OUT_FULL ? delivery::Route::Ordinary : delivery::Route::Compressed;
            check(delivery::receipts == before + 2 && delivery::received_route == route &&
                  delivery::received_local == 3 && delivery::received_parent == 1 &&
                  delivery::received_packet == 2, "receipt identity, parent, packet and route");
        }
        check(child.mOrphaned && child.mDrawable.invisible && gObjectList.mNumOrphans == 1, "duplicate wait");
        gObjectList.arrive(current);
        child.update(2, 3, type);
        check(child.getParent() == &current && !child.mOrphaned && !child.mDrawable.invisible
              && gObjectList.mNumOrphans == 0, "direct adoption revokes wait and clears invisibility");
        gObjectList.arrive(old);
        check(child.getParent() == &current && old.mChildList.empty(), "late former parent cannot reclaim child");

        gObjectList = {};
        LLViewerObject moving(4), first(5), second(6);
        gObjectList.arrive(moving);
        moving.update(5, 5, type);
        moving.update(6, 6, type);
        check(gObjectList.mNumOrphans == 1 && gObjectList.mOrphanParents.size() == 1, "single pending target");
        gObjectList.arrive(first);
        check(!moving.getParent() && moving.isOrphaned(), "previous missing parent cannot adopt");
        gObjectList.arrive(second);
        check(moving.getParent() == &second && !moving.isOrphaned(), "new target adopts");

        gObjectList = {};
        LLViewerObject detached(7), former(8);
        gObjectList.arrive(detached);
        detached.update(8, 8, type);
        detached.update(0, 9, type);
        gObjectList.arrive(former);
        check(!detached.getParent() && !detached.isOrphaned() && !detached.hidden, "detachment cancels wait");

        gObjectList = {};
        LLViewerObject dead(9), replacement(9), late(10);
        gObjectList.arrive(dead);
        dead.update(10, 10, type);
        const auto prior_retirements = delivery::retirements;
        gObjectList.cleanupReferences(&dead);
        check(delivery::retirements == prior_retirements + 1, "retire on death");
        check(gObjectList.mNumOrphans == 0 && gObjectList.mOrphanParents.empty(), "death removes orphan entry");
        gObjectList.arrive(replacement);
        gObjectList.arrive(late);
        check(!replacement.getParent(), "returning UUID cannot inherit old wait");
    }
    gObjectList = {};
    LLViewerObject child(1), live(2), late(3);
    gObjectList.arrive(child);
    gObjectList.arrive(live);
    child.update(2, 22);
    const auto receipts = delivery::receipts;
    const auto resolutions = delivery::resolutions;
    const auto before_reject = delivery::rejected;
    child.update(3, 21);
    check(delivery::rejected == before_reject + 1, "stale full update records order rejection");
    child.update(3, 23, OUT_TERSE_IMPROVED);
    check(delivery::receipts == receipts && delivery::resolutions == resolutions && child.mLatestRecvPacketID == 23,
          "stale and terse updates skip parent evidence, terse still advances motion order");
    gObjectList.arrive(late);
    check(child.getParent() == &live && !child.isOrphaned(), "older packet cannot override newer assignment");
    gObjectList = {};
    LLViewerObject a(10), b(11), target(12);
    gObjectList.arrive(a);
    gObjectList.arrive(b);
    a.update(12, 1);
    b.update(12, 2);
    a.update(0, 3);
    check(gObjectList.mNumOrphans == 1 && gObjectList.mOrphanParents.size() == 1, "shared parent still awaited");
    const auto wakes = delivery::resolutions;
    gObjectList.arrive(target);
    check(!a.getParent() && b.getParent() == &target && delivery::resolutions == wakes + 1 &&
          !b.mDrawable.invisible && !b.hidden && gObjectList.mNumOrphans == 0, "last sibling wakes exactly once");

    gObjectList = {};
    LLViewerObject missing(20), available(21);
    gObjectList.arrive(missing);
    missing.update(21, 4);
    gObjectList.mUUIDObjectMap.clear();
    gObjectList.arrive(available);
    check(gObjectList.mNumOrphans == 0 && gObjectList.mOrphanParents.empty(), "missing child counted once");

    gObjectList = {};
    LLViewerObject rolling(22), parent(23);
    gObjectList.arrive(rolling);
    rolling.update(23, 0x00fffffe);
    rolling.update(0, 1);
    rolling.update(23, 0x00ffffff); // late pre-wrap parent cannot reclaim the root
    gObjectList.arrive(parent);
    check(!rolling.getParent() && !rolling.mOrphaned && rolling.mLatestRecvPacketID == 1,
          "new assignment across packet wrap");
    for (bool worn : {false, true})
    for (bool confirmed : {false, true})
    {
        gObjectList = {};
        LLViewerObject item(24), previous(25), destination(26);
        item.attachment = worn;
        gObjectList.arrive(item);
        gObjectList.arrive(previous);
        gObjectList.arrive(destination);
        item.update(25, 100);
        item.update(25, 102, OUT_TERSE_IMPROVED);
        item.update(26, 101);
        check(item.getParent() == &previous, "a late full must respect the newer terse sequence");
        if (confirmed)
        {
            item.cached_packet = 103;
            item.cached_content = 99;
        }
        item.update(26, 0, OUT_FULL_CACHED);
        check(item.getParent() == (worn ? &previous : &destination) && item.mLatestRecvPacketID == 102,
              "cache ordering protects worn roots without changing ordinary scene parenting");
        item.cached_packet = item.cached_content = 104;
        item.update(26, 0, OUT_FULL_CACHED);
        check(item.getParent() == &destination && item.mLatestRecvPacketID == (worn ? 104u : 102u),
              "only attachments take a fresh packed packet into the live sequence");
        item.mAttachmentMetadataPacket = 104;
        item.visit(&region);
        check(item.mAttachmentMetadataPacket == 104, "same-region reassignment keeps metadata order");
        LLViewerRegion nextRegion;
        item.visit(&nextRegion);
        check(item.mLatestRecvPacketID == unknown && item.mAttachmentMetadataPacket == unknown,
              "crossing clears both circuit order markers");
        previous.visit(&nextRegion);
        delivery::expected_region = &nextRegion;
        item.update(25, 1);
        delivery::expected_region = &region;
        check(item.getParent() == &previous && item.mLatestRecvPacketID == 1,
              "a fresh region can start with a lower packet number");
    }
    // Mixed arrival burst with half of the drawables still deferred. All 80
    // initially wait for the same parent, then transfer, detach or disappear.
    gObjectList = {};
    LLViewerObject former(300), direct(301), deferred(302);
    std::vector<LLViewerObject> children;
    children.reserve(80);
    for (U32 i = 0; i < 80; ++i)
    {
        auto& next = children.emplace_back(100 + i);
        next.mDrawable.ready = (i / 4) % 2 == 0;
        gObjectList.arrive(next);
        next.update(300, 10);
    }
    gObjectList.arrive(direct);
    for (auto& next : children)
    {
        switch (next.getLocalID() % 4)
        {
        case 0: next.update(301, 11); break;
        case 1: next.update(302, 11); break;
        case 2: next.update(0, 11); break;
        case 3: gObjectList.cleanupReferences(&next); break;
        }
    }
    check(gObjectList.mNumOrphans == 20 && gObjectList.mOrphanParents.size() == 1, "burst pending count");
    gObjectList.arrive(former);
    gObjectList.arrive(deferred);
    check(former.mChildList.empty() && direct.mChildList.size() == 20 && deferred.mChildList.size() == 20 &&
          !gObjectList.mNumOrphans && gObjectList.mOrphanChildren.empty() && gObjectList.mOrphanParents.empty(),
          "burst keeps current links and retires all waits");
    for (const auto& next : children)
    {
        if (next.getLocalID() % 4 != 3)
        {
            check(!next.isOrphaned() && !next.hidden && !next.mDrawable.invisible, "surviving child released");
        }
    }
    std::cout << failures << " ordinary orphan replay failures\n";
    return failures ? 1 : 0;
}
