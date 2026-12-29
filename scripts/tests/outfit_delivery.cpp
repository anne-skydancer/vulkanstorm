// SPDX-License-Identifier: GPL-3.0-or-later
// Mock time, objects, inventory and the wire. outfit.inc supplies the real
// LLAttachmentsMgr, its idle loop and LLAppearanceMgr's object callbacks.
#include "../../indra/newview/lloutfitcheck.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <compare>
#include <cstdint>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>
#ifdef NDEBUG
#error The outfit replay requires assertions enabled
#endif

using U8 = unsigned char;
using S32 = int;
using F32 = float;
using F64 = double;
using LLNotificationPtr = std::shared_ptr<int>;
struct LLUUID
{
    int n = 0;
    LLUUID(int id = 0) : n(id) {}
    auto operator<=>(const LLUUID&) const = default;
    bool isNull() const { return !n; }
    std::uint64_t getDigest64() const { return static_cast<std::uint64_t>(n); }
    void set(const char* value, bool emit) { assert(!emit); n = std::stoi(value); }
    void generate() { n = 100; }
    std::string asString() const { return std::to_string(n); }
};
std::ostream& operator<<(std::ostream& o, LLUUID id) { return o << id.n; }
using uuid_vec_t = std::vector<LLUUID>;
struct LLTimer
{
    static inline double now;
    double start = now;
    void reset() { start = now; }
    static double getTotalSeconds() { return now; }
    float getElapsedTimeF32() const { return static_cast<float>(now - start); }
};
template<class T> struct LLSingleton
{
    static inline T* current;
    static T& instance() { return *current; }
};
#define LLSINGLETON(T) public: T()
#define LL_DEBUGS(...) if (false) std::cerr
#define LL_DEBUGS_ONCE LL_DEBUGS
#define LL_WARNS LL_DEBUGS
std::ostringstream info_log;
#define LL_INFOS(...) info_log
#define LL_ENDL '\n'
#define llassert(expr) ((void)0)
#define llmin std::min
struct LLSD
{
    int count = 0;
    int& operator[](const char*) { return count; }
};
struct LLNotificationsUtil
{
    using Notice = std::pair<std::string, int>;
    static inline std::vector<Notice> notices;
    static LLNotificationPtr add(const char* type, const LLSD& args, LLSD = {},
                                 void (*)(const LLSD&, const LLSD&) = nullptr)
    {
        notices.emplace_back(type, args.count);
        return std::make_shared<int>(0);
    }
    static int getSelectedOption(const LLSD&, const LLSD& response) { return response.count; }
    static void cancel(const LLNotificationPtr&) {}
};
struct LLTrans { static std::string getString(const char* key) { return key; } };
struct ViewerWindow { void setProgressCancelButtonVisible(bool, const std::string&) {} } window;
auto* gViewerWindow = &window;
struct Settings { bool getBOOL(const char*) { return false; } } gSavedSettings;
struct RlvUtil { static bool isForceTp() { return false; } };
struct RlvHandler { bool getCanCancelTp() const { return true; } } gRlvHandler;
struct FSCommon
{
    static inline int warnings = 0;
    static void report_to_nearby_chat(const std::string& msg)
    {
        assert(msg == "OutfitForcedTeleportWarning");
        ++warnings;
    }
};
enum { STATE_WEARABLES_WAIT, STATE_STARTED };
struct LLStartUp { static int getStartupState() { return STATE_STARTED; } };
struct LLApp { static bool isExiting() { return false; } };
struct LLInventoryCallback { virtual ~LLInventoryCallback() = default; virtual void fire(const LLUUID&) {} };
using LLRequestServerAppearanceUpdateOnDestroy = LLInventoryCallback;
struct Callback : std::shared_ptr<LLInventoryCallback>
{
    Callback(LLInventoryCallback* cb) : std::shared_ptr<LLInventoryCallback>(cb) {}
};
template<class T> using LLPointer = std::conditional_t<std::is_same_v<T, LLInventoryCallback>, Callback, T*>;

