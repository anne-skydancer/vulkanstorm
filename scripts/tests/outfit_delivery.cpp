// SPDX-License-Identifier: GPL-3.0-or-later
// Mock time, objects, inventory and the wire. outfit.inc supplies the real
// LLAttachmentsMgr, its idle loop and LLAppearanceMgr's object callbacks.
#include "../../indra/newview/lloutfitcheck.h"
#include "../../indra/newview/llattachmentidentity.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <compare>
#include <cstdint>
#include <deque>
#include <fstream>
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
using U32 = unsigned int;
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
    bool notNull() const { return n != 0; }
    static const LLUUID null;
    std::uint64_t getDigest64() const { return static_cast<std::uint64_t>(n); }
    bool set(const char* value, bool emit = false)
    {
        assert(!emit);
        if (!value || !*value || std::string(value).find_first_not_of("0123456789") != std::string::npos)
        {
            n = 0;
            return false;
        }
        n = std::stoi(value);
        return true;
    }
    void generate() { n = 100; }
    std::string asString() const { return std::to_string(n); }
};
const LLUUID LLUUID::null{};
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
    static inline T* instancePtr;
    static bool instanceExists() { return instancePtr != nullptr; }
    static T& instance() { return *instancePtr; }
};
#define LLSINGLETON(T) public: T()
#define LL_DEBUGS(...) if (false) std::cerr
#define LL_DEBUGS_ONCE LL_DEBUGS
std::ostringstream warnings;
#define LL_WARNS(...) warnings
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
class LLViewerObject;
struct LLViewerJointAttachment;
struct RlvHandler
{
    int binds = 0, items = 0;
    bool getCanCancelTp() const { return true; }
    void onAttach(LLViewerObject*, const LLViewerJointAttachment*) { ++binds; }
    void onAttachmentItem(LLViewerObject*) { ++items; }
} gRlvHandler;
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
// The scene owns these objects throughout each replay.
template<class T> struct Ref
{
    T* ptr;
    Ref(T* obj) : ptr(obj) {}
    T* get() const { return ptr; }
    operator T*() const { return ptr; }
    T* operator->() const { return ptr; }
};
template<class T> using LLPointer = std::conditional_t<std::is_same_v<T, LLInventoryCallback>, Callback, Ref<T>>;

