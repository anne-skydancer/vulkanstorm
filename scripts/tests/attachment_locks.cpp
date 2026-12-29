// SPDX-License-Identifier: GPL-3.0-or-later
// Supply only the scene, clock and viewer services used by watchdog.inc.
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <list>
#include <map>
#include <vector>

using S32 = int;
using F64 = double;
struct LLUUID
{
    int value;
    LLUUID(int id = 0) : value(id) {}
    auto operator<=>(const LLUUID&) const = default;
    bool isNull() const { return value == 0; }
    bool notNull() const { return !isNull(); }
    static const LLUUID null;
};
const LLUUID LLUUID::null;
using uuid_vec_t = std::vector<LLUUID>;
enum ERlvWearMask { RLV_WEAR_ADD, RLV_WEAR_REPLACE };
enum { RLV_LOCK_ANY, RLV_LOCK_ADD, _PREHASH_AgentData, _PREHASH_AgentID, _PREHASH_SessionID,
       _PREHASH_ObjectData, _PREHASH_ObjectLocalID };
struct LLInventoryItem {};
struct LLViewerObject
{
    LLUUID root, item;
    int point = 1;
    const LLUUID& getID() const { return root; }
    const LLUUID& getAttachmentItemID() const { return item; }
    int getLocalID() const { return root.value + 100; }
};
struct LLViewerJointAttachment
{
    using attachedobjs_vec_t = std::vector<LLViewerObject*>;
    attachedobjs_vec_t mAttachedObjects;
    bool locked = true;
} joint;
struct LLVOAvatar
{
    using attachment_map_t = std::map<int, LLViewerJointAttachment*>;
    attachment_map_t mAttachmentPoints{{1, &joint}};
} avatar;
auto* gAgentAvatarp = &avatar;
bool isAgentAvatarValid() { return true; }
struct RlvAttachPtLookup
{
    static int getAttachPointIndex(const LLViewerObject* object) { return object->point; }
    static int getAttachPointIndex(const LLViewerJointAttachment*) { return 1; }
    static LLViewerJointAttachment* getAttachPoint(int idx) { return avatar.mAttachmentPoints.at(idx); }
};
struct
{
    bool hasLockedAttachmentPoint(int) { return true; }
    bool isLockedAttachmentPoint(const LLViewerJointAttachment* point, int) { return point->locked; }
    bool isLockedAttachment(const LLViewerObject*) { return false; }
} gRlvAttachmentLocks;
struct RlvBehaviourNotifyHandler
{
    static inline bool allowed;
    static void onAttach(const LLViewerJointAttachment*, bool ok) { allowed = ok; }
    static void onReattach(const LLViewerJointAttachment*, bool) {}
    static void onDetach(const LLViewerJointAttachment*, bool) {}
};
struct
{
    std::vector<int> detached;
    void newMessage(const char*) {}
    void nextBlockFast(int) {}
    void addUUIDFast(int, LLUUID) {}
    void addU32Fast(int, int local_id) { detached.push_back(local_id); }
    void sendReliable(int) {}
} wire;
auto* gMessageSystem = &wire;
struct
{
    LLUUID getID() { return 10; }
    LLUUID getSessionID() { return 11; }
    int getRegionHost() { return 2; }
} gAgent;
struct LLFrameTimer
{
    static inline F64 now;
    static F64 getElapsedSeconds() { return now; }
};
struct LLEventTimer
{
    LLEventTimer(int) {}
    virtual ~LLEventTimer() = default;
    virtual bool tick() = 0;
};
template<typename T> struct LLSingleton
{
    static T& instance() { static T service; return service; }
};
struct FSLSLBridge : LLSingleton<FSLSLBridge> { bool canDetach(LLUUID) { return false; } };
struct LLAttachmentsMgr : LLSingleton<LLAttachmentsMgr>
{
    uuid_vec_t restored;
    void addAttachmentRequest(LLUUID item, int, bool, bool) { restored.push_back(item); }
};
struct
{
    const LLInventoryItem* getItem(LLUUID id)
    {
        static LLInventoryItem item;
        return id.notNull() ? &item : nullptr;
    }
} gInventory;
namespace RlvSettingNames { constexpr int WearReplaceUnlocked = 0; }
struct { template<typename T> T get(int) { return T{}; } } gSavedSettings;
#define LLSINGLETON_EMPTY_CTOR(name) protected: name() = default
#define RLV_ASSERT assert
#include "watchdog.inc"