class LLInventoryItem
{
public:
    LLUUID id;
    LLUUID getUUID() const { return id; }
    std::string getName() const { return id.asString(); }
};
struct LLViewerInventoryItem : LLInventoryItem
{
    const LLUUID& getLinkedUUID() const { return id; }
    LLUUID getOwner() const { return 100; }
    const auto& getPermissions() const { return *this; }
    int getFlags() const { return 0; }
    std::string getDescription() const { return {}; }
};
struct LLViewerInventoryCategory { enum { VERSION_UNKNOWN = -1 }; };
struct LLAssetType { enum { AT_OBJECT }; };
struct LLIsType { explicit LLIsType(int) {} };
struct LLInventoryObserver { enum { LABEL }; };
struct LLInventoryModel
{
    enum { EXCLUDE_TRASH };
    using cat_array_t = std::vector<int>;
    using item_array_t = std::vector<LLViewerInventoryItem*>;
    std::map<LLUUID, LLViewerInventoryItem> items;
    std::set<LLUUID> cof;
    std::map<LLUUID, Callback> links;
    LLViewerInventoryItem* getItem(LLUUID id) { return &items.at(id); }
    const LLUUID& getLinkedItemID(LLUUID id) { return getItem(id)->id; }
    void addChangedMask(int, LLUUID) {}
    void collectDescendentsIf(int, cat_array_t&, item_array_t& out, int, LLIsType)
    {
        for (auto id : cof) out.push_back(getItem(id));
    }
} gInventory;
struct LLAppearanceMgr
{
    static LLAppearanceMgr& instance() { static LLAppearanceMgr a; return a; }
    bool mAttachmentInvLinkEnabled = true;
    bool getAttachmentInvLinkEnable() const { return mAttachmentInvLinkEnabled; }
    int getCOF() const { return 1; }
    int getCOFVersion() const { return 1; }
    bool isOutfitChangeRunning() const { return false; }
    bool isLinkedInCOF(LLUUID id) const { return gInventory.cof.contains(id); }
    void removeCOFItemLinks(LLUUID id) { gInventory.cof.erase(id); }
    void addCOFItemLink(LLUUID id, const Callback& cb)
    {
        assert(gInventory.cof.insert(id).second);
        gInventory.links.emplace(id, cb);
    }
    void mAttachmentsChangeSignal(LLUUID) {}
    void registerAttachment(const LLUUID&);
    void unregisterAttachment(const LLUUID&);
};
enum { NVT_STRING, NVT_OTHER };
struct NameValue
{
    int type = NVT_STRING;
    const char* text = nullptr;
    int getTypeEnum() const { return type; }
    const char* getString() const { assert(type == NVT_STRING); return text; }
};
class LLViewerObject
{
public:
    LLUUID id;
    int mLastUpdateHost;
    double mLastUpdateTime;
    LLUUID getAttachmentItemID() const { return id; }
    bool isTempAttachment() const { return false; }
    const void* parent = nullptr;
    LLUUID root{};
    NameValue* nv = nullptr;
    const void* getParent() const { return parent; }
    LLUUID getID() const { return root; }
    NameValue* getNVPair(const char*) const { return nv; }
};
struct LLViewerJointAttachment { std::vector<LLViewerObject*> mAttachedObjects; };
struct Avatar
{
    std::map<int, LLViewerJointAttachment*> mAttachmentPoints;
    LLViewerObject* getWornAttachment(LLUUID id)
    {
        for (auto [point, joint] : mAttachmentPoints)
            for (auto* object : joint->mAttachedObjects)
                if (object->id == id) return object;
        return nullptr;
    }
    bool isWearingAttachment(LLUUID id) { return getWornAttachment(id) != nullptr; }
} avatar;
struct AvatarPtr
{
    Avatar* get() const { return &avatar; }
    Avatar* operator->() const { return get(); }
    bool isNull() const { return false; }
} gAgentAvatarp;
bool isAgentAvatarValid() { return true; }
struct LLAgent
{
    enum { NONE, TELEPORT_START, TELEPORT_REQUESTED, TELEPORT_MOVING, TELEPORT_START_ARRIVAL, TELEPORT_ARRIVING };
    int state = NONE;
    bool held = false;
    int resumed = 0;
    bool hasHeldTeleport() const { return held; }
    void resumeHeldTeleport() { held = false; ++resumed; }
    void teleportCancel() { held = false; }
    LLUUID getID() const { return 100; }
    LLUUID getSessionID() const { return 101; }
    int getTeleportState() const { return state; }
    int getRegionHost() const { return 2; }
    int getHost() const { return getRegionHost(); }
    const auto* getRegion() const { return this; }
    double getRegionChangeStartTime() const { return 0; }
} gAgent;
struct FSLSLBridge
{
    static FSLSLBridge& instance() { static FSLSLBridge b; return b; }
    LLViewerInventoryItem* getBridge() const { return nullptr; }
    std::string currentFullName() const { return {}; }
    bool canDetach(LLUUID) const { return false; }
};
using ERlvWearMask = int;
enum { RLV_LOCK_ANY, RLV_WEAR_ADD, RLV_WEAR_REPLACE };
struct RlvActions { static bool isRlvEnabled() { return false; } static bool isEnabled() { return false; } };
using rlv_handler_t = RlvActions;
struct RlvAttachPtLookup { static U8 getAttachPointIndex(LLViewerJointAttachment*) { return 0; } };
struct RlvAttachmentLockWatchdog
{
    static RlvAttachmentLockWatchdog& instance() { static RlvAttachmentLockWatchdog w; return w; }
    void onWearAttachment(const LLInventoryItem*, int) {}
    bool hasLockedAttachmentPoint(int) { return false; }
    bool canDetach(const LLInventoryItem*) { return true; }
    int canAttach(const LLInventoryItem*, LLViewerJointAttachment**) { return RLV_WEAR_ADD; }
} gRlvAttachmentLocks;
struct AgentWearables { bool areInitialAttachmentsRequested() { return true; } } gAgentWearables;