class LLInventoryItem
{
public:
    LLUUID id;
    LLUUID getUUID() const { return id; }
    const LLUUID& getLinkedUUID() const { return id; }
    std::string getName() const { return id.asString(); }
};
struct LLViewerInventoryItem : LLInventoryItem
{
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
    using item_array_t = std::vector<Ref<LLViewerInventoryItem>>;
    std::map<LLUUID, LLViewerInventoryItem> items;
    std::set<LLUUID> cof;
    std::map<LLUUID, Callback> links;
    uuid_vec_t signals, deferred, unlinkRequests;
    bool deferUnlink = false;
    bool complete = true;
    bool isCategoryComplete(int) const { return complete; }
    bool isObjectDescendentOf(LLUUID id, int) const { return items.contains(id) && cof.contains(items.at(id).id); }
    int wearChecks = 0;
    void wearAttachmentsOnAvatarCheckRemove(LLViewerObject*, const LLViewerJointAttachment*) { ++wearChecks; }
    LLViewerInventoryItem* getItem(LLUUID id) { return items.contains(id) ? &items.at(id) : nullptr; }
    const LLUUID& getLinkedItemID(const LLUUID& id)
    {
        const auto* item = getItem(id);
        return item ? item->getLinkedUUID() : id;
    }
    void addChangedMask(int, LLUUID) {}
    void collectDescendentsIf(int, cat_array_t&, item_array_t& out, int, LLIsType)
    {
        for (auto id : cof) if (getItem(id)) out.push_back(getItem(100 + id.n));
    }
} gInventory;
void remove_inventory_item(LLUUID link, std::nullptr_t)
{
    const LLUUID id = gInventory.getLinkedItemID(link);
    assert(id != link);
    gInventory.unlinkRequests.push_back(id);
    gInventory.cof.erase(id);
}
struct LLAppearanceMgr
{
    static LLAppearanceMgr& instance() { static LLAppearanceMgr a; return a; }
    bool mAttachmentInvLinkEnabled = true;
    bool getAttachmentInvLinkEnable() const { return mAttachmentInvLinkEnabled; }
    bool shouldRemoveTempAttachment(LLUUID) const { return false; }
    int getCOF() const { return 1; }
    int version = 1;
    int getCOFVersion() const { return version; }
    void plan(LLInventoryModel::item_array_t);
    const char* self_av_string() const { return ""; }
    bool isOutfitChangeRunning() const { return false; }
    bool isLinkedInCOF(LLUUID id) const { return gInventory.cof.contains(id); }
    void removeCOFItemLinks(LLUUID id)
    {
        gInventory.unlinkRequests.push_back(id);
        if (!gInventory.deferUnlink) gInventory.cof.erase(id);
    }
    void addCOFItemLink(LLUUID id, const Callback& cb)
    {
        if (!gInventory.getItem(id))
        {
            gInventory.deferred.push_back(id); // no simulated inventory service reply
            return;
        }
        assert(gInventory.cof.insert(id).second);
        gInventory.links.emplace(id, cb);
    }
    void mAttachmentsChangeSignal(LLUUID id) { gInventory.signals.push_back(id); }
    void registerAttachment(const LLUUID&, bool late = false);
    void unregisterAttachment(const LLUUID&);
};
enum { NVT_STRING, NVT_OTHER, NVC_READ_ONLY };
struct LLNameValue
{
    std::string mName, value;
    int mClass = 0;
    int type = NVT_STRING;
    const char* text = nullptr;
    LLNameValue(int kind, const char* data) : type(kind), text(data) {}
    // Synthetic decoded fields contain a name and a decimal fixture ID.
    explicit LLNameValue(const std::string& field)
        : mName(field.substr(0, field.find(' '))), value(field.substr(field.find_last_of(' ') + 1)),
          text(value.c_str()) {}
    int getTypeEnum() const { return type; }
    const char* getString() const { assert(type == NVT_STRING); return text; }
};
using NameValue = LLNameValue;
struct DeletePairedPointer
{
    template<class T> void operator()(T& pair) const { delete pair.second; }
};
struct LLMessageSystem;
struct LLAgent;
enum { OUT_FULL, OUT_FULL_COMPRESSED };
class LLViewerObject
{
public:
    LLUUID mAttachmentItemID;
    int mLastUpdateHost;
    double mLastUpdateTime;
    const LLViewerObject* parent;
    LLUUID mID;
    NameValue* traceValue;
    using name_value_map_t = std::map<std::string, LLNameValue*>;
    name_value_map_t mNameValuePairs;
    bool mDrawable = false, dead = false;
    int point = 1, local = 0;
    LLViewerObject(LLUUID id = {}, int host = 2, double time = 0., const LLViewerObject* owner = nullptr,
                   LLUUID root = {}, NameValue* value = nullptr)
        : mAttachmentItemID(id), mLastUpdateHost(host), mLastUpdateTime(time), parent(owner), mID(root), traceValue(value) {}
    LLViewerObject(const LLViewerObject&) = delete;
    LLViewerObject& operator=(const LLViewerObject&) = delete;
    ~LLViewerObject() { std::for_each(mNameValuePairs.begin(), mNameValuePairs.end(), DeletePairedPointer()); }
    const LLUUID& getAttachmentItemID() const;
    void setAttachmentItemID(const LLUUID&);
    const LLUUID& extractAttachmentItemID();
    bool applyPendingAttachmentIdentity();
    LLUUID getAttachmentItemIDFromNV() const;
    static void applyAttachmentPair(LLMessageSystem*, const LLUUID&, LLViewerObject*, const std::string&, bool);
    const LLAgent* getRegion() const;
    bool removeNVPair(const std::string& key)
    {
        auto it = mNameValuePairs.find(key);
        if (it == mNameValuePairs.end()) return false;
        delete it->second;
        mNameValuePairs.erase(it);
        return true;
    }
    void setNameValueList(const std::string&, bool protect_attachment = false);
    void addNVPair(const std::string&);
    bool isTempAttachment() const;
    bool isDead() const { return dead; }
    bool isAnimatedObject() const { return false; }
    void markDead();
    U32 mLatestRecvPacketID = LLAttachmentIdentity::NONE;
    U32 mAttachmentMetadataPacket = LLAttachmentIdentity::NONE;
    U32 getAttachmentMetadataPacket() const { return mAttachmentMetadataPacket; }
    bool readFull(LLMessageSystem*);
    bool permYouOwner() const { return true; }
    void addChild(LLViewerObject* obj) { obj->parent = this; }
    int getLocalID() const { return local; }
    int getAttachmentState() const { return point; }
    const LLViewerObject* getParent() const { return parent; }
    LLUUID getID() const { return mID; }
    NameValue* getNVPair(const char* key) const
    {
        const auto it = mNameValuePairs.find(key);
        return it == mNameValuePairs.end() ? traceValue : it->second;
    }
};
struct ObjectLookup
{
    LLViewerObject* current = nullptr; // single root addressed by the fixture event
    LLViewerObject* other = nullptr;
    LLViewerObject* findObject(LLUUID id) const
    {
        if (other && !other->isDead() && other->getID() == id) return other;
        return current && !current->isDead() && current->getID() == id ? current : nullptr;
    }
} gObjectList;
struct LLViewerJointAttachment
{
    bool getIsHUDAttachment() const { return false; }
    std::string getName() const { return "test"; }
    using attachedobjs_vec_t = std::vector<Ref<LLViewerObject>>;
    attachedobjs_vec_t mAttachedObjects;
    bool isObjectAttached(const LLViewerObject*) const;
    LLViewerObject* getAttachedObject(const LLUUID&);
    const LLViewerObject* getAttachedObject(const LLUUID&) const;
    bool addObject(LLViewerObject*);
    void removeObject(LLViewerObject* obj) { assert(std::erase(mAttachedObjects, obj) == 1); }
};
int ATTACHMENT_ID_FROM_STATE(int decoded) { return decoded; }
struct LLVOAvatar : LLViewerObject
{
    using attachment_map_t = std::map<int, LLViewerJointAttachment*>;
    attachment_map_t mAttachmentPoints;
    std::vector<LLPointer<LLViewerObject>> mPendingAttachment;
    bool isSelf() const { return true; }
    bool loaded = false;
    bool isFullyLoaded() const { return loaded; }
    void clearAttachmentOverrides() {}
    void addAttachmentOverridesForObject(LLViewerObject*) {}
    void addChild(LLViewerObject*);
    void lazyAttach();
    S32 getAttachmentCount() const;
    LLViewerJointAttachment* getTargetAttachmentPoint(LLViewerObject* obj)
    {
        return mAttachmentPoints.at(obj->point);
    }
    virtual const LLViewerJointAttachment* attachObject(LLViewerObject*);
    virtual ~LLVOAvatar() = default;
};
struct Camera { int getCameraMode() const { return 0; } } gAgentCamera;
struct LLVOAvatarSelf : LLVOAvatar
{
    int rigUpdates = 0;
    void updateLODRiggedAttachments() { ++rigUpdates; }
    enum { ACTION_ATTACH };
    using Signal = void (*)(LLViewerObject*, const LLViewerJointAttachment*, int);
    Signal mAttachmentSignal = nullptr;
    void resolveAttachmentIdentity(LLViewerObject*);
    void registerBoundAttachment(LLViewerObject*, const LLViewerJointAttachment*, bool);
    void updateAttachmentVisibility(int) {}
    const LLViewerJointAttachment* attachObject(LLViewerObject*) override;
    LLViewerObject* getWornAttachment(const LLUUID&);
    bool isWearingAttachment(const LLUUID&) const;
} avatar;
struct AvatarPtr
{
    LLVOAvatarSelf* get() const { return &avatar; }
    LLVOAvatarSelf* operator->() const { return get(); }
    bool isNull() const { return false; }
    bool notNull() const { return true; }
} gAgentAvatarp;
bool isAgentAvatarValid() { return true; }
bool gTeleportDisplay;
LLTimer gTeleportDisplayTimer;
struct LLVoiceClient
{
    static bool instanceExists() { return false; }
    static LLVoiceClient* getInstance() { static LLVoiceClient v; return &v; }
    void setHidden(bool) {}
};
struct LLUIUsage
{
    static LLUIUsage& instance() { static LLUIUsage u; return u; }
    void logCommand(const char*) {}
};
struct LLTeleportRequest
{
    enum Status { kPending, kRestartPending, kStarted } status = kPending;
    bool local = false;
    int sent = 0;
    Status getStatus() const { return status; }
    void setStatus(Status s) { status = s; }
    bool isWithinRegion(const LLAgent*) const { return local; }
    void startTeleport();
    void restartTeleport() { startTeleport(); }
};
struct LLAgent
{
    enum { TELEPORT_NONE, TELEPORT_START, TELEPORT_REQUESTED, TELEPORT_MOVING,
           TELEPORT_START_ARRIVAL, TELEPORT_ARRIVING, TELEPORT_PENDING };
    int mTeleportState = TELEPORT_NONE;
    bool synced = true;
    LLTeleportRequest* mTeleportRequest = nullptr;
    const LLAgent* mRegionp = nullptr;
    LLTimer mTeleportCanceled;
    static inline std::map<std::string, std::string> sTeleportProgressMessages;
    bool isMaturityPreferenceSyncedWithServer() const { return synced; }
    bool hasPendingTeleportRequest();
    bool hasHeldTeleport();
    void startTeleportRequest();
    void resumeHeldTeleport();
    void teleportCancel() { mTeleportRequest = nullptr; setTeleportState(TELEPORT_NONE); }
    void setTeleportState(int state) { mTeleportState = state; }
    void setTeleportMessage(const std::string&) {}
    LLUUID getID() const { return 100; }
    LLUUID getSessionID() const { return 101; }
    int getTeleportState() const { return mTeleportState; }
    int getRegionHost() const { return 2; }
    int getHost() const { return getRegionHost(); }
    const auto* getRegion() const { return this; }
    double visit = 0;
    double getRegionChangeStartTime() const { return visit; }
} gAgent;
void LLTeleportRequest::startTeleport()
{
    ++sent;
    gAgent.setTeleportState(LLAgent::TELEPORT_START);
}
const LLAgent* LLViewerObject::getRegion() const { return gAgent.getRegion(); }
constexpr const char* FS_BRIDGE_ATTACHMENT_POINT_NAME = "bridge";
struct FSLSLBridge
{
    void processAttach(LLViewerObject*, const LLViewerJointAttachment*) { assert(false); }
    static FSLSLBridge& instance() { static FSLSLBridge b; return b; }
    LLViewerInventoryItem* getBridge() const { return nullptr; }
    std::string currentFullName() const { return {}; }
    bool canDetach(LLUUID) const { return false; }
};
using ERlvWearMask = int;
enum { RLV_LOCK_ANY, RLV_WEAR_ADD, RLV_WEAR_REPLACE, RLV_LOCK_REMOVE };
#define RLV_ASSERT assert
struct RlvActions
{
    static inline bool enabled = false;
    static bool isRlvEnabled() { return enabled; }
    static bool isEnabled() { return enabled; }
};
using rlv_handler_t = RlvActions;
struct RlvAttachPtLookup { static U8 getAttachPointIndex(LLViewerJointAttachment*) { return 0; } };
struct RlvAttachmentLockWatchdog
{
    static RlvAttachmentLockWatchdog& instance() { static RlvAttachmentLockWatchdog w; return w; }
    void onWearAttachment(const LLInventoryItem*, int) {}
    int registered = 0;
    void onAttach(LLViewerObject*, const LLViewerJointAttachment*) { ++registered; }
    bool hasLockedHUD() const { return false; }
    void updateLockedHUD() {}
    bool hasLockedAttachmentPoint(int) { return false; }
    bool isLockedAttachment(const LLViewerObject*) const { return false; }
    bool canDetach(const LLInventoryItem*) { return true; }
    int canAttach(const LLInventoryItem*, LLViewerJointAttachment**) { return RLV_WEAR_ADD; }
} gRlvAttachmentLocks;
struct AgentWearables { bool areInitialAttachmentsRequested() { return true; } } gAgentWearables;
struct LLAgentWearables
{
    static inline bool mInitialAttachmentsRequested;
    using llvo_vec_t = std::vector<LLViewerObject*>;
    static void findAttachmentsAddRemoveInfo(LLInventoryModel::item_array_t&, llvo_vec_t&, llvo_vec_t&,
                                             LLInventoryModel::item_array_t&);
    static void userRemoveMultipleAttachments(llvo_vec_t&);
    static void userAttachMultipleAttachments(LLInventoryModel::item_array_t&);
};