struct Watchdog : RlvAttachmentLockWatchdog
{
    Watchdog()
    {
        joint = {};
        wire.detached.clear();
        LLAttachmentsMgr::instance().restored.clear();
        LLFrameTimer::now = 0;
        RlvBehaviourNotifyHandler::allowed = false;
    }
    void arrive(LLViewerObject& object)
    {
        joint.mAttachedObjects.push_back(&object);
        onAttach(&object, &joint);
    }
    bool pending() const { return !m_PendingAttach.empty(); }
    bool wearing() const { return !m_PendingWear.empty(); }
};

void late_identity()
{
    for (bool resolves : {true, false})
    {
        Watchdog watchdog;
        LLViewerObject existing{31, 0}, incoming{32, 2};
        joint.mAttachedObjects = {&existing};
        watchdog.onWearAttachment(incoming.item, RLV_WEAR_ADD);
        if (resolves)
        {
            existing.item = 1;
            watchdog.onAttach(&existing, &joint);
        }
        watchdog.arrive(incoming);
        if (wire.detached != std::vector<int>{incoming.getLocalID()} || watchdog.pending())
        {
            std::cerr << "Expected only local ID " << incoming.getLocalID() << " detached. Actual";
            for (int id : wire.detached) std::cerr << ' ' << id;
            std::cerr << ", reattachment pending=" << watchdog.pending() << '\n';
            std::exit(1);
        }
        assert(!RlvBehaviourNotifyHandler::allowed);
    }
    std::cout << "ADD-locked point preserved the pre-existing root with or without late identity.\n";
}

void restore_missing()
{
    for (bool known : {false, true})
    for (bool resolves : {false, true})
    {
        Watchdog watchdog;
        LLViewerObject old{31, known ? 1 : 0}, incoming{32, 2};
        joint.mAttachedObjects = {&old};
        watchdog.onWearAttachment(incoming.item, RLV_WEAR_ADD);
        if (!known && resolves)
        {
            old.item = 1;
            watchdog.onAttach(&old, &joint);
        }
        joint.mAttachedObjects.clear();
        watchdog.arrive(incoming);
        assert(wire.detached == std::vector<int>{incoming.getLocalID()});
        assert(watchdog.pending() == (known || resolves));
        LLFrameTimer::now = 16;
        watchdog.onTimer();
        const auto& restores = LLAttachmentsMgr::instance().restored;
        assert(restores == (known || resolves ? uuid_vec_t{1} : uuid_vec_t{}));
        if (known || resolves)
        {
            LLViewerObject restored{33, 1};
            watchdog.arrive(restored);
            assert(!watchdog.pending() && wire.detached.size() == 1);
        }
    }
}