enum Field
{
    _PREHASH_RezMultipleAttachmentsFromInv, _PREHASH_DetachAttachmentIntoInv,
    _PREHASH_AgentData, _PREHASH_AgentID, _PREHASH_SessionID, _PREHASH_HeaderData,
    _PREHASH_CompoundMsgID, _PREHASH_TotalObjects, _PREHASH_FirstDetachAll, _PREHASH_ObjectData,
    _PREHASH_ItemID, _PREHASH_OwnerID, _PREHASH_AttachmentPt, _PREHASH_Name, _PREHASH_Description
};
constexpr S32 ATTACHMENT_ADD = 128;
void pack_permissions_slam(void*, int, const LLViewerInventoryItem&) {}
struct LLMessageSystem
{
    uuid_vec_t adds, detaches;
    Field message{};
    LLUUID item;
    int point = 0;
    void newMessageFast(Field field) { message = field; item = 0; point = 0; }
    void nextBlockFast(Field) {}
    void addUUIDFast(Field field, LLUUID value) { if (field == _PREHASH_ItemID) item = value; }
    void addStringFast(Field, const std::string&) {}
    void addBOOLFast(Field field, bool value) { assert(field == _PREHASH_FirstDetachAll && !value); }
    void addU8Fast(Field field, int value)
    {
        if (field == _PREHASH_TotalObjects) assert(value == 1);
        else if (field == _PREHASH_AttachmentPt) point = value;
    }
    void sendReliable(int host)
    {
        assert(host == 2 && !item.isNull());
        if (message == _PREHASH_DetachAttachmentIntoInv) detaches.push_back(item);
        else
        {
            assert(message == _PREHASH_RezMultipleAttachmentsFromInv);
            adds.push_back(item);
        }
    }
} wire;
auto* gMessageSystem = &wire;
#include "outfit.inc"

namespace
{
struct Scene
{
    LLAttachmentsMgr mgr;
    std::map<int, LLViewerJointAttachment> joints;
    std::deque<LLViewerObject> objects;
    bool shared;