enum Field
{
    _PREHASH_RezMultipleAttachmentsFromInv, _PREHASH_DetachAttachmentIntoInv,
    _PREHASH_AgentData, _PREHASH_AgentID, _PREHASH_SessionID, _PREHASH_HeaderData,
    _PREHASH_CompoundMsgID, _PREHASH_TotalObjects, _PREHASH_FirstDetachAll, _PREHASH_ObjectData,
    _PREHASH_ItemID, _PREHASH_OwnerID, _PREHASH_AttachmentPt, _PREHASH_Name, _PREHASH_Description,
    _PREHASH_ObjectLocalID, ObjectDetach,
    _PREHASH_NameValue, _PREHASH_TaskData, _PREHASH_ID, _PREHASH_NameValueData, _PREHASH_NVPair
};
constexpr S32 ATTACHMENT_ADD = 128;
void pack_permissions_slam(void*, int, const LLViewerInventoryItem&) {}
struct LLMessageSystem
{
    LLUUID task;
    U32 packet = 0;
    std::string names;
    U32 getCurrentRecvPacketID() const { return packet; }
    int sender = 2;
    int getSender() const { return sender; }
    int getNumberOfBlocksFast(Field field) const { assert(field == _PREHASH_NameValueData); return 1; }
    void getUUIDFast(Field block, Field field, LLUUID& id) const
    {
        assert(block == _PREHASH_TaskData && field == _PREHASH_ID);
        id = task;
    }
    S32 getSizeFast(Field block, int index, Field field) const
    {
        assert(block == _PREHASH_ObjectData && index == 0 && field == _PREHASH_NameValue);
        return static_cast<S32>(names.size());
    }
    void getStringFast(Field block, Field field, std::string& value, int index) const
    {
        assert(index == 0 && ((block == _PREHASH_ObjectData && field == _PREHASH_NameValue) ||
                              (block == _PREHASH_NameValueData && field == _PREHASH_NVPair)));
        value = names;
    }
    uuid_vec_t adds, detaches;
    std::vector<int> objectDetaches, localIDs;
    Field message{};
    LLUUID item;
    int point = 0;
    void newMessageFast(Field field) { message = field; item = 0; point = 0; }
    void newMessage(const std::string& name)
    {
        assert(name == "ObjectDetach");
        newMessageFast(ObjectDetach);
        localIDs.clear();
    }
    void addU32Fast(Field field, int value)
    {
        assert(field == _PREHASH_ObjectLocalID && value > 0);
        localIDs.push_back(value);
    }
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
        assert(host == 2);
        if (message == ObjectDetach)
        {
            assert(!localIDs.empty());
            objectDetaches.insert(objectDetaches.end(), localIDs.begin(), localIDs.end());
            return;
        }
        assert(item.notNull());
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
void LLAttachmentsMgr::detachPhantomByUser(const LLUUID&, const LLUUID&) { assert(false); }

// Model retirement from the self joint and call the real outfit callback.
// No scene graph teardown, renderer or server response is implied.
void LLViewerObject::markDead()
{
    if (parent == &avatar)
    {
        auto* joint = avatar.mAttachmentPoints.at(point);
        if (joint->isObjectAttached(this))
        {
            LLUUID id = getAttachmentItemID();
            if (id.isNull()) LLAttachmentsMgr::instance().endBoundIdentity(*this);
            joint->removeObject(this);
            setAttachmentItemID({});
            if (id.notNull()) LLAppearanceMgr::instance().unregisterAttachment(id);
        }
    }
    parent = nullptr;
    dead = true;
}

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
        LLAttachmentsMgr::instancePtr = &mgr;
        LLNotificationsUtil::notices.clear();
        wire = {};
        gAgent = {};
        gInventory = {};
        gObjectList = {};
        LLAttachmentIdentity::pending<LLUUID>() = {};
        avatar.mAttachmentPoints.clear();
        avatar.mPendingAttachment.clear();
        avatar.loaded = false;
        avatar.rigUpdates = 0;
        avatar.mAttachmentSignal = nullptr;
        RlvActions::enabled = false;
        gRlvHandler = {};
        RlvAttachmentLockWatchdog::instance().registered = 0;
        LLAppearanceMgr::instance().version = 1;
        LLAgentWearables::mInitialAttachmentsRequested = false;
        LLSelfAttachmentTrace::session() = {};
        info_log.str("");
        warnings.str("");
        for (int id = 1; id <= count; ++id)
        {
            gInventory.items[id].id = id;
            gInventory.items[100 + id].id = id; // inventory link for a delayed create callback
            gInventory.cof.insert(id);
            attach(id, id > stale);
        }
        mgr.onTeleportFinished(true);
    }

    ~Scene()
    {
        gInventory.links.clear();
        LLAttachmentsMgr::instancePtr = nullptr;
    }

    void attach(int id, bool fresh = true)
    {
        int point = shared ? 1 : id;
        objects.emplace_back(id, fresh ? 2 : 1, LLTimer::now);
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

#include "outfit_registration.inc"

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
    s.arrive(2); // Explicit Add remains a separate action even if the simulator restores it.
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
    record(Event::Joint, {}, root.mID, 7);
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
    assert(rows.find("1234567") == std::string::npos && rows.find("888881") == std::string::npos && root.getAttachmentItemID().isNull());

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
    assert(s.mgr.addAttachmentRestore(1));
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
    gAgent.setTeleportState(LLAgent::TELEPORT_MOVING);
    assert(s.mgr.addAttachmentRequest(1, 0, true));
    assert(s.mgr.addAttachmentRequest(2, 0, true));
    s.quiet(1, 40);
    assert(!s.mgr.isAttachmentStateComplete());
    gAgent.setTeleportState(LLAgent::TELEPORT_NONE);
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
    Scene s(16, 1);
    LLTeleportRequest request;
    gAgent.mTeleportRequest = &request;
    gTeleportDisplayTimer.start = -1065.36; // 82936 returning home after a long visit
    gAgent.startTeleportRequest();
    assert(gAgent.hasHeldTeleport());
    display_teleport(16);
    assert(gAgent.hasHeldTeleport() && request.sent == 0);
    s.quiet(1, 9);
    assert(LLNotificationsUtil::notices.empty());
    s.quiet(10, 40);
    const auto& notices = LLNotificationsUtil::notices;
    assert(notices.size() == 1 && notices.front() == LLNotificationsUtil::Notice("OutfitTeleportWait", 1));
    assert(gAgent.hasHeldTeleport() && request.sent == 0);
    s.objects.front().mLastUpdateHost = 2; // region finally confirms the local object
    s.quiet(41, 45);
    assert(!gAgent.hasHeldTeleport() && request.sent == 1);
    display_teleport(16);
    assert(gAgent.getTeleportState() == LLAgent::TELEPORT_REQUESTED);
    assert(gTeleportDisplayTimer.getElapsedTimeF32() == 0);
    LLTimer::now += 62;
    display_teleport(16);
    assert(gAgent.getTeleportState() == LLAgent::TELEPORT_REQUESTED);
    LLTimer::now += 2;
    display_teleport(16);
    assert(gAgent.getTeleportState() == LLAgent::TELEPORT_NONE);
}