void concurrent_wears()
{
    for (bool reverse : {true, false})
    {
        Watchdog watchdog;
        LLViewerObject a{31, 0}, b{32, 0}, known{33, 3}, x{34, 4}, y{35, 5};
        joint.mAttachedObjects = {&known, &a, &b};
        watchdog.onWearAttachment(x.item, RLV_WEAR_ADD);
        watchdog.onWearAttachment(y.item, RLV_WEAR_ADD);
        auto& first = reverse ? b : a;
        auto& second = reverse ? a : b;
        first.item = 1;
        watchdog.onAttach(&first, &joint);
        watchdog.arrive(x);
        assert(wire.detached == std::vector<int>{x.getLocalID()} && !watchdog.pending());
        watchdog.onDetach(&x, &joint);
        joint.mAttachedObjects.pop_back();
        second.item = 2;
        watchdog.onAttach(&second, &joint);
        watchdog.arrive(y);
        assert(wire.detached == std::vector<int>({x.getLocalID(), y.getLocalID()}));
        assert(!watchdog.pending() && !watchdog.wearing());
    }
    {
        // A known owner retires and a previously unidentified replacement
        // proves it is the same item. Each inventory item counts only once.
        Watchdog watchdog;
        LLViewerObject old{31, 1}, replacement{32, 0}, incoming{33, 3};
        joint.mAttachedObjects = {&old, &replacement};
        watchdog.onWearAttachment(incoming.item, RLV_WEAR_ADD);
        joint.mAttachedObjects = {&replacement};
        replacement.item = 1;
        watchdog.onAttach(&replacement, &joint);
        watchdog.arrive(incoming);
        assert(wire.detached == std::vector<int>{incoming.getLocalID()} && !watchdog.pending());
    }
    {
        // A prior denied wear is not a candidate for another rollback.
        Watchdog watchdog;
        LLViewerObject first{31, 0}, second{32, 2};
        watchdog.onWearAttachment(1, RLV_WEAR_ADD);
        joint.mAttachedObjects.push_back(&first);
        watchdog.onWearAttachment(second.item, RLV_WEAR_ADD);
        first.item = 1;
        watchdog.onAttach(&first, &joint);
        assert(!RlvBehaviourNotifyHandler::allowed);
        watchdog.onDetach(&first, &joint);
        joint.mAttachedObjects.clear();
        watchdog.arrive(second);
        assert(!watchdog.pending() && !watchdog.wearing());
        assert(wire.detached == std::vector<int>({first.getLocalID(), second.getLocalID()}));
    }
}

void controls()
{
    for (bool known : {false, true})
    {
        Watchdog watchdog;
        LLViewerObject old{31, known ? 1 : 0};
        joint.mAttachedObjects = {&old};
        watchdog.onWearAttachment(1, RLV_WEAR_ADD);
        old.item = 1;
        watchdog.onAttach(&old, &joint);
        assert(RlvBehaviourNotifyHandler::allowed && wire.detached.empty());
        assert(!watchdog.pending() && !watchdog.wearing());
    }
    for (auto action : {RLV_WEAR_ADD, RLV_WEAR_REPLACE})
    {
        Watchdog watchdog;
        LLViewerObject old{31, 1}, incoming{32, 2};
        joint.locked = false;
        joint.mAttachedObjects = {&old};
        watchdog.onWearAttachment(incoming.item, action);
        watchdog.arrive(incoming);
        assert(RlvBehaviourNotifyHandler::allowed && !watchdog.pending());
        assert(wire.detached == (action == RLV_WEAR_ADD ? std::vector<int>{} : std::vector<int>{old.getLocalID()}));
    }
    {
        Watchdog watchdog;
        LLViewerObject unknown{31, 0}, incoming{32, 2};
        watchdog.onWearAttachment(incoming.item, RLV_WEAR_ADD);
        joint.mAttachedObjects.push_back(&unknown);
        watchdog.arrive(incoming);
        assert(wire.detached == std::vector<int>{incoming.getLocalID()} && !watchdog.pending());
        watchdog.onDetach(&incoming, &joint);
        assert(watchdog.onTimer());
    }
    {
        Watchdog watchdog;
        LLViewerObject existing{31, 0};
        joint.mAttachedObjects = {&existing};
        watchdog.onWearAttachment(2, RLV_WEAR_ADD);
        LLFrameTimer::now = 61;
        assert(watchdog.onTimer() && !watchdog.wearing());
        existing.item = 1;
        watchdog.onAttach(&existing, &joint);
        assert(wire.detached.empty() && !watchdog.pending());
    }
}

int main()
{
    late_identity();
    restore_missing();
    concurrent_wears();
    controls();
    std::cout << "Missing owners, concurrent wears, deduplication, expiry, Add and Replace controls passed.\n";
}