    Scene(int count = 2, int stale = 1, bool shared_point = true) : shared(shared_point)
    {
        LLTimer::now = 0;
        LLAttachmentsMgr::current = &mgr;
        LLNotificationsUtil::notices.clear();
        wire = {};
        gAgent = {};
        gInventory = {};
        avatar = {};
        for (int id = 1; id <= count; ++id)
        {
            gInventory.items[id].id = id;
            gInventory.items[100 + id].id = id; // inventory link for a delayed create callback
            gInventory.cof.insert(id);
            attach(id, id > stale);
        }
        mgr.onTeleportFinished(true);
    }

    void attach(int id, bool fresh = true)
    {
        int point = shared ? 1 : id;
        objects.push_back({id, fresh ? 2 : 1, LLTimer::now});
        joints[point].mAttachedObjects.push_back(&objects.back());
        avatar.mAttachmentPoints[point] = &joints[point];
    }

    void arrive(int id)
    {
        attach(id);
        LLAppearanceMgr::instance().registerAttachment(id);
    }

    void detach(int id)
    {
        auto& worn = joints.at(shared ? 1 : id).mAttachedObjects;
        assert(std::erase(worn, &objects.at(id - 1)) == 1); // only the original object
        LLAppearanceMgr::instance().unregisterAttachment(id);
    }

    void idle(double now)
    {
        LLTimer::now = now;
        mgr.onIdle();
    }

    void quiet(int start, int end)
    {
        for (int t = start; t <= end; ++t) idle(t);
        assert(wire.adds.empty() && wire.detaches.empty());
    }