void maturity_and_local_teleport()
{
    for (bool local : {false, true})
    {
        Scene s;
        LLTeleportRequest request;
        request.local = local;
        gAgent.mTeleportRequest = &request;
        gAgent.synced = false;
        gTeleportDisplayTimer.start = -1185.32;
        gAgent.startTeleportRequest();
        display_teleport(2);
        assert(gAgent.hasHeldTeleport() && !s.mgr.isGateHolding());
        LLTimer::now += 90; // no intervening display ticks
        display_teleport(2);
        assert(gAgent.hasHeldTeleport() && request.sent == 0);
        gAgent.synced = true;
        gAgent.startTeleportRequest();
        assert(s.mgr.isGateHolding() == !local);
        if (!local)
        {
            assert(gAgent.hasHeldTeleport() && request.sent == 0);
            s.objects.front().mLastUpdateHost = 2;
            s.idle(91);
        }
        assert(request.sent == 1 && !gAgent.hasHeldTeleport());
        display_teleport(2);
        gAgent.setTeleportState(LLAgent::TELEPORT_MOVING);
        LLTimer::now += 22;
        display_teleport(2);
        assert(gAgent.getTeleportState() == LLAgent::TELEPORT_NONE);
    }
}

void gate_choices()
{
    for (int choice : {0, 1, 2})
    {
        Scene s;
        LLTeleportRequest request;
        request.status = LLTeleportRequest::kRestartPending;
        gAgent.mTeleportRequest = &request;
        gTeleportDisplayTimer.start = -1185.32;
        gAgent.startTeleportRequest();
        display_teleport(2);
        s.quiet(1, 10);
        assert(LLNotificationsUtil::notices.size() == 1);
        s.mgr.onGateNotice({}, {choice});
        if (choice == 0)
        {
            s.quiet(11, 19);
            assert(gAgent.hasHeldTeleport() && LLNotificationsUtil::notices.size() == 1);
            s.idle(20);
            assert(LLNotificationsUtil::notices.size() == 2);
        }
        else
        {
            assert(!gAgent.hasHeldTeleport() && !s.mgr.isGateHolding());
            assert(request.sent == (choice == 1 ? 1 : 0));
            if (choice == 2) assert(gAgent.getTeleportState() == LLAgent::TELEPORT_NONE);
        }
        assert(wire.adds.empty() && wire.detaches.empty());
        assert(gInventory.cof == std::set<LLUUID>({1, 2}));
    }
    Scene s;
    LLTeleportRequest request;
    gAgent.mTeleportRequest = &request;
    gTeleportDisplayTimer.start = -1065.36;
    gAgent.startTeleportRequest();
    display_teleport(2);
    s.mgr.mGateForced = true;
    s.quiet(1, 29);
    assert(gAgent.hasHeldTeleport() && LLNotificationsUtil::notices.empty());
    s.quiet(30, 30);
    assert(!gAgent.hasHeldTeleport() && request.sent == 1 && FSCommon::warnings == 1);
    assert(gInventory.cof == std::set<LLUUID>({1, 2}));
}
}

int main()
{
    registration_replays();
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
    maturity_and_local_teleport();
    gate_choices();
    std::cout << "Outfit delivery checks passed\n";
}