    void finishLinks()
    {
        for (const auto& [id, cb] : gInventory.links) cb->fire(100 + id.n);
        gInventory.links.clear();
        assert(mgr.isAttachmentStateComplete());
    }
};

// An arrival can only observe the current outfit. Delivery of the replacement
// object and disappearance of the prior object's local copy may be out of order.
void crossing(int count, int stale, bool shared, bool replacement_first)
{
    Scene s(count, stale, shared);
    const auto original = gInventory.cof;
    s.quiet(1, 65);
    bool unknown = false;
    assert(s.mgr.countOutfitNotReady(unknown) == stale && !unknown);
    assert(gInventory.cof == original && LLNotificationsUtil::notices.empty());
    for (int id = 1; id <= stale; ++id)
    {
        if (replacement_first) s.arrive(id);
        else s.detach(id);
    }
    s.quiet(66, 75);
    for (int id = stale + 1; id <= count; ++id)
        assert(s.mgr.isReallyWorn(id) && gInventory.cof.contains(id));
    for (int id = 1; id <= stale; ++id)
    {
        if (replacement_first) s.detach(id);
        else s.arrive(id);
    }
    s.quiet(76, 80);
    for (int id = 1; id <= stale; ++id) assert(s.mgr.isReallyWorn(id));
    if (replacement_first) assert(gInventory.links.empty());
    s.finishLinks();
    assert(gInventory.cof == original && s.mgr.isOutfitReadyForTeleport());
}

void self_registration_trace()
{
    using namespace LLSelfAttachmentTrace;
    Scene s(2, 0);
    auto& worn = s.joints.at(1).mAttachedObjects;
    worn.clear();
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    assert(s.mgr.addAttachmentRequest(2, 0, true));
    s.idle(0);
    s.arrive(1);
    s.arrive(2); // Already worn before dispatch. Preserve and expose the existing stale send.
    s.idle(0.25);
    assert(s.mgr.isReallyWorn(2) && s.mgr.mAttachmentRequests.contains(2));
    s.idle(31);
    s.idle(33);
    assert(wire.adds == uuid_vec_t({1, 2}) && s.mgr.isReallyWorn(2));
    const auto text = info_log.str();
    const auto queued = text.find(":queue:2:0:128");
    const auto arrived = text.find(":arrive:2:0:1");
    const auto sent = text.find(":send:2:0:128");
    const auto expired = text.find(":expire:2:0:1");
    assert(queued < arrived && arrived < sent && sent < expired && expired != std::string::npos);

    // Two roots sharing a point and both missing the initial item ID.
    // Later metadata must not change the joint, timers or worn state.
    session() = {};
    info_log.str("");
    NameValue value{NVT_STRING, "1234567"};
    LLViewerObject root{0, 2, 0., nullptr, 888881, &value};
    metadata(root, Event::Pair);
    assert(!session().pending()); // Not a root of this avatar.
    root.parent = &avatar;
    record(Event::Joint, {}, root.root, 7);
    record(Event::Joint, {}, 888881 + 256, 7); // alias hash collision
    metadata(root, Event::Full);
    for (int i = 0; i < 1000; ++i) metadata(root, Event::Full);
    metadata(root, Event::StaleFull);
    value.text = "1234568";
    metadata(root, Event::Compressed);
    metadata(root, Event::StaleCompressed);
    metadata(root, Event::Pair);
    value.type = NVT_OTHER;
    metadata(root, Event::RemovePair);
    s.idle(35);
    auto rows = info_log.str();
    assert(rows.find(":joint:0:1:7") != std::string::npos && rows.find(":joint:0:2:7") != std::string::npos);
    assert(rows.find(":full:0:1:1") != std::string::npos && rows.find(":full:") == rows.rfind(":full:"));
    assert(rows.find(":stale_full:0:1:1") != std::string::npos && rows.find(":compressed:0:1:2") != std::string::npos);
    assert(rows.find(":stale_compressed:0:1:2") != std::string::npos && rows.find(":pair:0:1:2") != std::string::npos);
    assert(rows.find(":remove_pair:0:1:0") != std::string::npos && rows.find("overflow=1") == std::string::npos);
    assert(rows.find("1234567") == std::string::npos && rows.find("888881") == std::string::npos && root.id.isNull());

    for (bool events : {false, true})
    {
        session() = {};
        info_log.str("");
        for (int i = 1; i <= 2000; ++i) record(Event::Queue, events ? 1 : i);
        assert(session().stopped() && !session().pending());
        rows = info_log.str();
        assert(rows.find("overflow=1") != std::string::npos && rows.find("overflow=1") == rows.rfind("overflow=1"));
        assert(std::count(rows.begin(), rows.end(), '\n') <= Session::LIMIT / Session::BATCH + 1);
        record(Event::Pair, 1, 1);
        assert(info_log.str() == rows);
    }
    session() = {};
    info_log.str("");
}

void measure_self_trace()
{
    using namespace LLSelfAttachmentTrace;
    using Clock = std::chrono::steady_clock;
    std::vector<double> record_ns, format_us;
    std::size_t bytes = 0;
    for (int run = 0; run < 101; ++run)
    {
        Session trace;
        double add = 0., format = 0.;
        for (unsigned batch = 0; batch < Session::LIMIT / Session::BATCH; ++batch)
        {
            const auto start = Clock::now();
            for (unsigned i = 0; i < Session::BATCH; ++i)
                trace.add(batch, Event::Register, i + 1, i + 100, 0, {});
            const auto recorded = Clock::now();
            std::ostringstream line;
            trace.write(line);
            bytes += line.str().size();
            add += std::chrono::duration<double, std::nano>(recorded - start).count();
            format += std::chrono::duration<double, std::micro>(Clock::now() - recorded).count();
        }
        record_ns.push_back(add / Session::LIMIT);
        format_us.push_back(format * Session::BATCH / Session::LIMIT);
    }
    std::sort(record_ns.begin(), record_ns.end());
    std::sort(format_us.begin(), format_us.end());
    std::cout << "Mock IDs, 101 runs, median ns/event " << record_ns[50]
              << ", us/24 formatted " << format_us[50] << ", bytes/run " << bytes / 101 << '\n';
}

void login_missing()
{
    Scene s;
    auto& objects = s.joints.at(1).mAttachedObjects;
    objects.erase(objects.begin()); // item 1 has no local object
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    assert(s.mgr.addAttachmentRequest(1, 0, true)); // duplicate in the same frame
    for (int t = 0; t <= 29; ++t) s.idle(t);
    assert(!s.mgr.isAttachmentStateComplete());
    for (int t = 30; t <= 120; ++t) s.idle(t);
    assert(s.mgr.isAttachmentStateComplete());
    assert(wire.adds == uuid_vec_t{1} && wire.detaches.empty());
    assert(gInventory.cof.contains(1) && !s.mgr.isReallyWorn(1));
    assert(!s.mgr.isOutfitReadyForTeleport() && LLNotificationsUtil::notices.empty());
    s.arrive(1);
    s.idle(122);
    assert(s.mgr.isOutfitReadyForTeleport() && wire.adds.size() == 1);
}

void deliberate_removal()
{
    Scene s(2, 0);
    s.mgr.onDetachRequested(1);
    s.detach(1);
    s.quiet(1, 60);
    assert(gInventory.cof == std::set<LLUUID>{2} && s.mgr.isReallyWorn(2));
    assert(s.mgr.addAttachmentRequest(1, 7, true));
    s.idle(61);
    assert(wire.adds == uuid_vec_t{1} && wire.point == (7 | ATTACHMENT_ADD));
    s.arrive(1);
    s.idle(62);
    s.finishLinks();
    assert(gInventory.cof == std::set<LLUUID>({1, 2}) && s.mgr.isOutfitReadyForTeleport());
}

// ID 2 stays on the same joint throughout. Exercise all the boundaries between
// enqueuing, sending, receiving the object and linking it in inventory.
enum class Stage { Queued, Sent, Arrived, Linking, Expired, LinkSeen, AddExpired, AddArrived };

void withdraw(Stage stage, bool swap)
{
    Scene s(2, 0);
    auto& worn = s.joints.at(1).mAttachedObjects;
    worn.erase(worn.begin());
    const bool link_in_flight = stage == Stage::Linking || stage == Stage::LinkSeen;
    const bool expired = stage == Stage::Expired || stage == Stage::AddExpired;
    if (link_in_flight || stage == Stage::AddExpired || stage == Stage::AddArrived)
        gInventory.cof.erase(1); // explicit Add needs a new link
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    if (stage != Stage::Queued) s.idle(0);
    if (link_in_flight || stage == Stage::Arrived || stage == Stage::AddArrived) s.arrive(1);
    if (link_in_flight)
    {
        s.idle(1);
        assert(gInventory.links.contains(1));
        if (stage == Stage::LinkSeen) s.mgr.clearPendingAttachmentLink(1);
    }
    if (expired) s.idle(31);
    if (swap) s.mgr.replaceOutfit({2});
    else s.mgr.removeFromOutfit(1);
    gInventory.cof.erase(1);
    if (stage == Stage::Sent || expired) s.arrive(1);
    if (link_in_flight)
    {
        gInventory.cof.insert(1); // deferred server response to the old create
        s.finishLinks();
    }
    s.idle(45);
    std::set<LLUUID> pending;
    assert(!s.mgr.getPendingAttachments(pending));
    assert(gInventory.cof == std::set<LLUUID>{2} && s.mgr.isReallyWorn(2));
    assert(wire.adds.size() == (stage == Stage::Queued ? 0u : 1u) && wire.detaches.empty());
    assert(s.mgr.mLinkCallbacks.empty());
    assert(s.mgr.isAttachmentStateComplete());
}

void out_of_band_swap()
{
    Scene s;
    s.joints.at(1).mAttachedObjects.erase(s.joints.at(1).mAttachedObjects.begin());
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    s.idle(0);
    gInventory.cof.erase(1); // inventory changed without a local removal command
    s.arrive(1);
    s.idle(3);
    LLAppearanceMgr::instance().registerAttachment(1);
    s.idle(4);
    assert(gInventory.cof == std::set<LLUUID>{2} && gInventory.links.empty());
    assert(wire.adds == uuid_vec_t{1} && wire.detaches.empty());
}

void late_refresh(bool old_leaves_first)
{
    Scene s(2, 0);
    s.mgr.refreshAttachments();
    s.idle(0);
    s.idle(1);
    assert(wire.adds == uuid_vec_t({1, 2}));
    s.mgr.onDetachRequested(1);
    if (old_leaves_first) s.detach(1);
    s.idle(35);
    s.arrive(1);
    if (!old_leaves_first) s.detach(1);
    assert(!gInventory.cof.contains(1));
    LLAppearanceMgr::instance().registerAttachment(1); // duplicate registration
    s.idle(36);
    assert(!gInventory.cof.contains(1) && gInventory.links.empty());
    s.mgr.refreshAttachments();
    s.idle(37);
    s.idle(38);
    assert(wire.adds == uuid_vec_t({1, 2, 2}) && wire.detaches.empty());
    assert(gInventory.cof.contains(2) && s.mgr.isReallyWorn(2));
    auto& worn = s.joints.at(1).mAttachedObjects;
    worn.pop_back();
    LLAppearanceMgr::instance().unregisterAttachment(1);
    assert(!s.mgr.mAwaitingArrival.count(1));
}

void delayed_link_reselect(bool add)
{
    Scene s;
    gInventory.cof.erase(1);
    s.detach(1);
    assert(s.mgr.addAttachmentRequest(1, 7, true));
    s.idle(0);
    s.arrive(1);
    s.idle(1);
    assert(gInventory.links.contains(1));
    s.mgr.onDetachRequested(1);
    s.joints.at(1).mAttachedObjects.pop_back();
    LLAppearanceMgr::instance().unregisterAttachment(1);
    assert(s.mgr.addAttachmentRequest(1, 7, add));
    s.idle(2);
    gInventory.cof.insert(1);
    gInventory.links.at(1)->fire(101); // old link callback before the new object
    gInventory.links.clear();
    assert(gInventory.cof.contains(1));
    s.arrive(1);
    s.idle(3);
    assert(gInventory.cof == std::set<LLUUID>({1, 2}) && gInventory.links.empty());
    assert(wire.adds == uuid_vec_t({1, 1}) && wire.detaches.empty());
    assert(s.mgr.isAttachmentStateComplete());
}

void reselect(bool add)
{
    Scene s;
    s.joints.at(1).mAttachedObjects.erase(s.joints.at(1).mAttachedObjects.begin());
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    s.idle(0);
    s.mgr.replaceOutfit({2});
    gInventory.cof.erase(1);
    assert(s.mgr.addAttachmentRequest(1, 7, add)); // newer user choice within five seconds
    s.idle(1);
    assert(wire.adds == uuid_vec_t({1, 1}) && wire.point == (add ? 7 | ATTACHMENT_ADD : 7));
    s.arrive(1);
    s.idle(2);
    s.finishLinks();
    assert(gInventory.cof == std::set<LLUUID>({1, 2}) && wire.detaches.empty());
}

void held_requests()
{
    Scene s(2, 0);
    gAgent.state = LLAgent::TELEPORT_MOVING;
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    assert(s.mgr.addAttachmentRequest(2, 0, true));
    s.quiet(1, 40);
    assert(!s.mgr.isAttachmentStateComplete());
    gAgent.state = LLAgent::NONE;
    s.mgr.onTeleportFinished(true);
    s.idle(41);
    assert(wire.adds == uuid_vec_t{1});
    s.idle(42);
    assert(wire.adds == uuid_vec_t({1, 2}));
    for (int t = 43; t <= 105; ++t) s.idle(t);
    assert(s.mgr.isAttachmentStateComplete() && wire.adds.size() == 2 && wire.detaches.empty());
    s.mgr.onRegionCrossed();
    assert(!s.mgr.isOutfitReadyForTeleport());
    s.idle(111);
    assert(s.mgr.isOutfitReadyForTeleport());
}

void server_teleport()
{
    for (bool different_region : {true, false})
    {
        Scene s(14, 2);
        s.mgr.onServerTeleportStart();
        s.mgr.onTeleportFinished(different_region);
        s.mgr.onTeleportFinished(false); // duplicate finish must not mask a real crossing
        s.quiet(1, 4);
        assert(LLNotificationsUtil::notices.empty());
        s.quiet(5, 90);
        const auto& notices = LLNotificationsUtil::notices;
        if (different_region)
        {
            assert(notices.size() == 1);
            assert(notices.front() == LLNotificationsUtil::Notice("OutfitTeleportedWhileLoading", 2));
        }
        else assert(notices.empty());
    }
    Scene s;
    s.mgr.onServerTeleportStart();
    s.mgr.onTeleportFailed();
    s.mgr.onTeleportFinished(true);
    s.quiet(1, 10);
    s.mgr.onServerTeleportStart();
    s.mgr.onTeleportFinished(true);
    s.objects.front().mLastUpdateHost = 2; // everything arrived during the quiet period
    s.quiet(11, 90);
    assert(LLNotificationsUtil::notices.empty());
}

void user_teleport()
{
    Scene s;
    gAgent.held = s.mgr.holdTeleport();
    assert(gAgent.held);
    s.quiet(1, 9);
    assert(LLNotificationsUtil::notices.empty());
    s.quiet(10, 40);
    const auto& notices = LLNotificationsUtil::notices;
    assert(notices.size() == 1 && notices.front() == LLNotificationsUtil::Notice("OutfitTeleportWait", 1));
    assert(gAgent.held);
    s.objects.front().mLastUpdateHost = 2; // region finally confirms the local object
    s.quiet(41, 45);
    assert(!gAgent.held && gAgent.resumed == 1);
}

void gate_choices()
{
    for (int choice : {0, 1, 2})
    {
        Scene s;
        gAgent.held = s.mgr.holdTeleport();
        s.quiet(1, 10);
        assert(LLNotificationsUtil::notices.size() == 1);
        s.mgr.onGateNotice({}, {choice});
        if (choice == 0)
        {
            s.quiet(11, 19);
            assert(gAgent.held && LLNotificationsUtil::notices.size() == 1);
            s.idle(20);
            assert(LLNotificationsUtil::notices.size() == 2);
        }
        else
        {
            assert(!gAgent.held && gAgent.resumed == (choice == 1 ? 1 : 0));
            if (choice == 1) assert(!s.mgr.holdTeleport());
        }
        assert(wire.adds.empty() && wire.detaches.empty());
        assert(gInventory.cof == std::set<LLUUID>({1, 2}));
    }
    Scene s;
    gAgent.held = s.mgr.holdTeleport();
    s.mgr.mGateForced = true;
    s.quiet(1, 29);
    assert(gAgent.held && LLNotificationsUtil::notices.empty());
    s.quiet(30, 30);
    assert(!gAgent.held && gAgent.resumed == 1 && FSCommon::warnings == 1);
    assert(gInventory.cof == std::set<LLUUID>({1, 2}));
}
}

int main()
{
    self_registration_trace();
    measure_self_trace();
    for (bool shared : {true, false})
        for (bool replacement_first : {true, false})
        {
            crossing(15, 4, shared, replacement_first);
            crossing(14, 2, shared, replacement_first);
            crossing(2, 1, shared, replacement_first);
        }
    login_missing();
    deliberate_removal();
    out_of_band_swap();
    for (bool swap : {false, true})
        for (Stage stage : {Stage::Queued, Stage::Sent, Stage::Arrived, Stage::Linking,
                            Stage::Expired, Stage::LinkSeen, Stage::AddExpired, Stage::AddArrived})
            withdraw(stage, swap);
    for (bool option : {false, true})
    {
        reselect(option);
        delayed_link_reselect(option);
        late_refresh(option);
    }
    held_requests();
    server_teleport();
    user_teleport();
    gate_choices();
    std::cout << "Outfit delivery checks passed\n";
}
