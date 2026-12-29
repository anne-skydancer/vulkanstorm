// SPDX-License-Identifier: GPL-3.0-or-later
// Include the production tracker with a small scene and a deterministic clock.
#include <cassert>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <sstream>
#include <set>
#include <vector>
#include <map>
#include <unordered_map>
#include <chrono>
#include <functional>
#include <memory>
#include "../../indra/llmessage/llattachmentintake.h"
#include "../../indra/newview/llattachmenttiming.h"

void LLAttachmentTiming::Window::report(std::uint32_t, bool)
{
    *this = {};
}

using U8 = uint8_t;
using U32 = uint32_t;
using S32 = int32_t;
using U64 = uint64_t;
constexpr U32 U32_MAX = ~0u;
using F64 = double;
struct LLUUID
{
    U32 mData[4];
    LLUUID(U32 value = 0) : mData{value, 0, 0, 0} {}
    static const LLUUID null;
    bool isNull() const { return mData[0] == 0; }
    auto operator<=>(const LLUUID&) const = default;
};
const LLUUID LLUUID::null;
template<> struct std::hash<LLUUID>
{
    // Force repeatable collisions in the bounded-history test.
    size_t operator()(const LLUUID& id) const { return id.mData[0] % 65536u; }
};
class LLDataPackerBinaryBuffer
{
public:
    LLUUID id;
    U32 local = 0;
    S32 size = 21;
    LLDataPackerBinaryBuffer(U32 uuid = 0) : id(uuid) {}
    LLDataPackerBinaryBuffer(U8* bytes, S32 length)
    {
        assert(length == 20);
        std::memcpy(&id, bytes, 16);
        std::memcpy(&local, bytes+16, 4);
    }
    bool unpackUUID(LLUUID& v, const char*) const { v = id; return true; }
    bool unpackU32(U32& v, const char*) const { v = local; return true; }
    const U8* getBuffer() const { return reinterpret_cast<const U8*>(this); }
    S32 getBufferSize() const { return size; }
};
static std::ostringstream loglines;
#define LL_INFOS(channel) loglines
#define LL_ENDL '\n'
#define LL_PROFILE_ZONE_SCOPED ((void)0)
static bool on_main_thread() { return true; }
struct LLFrameTimer
{
    static inline double now = 0;
    static double getElapsedSeconds() { return now; }
};
struct MeshRepo
{
    bool header = true, skin = false;
    bool hasHeader(LLUUID) const { return header; }
    bool hasSkinInfo(LLUUID) const { return skin; }
} gMeshRepo;

class LLVector3
{
public:
    double mV[3]{};
    LLVector3(double x=0, double y=0, double z=0) : mV{x,y,z} {}
    double length() const { return std::sqrt(*this * *this); }
    double operator*(LLVector3 b) const { return mV[0]*b.mV[0] + mV[1]*b.mV[1] + mV[2]*b.mV[2]; }
    LLVector3 operator-(LLVector3 b) const { return {mV[0]-b.mV[0],mV[1]-b.mV[1],mV[2]-b.mV[2]}; }
};
struct LLVector3d
{
    double mdV[3]{};
    LLVector3d operator-(LLVector3d b) const
    {
        return {{mdV[0]-b.mdV[0],mdV[1]-b.mdV[1],mdV[2]-b.mdV[2]}};
    }
};
class LLViewerRegion;
struct LLAgent
{
    LLViewerRegion* mRegionp = nullptr;
    bool mInterestList360Enabled = true, mFSAreaSearchActive = false, m360CaptureActive = false;
    bool interestList360Enabled() const { return mInterestList360Enabled; }
    void setInterestList360Enabled(bool);
    bool wants360(const LLViewerRegion*) const;
    void refreshInterestListModes();
    void enter(LLViewerRegion*);
    double east = 0;
    LLViewerRegion* getRegion() const { return mRegionp; }
    LLVector3d getPosGlobalFromAgent(const LLVector3& v) const
    {
        return {{east + v.mV[0],v.mV[1],v.mV[2]}};
    }
} gAgent;
struct LLWorld
{
    static LLWorld* getInstance() { static LLWorld world; return &world; }
    std::vector<LLViewerRegion*> regions;
    const auto& getRegionList() const { return regions; }
};
struct LLApp { static bool isExiting() { return false; } };
bool gDisconnected = false;
const std::string IL_MODE_DEFAULT = "default", IL_MODE_360 = "360";
using LLSD = std::map<std::string, std::string>;
template<class T> struct LLHandle
{
    std::shared_ptr<T*> target = std::make_shared<T*>(nullptr);
    T* get() const { return *target; }
    bool isDead() const { return !get(); }
    void bind(T* obj) { unbind(); target = std::make_shared<T*>(obj); }
    void unbind() { *target = nullptr; }
};
struct LLViewerCamera
{
    static LLViewerCamera* getInstance() { static LLViewerCamera camera; return &camera; }
    LLVector3 eye, at{1};
    LLVector3 getOrigin() const { return eye; }
    LLVector3 getAtAxis() const { return at; }
};

struct Part
{
    LLVector3 position;
    LLVector3 getWorldPosition() const { return position; }
    S32 generation = 0;
    bool dead = false;
    bool isDead() const { return dead; }
    S32 getGeneration() const { return generation; }
    bool loaded = false, missing = false, mesh = true, terminal = true;
    S32 mNumVertices = 3, mNumIndices = 3;
    LLUUID asset = 333, mMeshID;
    std::vector<int> mJointNames{1}, mInvBindMatrix{1};
    const Part& getParams() const { return *this; }
    bool isMeshSculpt() const { return mesh; }
    const LLUUID& getSculptID() const { return asset; }
    bool isMeshAssetLoaded() const { return loaded; }
    bool isMeshAssetUnavaliable() const { return missing; }
    bool isSkinInfoUnavaliable() const { return terminal; }
    const Part* getSkinInfo() const { return mMeshID.isNull() ? nullptr : this; }
    int getNumVolumeFaces() const { return 1; }
    const Part& getVolumeFace(int) const { return *this; }
    Part* getVOVolume() { return this; }
};
struct Drawable
{
    Part* part = nullptr;
    Part* operator->() const { return part; }
    bool isNull() const { return !part; }
    bool notNull() const { return part != nullptr; }
};
class LLVOCacheEntry
{
public:
    bool mValid = true;
    U32 mPairPacket = U32_MAX, mContentPacket = U32_MAX;
#include "pair.inc"
    LLDataPackerBinaryBuffer packed;
    U32 local = 0, parent = 0;
    U32 getLocalID() const { return local; }
    U32 getParentID() const { return parent; }
    LLDataPackerBinaryBuffer* getDP() { return &packed; }
};
class LLViewerRegion
{
public:
    std::map<U32, LLVOCacheEntry> entries;
    std::map<U32, LLVOCacheEntry*> mCacheMap;
    LLViewerRegion* mImpl = this;
    bool visitAttachmentPairs(U32&);
    LLVOCacheEntry& addEntry(U32 id)
    {
        auto& e = entries[id];
        mCacheMap[id] = &e;
        e.confirmPair(25);
        return e;
    }
    U32 address = 1;
    bool mAlive = true;
    bool isAlive() const { return mAlive; }
    bool ready = true, interest = true, refuse = false;
    bool mDead = false, defer = false, rejectPost = false;
    std::string mInterestListMode = IL_MODE_DEFAULT;
    LLHandle<LLViewerRegion> mInterestPost;
    double mRetryDefaultAfter = 0.;
    ~LLViewerRegion() { mInterestPost.unbind(); }
    void circuitLive();
    void replaceSeed();
    bool interestList360Ready() const;
    void updateInterestListMode();
    std::vector<std::string> posts;
    std::function<void(bool)> respond;
    bool requestPostCapability(const std::string& cap, LLSD& body,
                               std::function<void(const LLSD&)> ok, std::function<void(const LLSD&)> fail)
    {
        assert(cap == "InterestList" && mAlive && ready && interest);
        posts.push_back(body.at("mode"));
        if (rejectPost) return false;
        if (defer)
            respond = [ok, fail](bool accepted) { (accepted ? ok : fail)({}); };
        else ok({});
        return true;
    }
    U32 attempts = 0, resets = 0;
    bool capabilitiesReceived() const { return ready; }
    bool isCapabilityAvailable(std::string_view capability) const
    {
        assert(ready && capability == "InterestList");
        return interest;
    }
    void resetInterestList()
    {
        assert(this == gAgent.getRegion() && mAlive && ready && interest);
        assert(interestList360Ready() && gAgent.interestList360Enabled());
        ++attempts;
        if (!refuse) ++resets;
    }
    LLVOCacheEntry* getCacheEntry(U32 id)
    {
        return entries.contains(id) && entries.at(id).isValid() ? &entries.at(id) : nullptr;
    }
    const auto& getHost() const { return *this; }
    U32 getAddress() const { return address; }
    U32 getPort() const { return 7; }
    bool updateCacheEntry(U32 local, const void*, const LLUUID&) { return local != 21; }
};
class LLVOAvatar;
class LLViewerObject
{
public:
    LLViewerRegion* region;
    LLUUID id;
    U32 local;
    LLViewerObject* parent = nullptr;
    std::vector<LLViewerObject*> children;
    bool dead = false, mesh = false;
    bool orphan = false;
    bool isOrphaned() const { return orphan; }
    Drawable mDrawable;
    LLViewerObject(LLViewerRegion* r, U32 uuid, U32 slot) : region(r), id(uuid), local(slot) {}
    U32 getLocalID() const { return local; }
    const LLUUID& getID() const { return id; }
    LLViewerRegion* getRegion() const { return region; }
    bool isDead() const { return dead; }
    LLViewerObject* getParent() const { return parent; }
    auto& getChildren() { return children; }
    bool isMesh() const { return mesh; }
    Part* getVolume() { return mDrawable.part; }
    LLVOAvatar* asAvatar();
};
struct Joint
{
    LLViewerObject* root;
    bool hud = false;
    bool getIsHUDAttachment() const { return hud; }
    bool isObjectAttached(LLViewerObject* obj) const { return root == obj; }
    S32 getNumObjects() const { return root ? 1 : 0; }
};
class LLVOAvatar : public LLViewerObject
{
public:
    using LLViewerObject::LLViewerObject;
    bool mIsDummy = false, self = false;
    S32 mLastRezzedStatus = -1;
    bool isFullyLoaded() const { return mLastRezzedStatus >= 3; }
    std::map<int, Joint*> mAttachmentPoints;
    bool isSelf() const { return self; }
    bool isUIAvatar() const { return false; }
    bool isControlAvatar() const { return false; }
    S32 getAttachmentCount() const
    {
        S32 count = 0;
        for (const auto& joint : mAttachmentPoints)
            if (joint.second && joint.second->root) ++count;
        return count;
    }
};
LLVOAvatar* LLViewerObject::asAvatar() { return static_cast<LLVOAvatar*>(this); }
LLVOAvatar selfAvatar(nullptr, 1000001, 1000001);
LLVOAvatar* gAgentAvatarp = &selfAvatar;
bool isAgentAvatarValid() { return gAgentAvatarp && !gAgentAvatarp->isDead(); }
namespace LLAssetType { enum EType { AT_PERSON, AT_OBJECT }; }
struct FSAssetBlacklist
{
    static FSAssetBlacklist* getInstance() { static FSAssetBlacklist instance; return &instance; }
    LLUUID blocked;
    bool isBlacklisted(const LLUUID& id, LLAssetType::EType) const { return blocked == id; }
};
struct LLViewerObjectList
{
    std::map<LLUUID, bool> mDerendered;
    std::map<U64, U32> mIPAndPortToIndex;
    std::unordered_map<U64, LLUUID> mIndexAndLocalIDToUUID;
    bool matchesAttachmentSlot(const LLViewerRegion&, U32, const LLUUID&, bool, bool) const;
    bool isAttachmentBlocked(const LLUUID&, bool) const;
    std::unordered_map<LLUUID, LLViewerObject*> scene;
    mutable U32 lookups = 0;
    LLViewerObject* findObject(LLUUID id) const
    {
        ++lookups;
        auto it = scene.find(id);
        return it == scene.end() ? nullptr : it->second;
    }
} gObjectList;
#include "slot.inc"

struct TestMessages
{
    U32 getCurrentRecvPacketID() const { return 100; }
    U32 starts = 0;
    std::vector<std::pair<U32, bool>> reports;
    void startAttachmentIntake() { ++starts; }
    void reportAttachmentIntake(U32 second, bool finish) { reports.emplace_back(second, finish); }
} messages;
TestMessages* gMessageSystem = &messages;
namespace LLAttachmentTraffic
{
    enum class Interest { Default, Surround };
    void interest(LLViewerRegion*, Interest, bool) {}
    U32 starts = 0, hits = 0, incomplete = 0;
    std::vector<std::pair<U32, bool>> reports;
    void start() { ++starts; hits = incomplete = 0; }
    void report(U32 second, bool finish) { reports.emplace_back(second, finish); }
    U32 regionAlias(LLViewerRegion* region) { return region ? 7 : 0; }
    void cached(LLViewerRegion*, U32, const LLUUID* id) { id ? ++hits : ++incomplete; }
    [[maybe_unused]] void full(LLViewerRegion*, U32, const LLUUID*, bool) {}
}
namespace LLAttachmentPresentation
{
    U32 starts = 0, stops = 0, arrivals = 0, departures = 0;
    U32 rig = U32_MAX;
    void start(std::chrono::steady_clock::time_point) { ++starts; rig = U32_MAX; }
    unsigned firstRigMs(const LLVOAvatar&) { return rig; }
    void stop() { ++stops; }
    void arrive(LLVOAvatar&) { ++arrivals; }
    void forget(LLVOAvatar&) { ++departures; }
    void append(std::ostream& out, LLVOAvatar&) { out << " draw_fixture=1"; }
}

#include "delivery.inc"
#include "interest.inc"
#include "visitor.inc"

static void testStartup()
{
    using namespace LLAttachmentDelivery;
    start();
    tick(false); // login screen
    assert(!session->started && messages.reports.empty() && !timingWindow());
    beginStartup();
    beginStartup();
    assert(messages.starts == 1 && LLAttachmentTraffic::starts == 1 && LLAttachmentPresentation::starts == 1);
    beginDisplay();
    endDisplay();
    assert(session->displays == 1);
    const auto at = session->startup;
    using namespace std::chrono;
    session->report(at + milliseconds(999), false);
    assert(messages.reports.empty());
    session->report(at + seconds(1), false);
    session->report(at + seconds(1), false);
    assert(messages.reports.size() == 1 && session->displays == 0);

    LLViewerRegion region;
    LLVOAvatar av(&region, 800, 81);
    gObjectList.scene[av.id] = &av;
    Part body;
    body.position.mV[0] = -20;
    av.mDrawable.part = &body;
    LLViewerObject root(&region, 900, 91), child(&region, 901, 92);
    gObjectList.scene[root.id] = &root;
    root.parent = &av;
    root.children.push_back(&child);
    child.parent = &root;
    Joint joint{&root};
    av.mAttachmentPoints[5] = &joint;
    appearance(av, {{{900, U8{5}}, {902, U8{6}}}, {}});
    assert(LLAttachmentPresentation::arrivals == 1);
    session->report(at + seconds(10), false);
    av.mLastRezzedStatus = 3;
    loglines.str("");
    session->observe(av, *lookup(av), nullptr);
    const auto line = loglines.str();
    assert(line.find("gap_absent=1") != std::string::npos);
    assert(line.find("region=7 rez=3 loaded=1 matched=1 parts=2 range_band=3 ahead=0 draw_fixture=1") != std::string::npos);
    session->observe(av, *lookup(av), nullptr);
    assert(loglines.str() == line);
    LLDataPackerBinaryBuffer block;
    block.id = 900;
    packed(&region, 91, &block, Step::CacheHit);
    packed(&region, 92, nullptr, Step::CacheHit);
    assert(LLAttachmentTraffic::hits == 1 && LLAttachmentTraffic::incomplete == 1);
    session->report(at + seconds(93), false); // a slow frame crossed 90
    assert(!session->measuring && LLAttachmentPresentation::stops == 0 && timingWindow());
    beginDisplay();
    endDisplay();
    assert(session->displays == 1);
    session->report(at + seconds(102), false);
    assert(!session->displays && messages.reports.size() == 4);
    session->report(at + seconds(103), false);
    assert(messages.reports.size() == 5);
    // Part-only changes and first main-view submission must survive the
    // stage-count suppression even after the spatial sampling window.
    LLViewerObject sibling(&region, 904, 94);
    sibling.parent = &root;
    root.children.push_back(&sibling);
    loglines.str("");
    session->observe(av, *lookup(av), nullptr);
    assert(loglines.str().find("children_added=1 children_lost=0") != std::string::npos);
    root.children.pop_back();
    loglines.str("");
    session->observe(av, *lookup(av), nullptr);
    assert(loglines.str().find("children_added=0 children_lost=1") != std::string::npos);
    LLAttachmentPresentation::rig = 90007;
    loglines.str("");
    session->observe(av, *lookup(av), nullptr);
    assert(loglines.str().find("first_rig_ms=90007") != std::string::npos);
    loglines.str("");
    session->observe(av, *lookup(av), nullptr);
    assert(loglines.str().empty());
    const auto limit = seconds(LLAttachmentIntake::ProfileSeconds);
    session->report(at + limit, false);
    assert(!timingWindow() && LLAttachmentPresentation::stops == 1);
    session->report(at + limit + seconds(9), false);
    assert(messages.reports.size() == 6);
    session->report(at + limit + seconds(10), false);
    assert(messages.reports.size() == 7);
    depart(av);
    assert(LLAttachmentPresentation::departures == 1);
    session->startup -= limit + seconds(11);
    finish();
    finish();
    assert(!timingWindow() && LLAttachmentPresentation::stops == 1 && messages.reports.size() == 8);
    assert(messages.reports.back().second && messages.reports == LLAttachmentTraffic::reports);
    gObjectList.scene.clear();
    loglines.str("");
}

static void testLoginGeometry()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono;
    start();
    LLViewerRegion region, other;
    gAgent.mRegionp = &region;
    gAgent.east = 1234567;
    auto& camera = *LLViewerCamera::getInstance();
    camera.eye = {10,20,30};
    camera.at = {0,1,0};
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    cameraSent(&region, camera.eye, camera.at);
    beginStartup();
    cameraSent(nullptr, camera.eye, camera.at);
    cameraSent(&region, camera.eye, {});
    cameraSent(&region, {nan}, camera.at);
    cameraSent(&region, camera.eye, {0,nan});
    assert(!session->login.anchored);
    cameraSent(&region, camera.eye, camera.at);
    const auto anchor = loglines.str();
    assert(anchor.starts_with("login_camera_ms=") && anchor.ends_with(" look_e=0 look_n=1000 look_u=0\n"));
    cameraSent(&region, {100}, {1});
    assert(loglines.str() == anchor);

    LLVOAvatar av(&region, 501, 51);
    Part body;
    body.position = {7.25,34.8,29.4};
    body.generation = -1;
    av.mDrawable.part = &body;
    auto checkpointLine = [&](const char* reason = "decloud") {
        loglines.str("");
        checkpoint(av, reason);
        const auto line = loglines.str();
        assert(line.find("1234567") == std::string::npos);
        return line;
    };
    note(&region, 53, 503, Step::Removed);
    note(&region, 54, 504, Step::Replay);
    note(&other, 52, 502, Step::Full);
    note(&region, 55, 505, Step::Full); // point zero cannot own the first pair
    session->startup -= milliseconds(40);
    note(&region, 52, 502, Step::Compressed); // preceding the appearance
    const U32 first = session->history.locate(&region,502)->firstPairMs;
    assert(first >= 40 && first != U32_MAX);
    session->startup -= milliseconds(300);
    note(&region, 52, 502, Step::Full);
    appearance(av, {{{502,U8{5}},{503,U8{6}},{504,U8{7}},{505,U8{0}}},{}});
    auto line = checkpointLine();
    assert(line.find("first_pair_ms=" + std::to_string(first) + "\n") != std::string::npos);
    assert(line.find("east_dm=") == std::string::npos);
    body.generation = 0;
    av.orphan = true;
    assert(checkpointLine().find("east_dm=") == std::string::npos);
    av.orphan = false;
    body.dead = true;
    assert(checkpointLine().find("east_dm=") == std::string::npos);
    body.dead = false;
    line = checkpointLine();
    const std::string offsets = "east_dm=-28 north_dm=148 up_dm=-6";
    assert(line.find(offsets + " eye_e_dm=0 eye_n_dm=0 eye_u_dm=0 look_e=0 look_n=1000 look_u=0") != std::string::npos);
    // A turn and an agent coordinate shift don't move the fixed origin.
    gAgent.east += 256;
    body.position.mV[0] -= 256;
    camera.eye = {12-256,21,30};
    camera.at = {0,-1,0};
    assert(checkpointLine().find(offsets + " eye_e_dm=20 eye_n_dm=10 eye_u_dm=0 look_e=0 look_n=-1000 look_u=0") != std::string::npos);
    assert(checkpointLine("progress").find("east_dm=") == std::string::npos);
    camera.at = {0,0,1};
    session->second = 10;
    assert(checkpointLine("progress").find(offsets) != std::string::npos);
    camera.eye.mV[1] = nan;
    assert(checkpointLine().find("east_dm=") == std::string::npos);
    camera.eye.mV[1] = 21;
    body.position.mV[2] = 4096;
    assert(checkpointLine().find("up_dm=40660") != std::string::npos);
    body.position.mV[2] = nan;
    assert(checkpointLine().find("east_dm=") == std::string::npos);
    body.position.mV[2] = 30;

    appearance(av, {{{503,U8{6}},{504,U8{7}}},{}});
    assert(checkpointLine().find("first_pair_ms=") == std::string::npos);
    LLDataPackerBinaryBuffer block(504);
    packed(&region,54,&block,Step::CacheHit);
    const auto hit = session->history.locate(&region,504)->firstPairMs;
    assert(hit >= 340 && hit != U32_MAX);
    assert(checkpointLine().find("first_pair_ms=" + std::to_string(hit)) != std::string::npos);
    gAgent.mRegionp = &other;
    assert(checkpointLine().find("sample_ms=") == std::string::npos);
    gAgent.mRegionp = &region;
    crossing(av);
    appearance(av, {{{504,U8{7}}},{}});
    assert(checkpointLine().find("sample_ms=") == std::string::npos);
    depart(av);
    leaveRegion(&region);
    cameraSent(&region,camera.eye,camera.at);
    assert(!session->login.region);
    camera = {};
    gAgent = {};
    finish();
    loglines.str("");
}

static void testEarlyBlocks()
{
    using namespace LLAttachmentDelivery;
    start();
    LLViewerRegion region;
    auto* regionp = &region;
    LLUUID fullid;
    U32 local_id = 0;
    struct Message
    {
        void getUUIDFast(int, int, LLUUID& id, int index) { id = 100 + index; }
        void getU32Fast(int, int, U32& local, int index) { local = 21 + index; }
    } message;
    auto* mesgsys = &message;
    constexpr int _PREHASH_ObjectData = 0, _PREHASH_FullID = 1, _PREHASH_ID = 2;
    constexpr int OUT_FULL = 1, update_type = OUT_FULL;
    LLViewerObject* objectp = nullptr;
    bool update_cache = true, decoded = false;
    int passed = 0;
    for (int i = 0; i < 2; ++i)
    {
#include "ordinary.inc"
        assert(decoded);
#include "admit.inc"
        ++passed;
    }
    assert(passed == 1 && session->history.serial == 3);
    Gaps gaps;
    gaps.add(session->history, regionp, 100, session->history.serial);
    gaps.add(session->history, regionp, 101, session->history.serial);
    assert(gaps.seen[static_cast<size_t>(Step::Full)] == 2);
    assert(gaps.last[static_cast<size_t>(Step::CacheOrder)] == 1);

    struct Prefix
    {
        int reads = 0;
        bool shortBlock = false;
        bool unpackUUID(LLUUID& id, const char*) { ++reads; if (shortBlock) return false; id = 103; return true; }
        bool unpackU32(U32& local, const char*) { ++reads; local = 24; return true; }
        bool unpackU8(U8& value, const char*) { ++reads; value = 0; return true; }
    } compressed_dp;
    U8 pcode = 0;
    for (int i = 0; i < 2; ++i)
    {
        compressed_dp.shortBlock = i != 0;
#include "compressed.inc"
        assert(decoded == (i == 0));
    }
    gaps.add(session->history, regionp, 103, session->history.serial);
    assert(gaps.last[static_cast<size_t>(Step::BadPCode)] == 1);
    assert(gaps.seen[static_cast<size_t>(Step::Compressed)] == 1);
    assert(compressed_dp.reads == 6 && session->history.serial == 5);
    assert(session->history.unattributed[static_cast<size_t>(Unkeyed::Incomplete)] == 1);
    assert(session->objects.empty());
    finish();
    loglines.str("");
}

static void testDecodeHistory()
{
    using namespace LLAttachmentDelivery;
    start();
    LLViewerRegion a, b;
    LLVOAvatar av(&a, 900, 12);
    auto gap = [&](U32 id) {
        Gaps g;
        g.add(session->history, &a, id, lookup(av)->announced);
        return g;
    };
    auto index = [](Step s) { return static_cast<size_t>(s); };

    // The full ID arrived before its outfit. Losing the object between two
    // scene checks must not destroy the only evidence of a cache rejection.
    note(&a, 21, 100, Step::Full);
    note(&a, 21, 100, Step::CacheOrder);
    note(&b, 21, 101, Step::Compressed);
    appearance(av, {{{100, U8{4}}, {101, U8{5}}, {102, U8{6}}, {103, U8{7}}}, {}});
    assert(session->objects.empty());
    assert(gap(100).before && gap(100).priorOnly && gap(100).seen[index(Step::Full)]);
    assert(gap(100).last[index(Step::CacheOrder)] && gap(101).absent);
    note(&a, 21, 100, Step::Full);
    note(&a, 21, 100, Step::Created);
    receipt(&a, 21, 100, 12, 8, Route::Ordinary);
    note(&a, 17, 100, Step::Full);
    note(&a, 17, 100, Step::CacheOrder);
    retire(&a, 21, 100);
    assert(!session->find(100) && gap(100).before && !gap(100).priorOnly);
    assert(gap(100).last[index(Step::Removed)] && gap(100).seen[index(Step::Accepted)]);
    assert(gap(100).seen[index(Step::Created)] && gap(100).seen[index(Step::CacheOrder)]);

    LLDataPackerBinaryBuffer packet{102};
    packed(&a, 23, &packet, Step::CacheHit);
    packed(&a, 23, &packet, Step::ValidCache);
    note(&a, 23, 102, Step::Replay);
    retire(&a, 23, 102, Step::CacheRemoved);
    assert(gap(102).last[index(Step::CacheRemoved)] && gap(102).seen[index(Step::Replay)]);
    assert(!gap(102).seen[index(Step::Full)] && !gap(102).seen[index(Step::Compressed)]);
    packet.id = 103;
    packet.size = 20;
    packed(&a, 23, &packet, Step::CacheHit);
    packed(&a, 23, nullptr, Step::Duplicate);
    assert(gap(103).absent && session->history.unattributed[static_cast<size_t>(Unkeyed::Incomplete)] == 2);
    checkpoint(av, "attachment_deadline");
    const auto text = loglines.str();
    assert(text.find("unobserved=4 gap_absent=2 gap_uncertain=0 gap_before=1 gap_prior_only=0") != std::string::npos);
    assert(text.find("last_removed=1") != std::string::npos && text.find("last_cache_removed=1") != std::string::npos);

    // Updating the historical record must never replace a live slot.
    receipt(&a, 25, 100, 12, 40, Route::Ordinary);
    note(&a, 25, 101, Step::Full);
    note(&a, 25, 101, Step::CreateFailed);
    assert(session->find(100) && !session->find(101) && gap(100).moved);
    retire(&a, 21, 100);
    assert(gap(100).last[index(Step::Accepted)]);
    receipt(&a, 25, 102, 12, 41, Route::Ordinary);
    assert(!session->find(100) && session->find(102) && gap(100).last[index(Step::Replaced)]);
    leaveRegion(&a);
    assert(gap(100).absent && gap(102).absent);
    Gaps other;
    other.add(session->history, &b, 101, 0);
    assert(other.last[index(Step::Compressed)]);

    // A cached object can be known but never created. Include the rejection
    // in the checkpoint while preserving the original Received classification.
    receipt(&a, 25, 102, 12, 41, Route::Cached);
    note(&a, 25, 102, Step::CreateFailed);
    receipt(&a, 26, 103, 0, 0, Route::Filtered);
    loglines.str("");
    checkpoint(av, "end");
    assert(loglines.str().find("filtered=1") != std::string::npos);
    assert(loglines.str().find("received=1") != std::string::npos);
    assert(loglines.str().find("last_create_failed=1") != std::string::npos);
    assert(loglines.str().find("last_blocked=1") != std::string::npos);

    // Force a full probe sequence. Loss is explicit and stays local.
    const U32 stride = History::CAPACITY;
    const U32 ways = History::PROBES;
    for (U32 i = 0; i <= ways; ++i) note(&a, 30 + i, 700 + i * stride, Step::Full);
    assert(session->history.evictions == 1 && gap(700).uncertain && !gap(700).absent);
    assert(gap(701).absent && gap(700 + ways * stride).seen[index(Step::Full)]);
    note(&b, 35, 1800, Step::Full);
    note(&a, 36, 1800, Step::Compressed);
    leaveRegion(&b);
    note(&a, 36, 1800, Step::LiveOrder);
    assert(gap(1800).seen[index(Step::Compressed)] && gap(1800).last[index(Step::LiveOrder)]);
    depart(av);
    finish();
    loglines.str("");
}

static void testInitialDelivery()
{
    using namespace LLAttachmentDelivery;
    start();
    LLViewerRegion region, neighbor;
    neighbor.address = 2;
    LLVOAvatar av(&region, 90, 8);
    Joint joint{nullptr};
    av.mAttachmentPoints[5] = &joint;
    const U64 host = U64{1} << 32;
    auto& local = gObjectList.mIndexAndLocalIDToUUID;
    gObjectList.mIPAndPortToIndex[host | 7] = 1;
    local[host | 8] = 90;
    gObjectList.scene[av.id] = &av;
    LLViewerObject root(&region, 100, 11);
    auto list = [&] { appearance(av, {{{100, U8{5}}}, {}}); };
    auto inbound = [&] { receipt(&region, 11, 100, 8, 24, Route::Ordinary); };
    auto none = [&] { assert(takeRequests(region).count == 0); };
    auto one = [&] {
        const auto batch = takeRequests(region);
        assert(batch.count == 1 && batch.ids[0] == 11);
        requested(&region, batch.ids.data(), batch.count);
    };

    // Both arrival orders, without advancing the clock or ticking a frame.
    // Neither a UUID alone nor a mapping rejected before admission is enough.
    list();
    none();
    gObjectList.scene[root.id] = &root;
    local[host | 11] = 100;
    note(&region, 11, 100, Step::LiveOrder);
    none();
    inbound();
    assert(!takeRequests(neighbor).count);
    one();
    inbound();
    list();
    none();
    retire(&region, 11, 100);
    appearance(av, {});
    inbound();
    none();
    list();
    one();

    auto fresh = [&] {
        retire(&region, 11, 100);
        inbound();
    };
    fresh();
    const U32 prior = 11;
    requested(&region, &prior, 1); // existing direct selection request
    none();
    fresh();
    joint.root = &root;
    root.parent = &av;
    none();
    joint.root = nullptr;
    root.parent = nullptr;
    fresh();
    joint.hud = true;
    none();
    joint.hud = false;
    fresh();
    gObjectList.mDerendered[root.id] = true;
    none();
    gObjectList.mDerendered.clear();
    fresh();
    FSAssetBlacklist::getInstance()->blocked = av.id;
    none();
    FSAssetBlacklist::getInstance()->blocked = {};
    fresh();
    receipt(&region, 11, 100, 0, 0, Route::Filtered);
    none();
    fresh();
    receipt(&region, 11, 100, 9, 25, Route::Ordinary);
    none();
    fresh();
    receipt(&region, 11, 101, 8, 25, Route::Ordinary);
    none();
    fresh();
    local[host | 11] = 101;
    none();
    local[host | 11] = 100;
    mapped(100); // no new packet or appearance needed
    one();
    fresh();
    local[host | 8] = 91;
    none();
    local[host | 8] = 90;
    mapped(90);
    one();
    fresh();
    checkCacheSlot(&region, 11, 23, nullptr); // old mismatch cannot cancel this assignment
    one();
    fresh();
    checkCacheSlot(&region, 11, 25, nullptr);
    none();
    fresh();
    LLDataPackerBinaryBuffer other{101};
    checkCacheSlot(&region, 11, 25, &other);
    none();
    fresh();
    root.region = &neighbor;
    none();
    root.region = &region;
    fresh();
    crossing(av);
    av.region = &neighbor;
    none();
    av.region = &region;
    mapped(90);
    none();
    list();
    one();
    fresh();
    appearance(av, {{{102, U8{5}}}, {}});
    none();
    list();
    retire(&region, 11, 100);
    none();
    fresh();
    depart(av);
    none();
    assert(session->wearersByTask.empty());

    // A validated, still-current cached root need not have a live object.
    gObjectList.scene.erase(root.id);
    local.erase(host | 11);
    auto& cache = region.addEntry(11);
    cache.packed.id = 100;
    cache.local = cache.packed.local = 11;
    cache.parent = 8;
    list();
    auto cached = [&] { receipt(&region, 11, 100, 8, 25, Route::Cached); };
    cached();
    cache.packed.id = 101;
    none();
    cache.packed.id = 100;
    cached();
    cache.packed.local = 12;
    none();
    cache.packed.local = 11;
    cached();
    cache.packed.size = 19;
    none();
    cache.packed.size = 21;
    cached();
    cache.parent = 9;
    none();
    cache.parent = 8;
    cached();
    local[host | 11] = 101;
    none();
    local.erase(host | 11);
    cached();
    region.mAlive = false;
    none();
    region.mAlive = true;
    one();
    retire(&region, 11, 100);
    packed(&region, 11, &cache.packed, Step::CacheHit);
    none(); // this hook runs before ordering
    packed(&region, 11, &cache.packed, Step::ValidCache);
    one();
    // Pressure on the pre-appearance FIFO cannot revoke an active demand
    // or make a successful request eligible a second time.
    for (U32 i = 0; i <= MAX_RECEIPTS; ++i)
        receipt(&region, 10000+i, 10000+i, 7, 40+i, Route::Ordinary);
    assert(session->evictions > 0 && session->find(100) && session->find(100)->requested);
    cached();
    none();
    fresh();
    leaveRegion(&region);
    none();
    cached(); // reused region address, old outfit no longer owns the request
    none();
    list();
    one();

    // A, B and C announced in that order. C then B arrive, and A has no
    // usable address. FIFO preserves eligibility order without inventing IDs.
    appearance(av, {{{110, U8{5}}, {111, U8{5}}, {112, U8{5}}}, {}});
    for (U32 id : {112u, 111u})
    {
        const U32 slot = id == 112 ? 7842u : 300u;
        auto& e = region.addEntry(slot);
        e.packed.id = id;
        e.local = e.packed.local = slot;
        e.parent = 8;
        receipt(&region, slot, id, 8, 41, Route::Compressed);
        receipt(&region, slot, id, 8, 42, Route::Compressed);
    }
    const auto fifo = takeRequests(region);
    assert(fifo.count == 2 && fifo.ids[0] == 7842 && fifo.ids[1] == 300);
    requested(&region, fifo.ids.data(), fifo.count);
    none();

    // Keep every named demand through a burst. Join each independently as
    // its local identity becomes usable. No extrapolation to UUID-only slots.
    Outfit burst;
    for (U32 i = 0; i < 435; ++i) burst.tasks[1000+i] = 5;
    appearance(av, std::move(burst));
    none();
    for (U32 i = 0; i < 435; ++i)
    {
        auto& e = region.addEntry(2000+i);
        e.packed.id = 1000+i;
        e.local = e.packed.local = 2000+i;
        e.parent = 8;
        receipt(&region, e.local, e.packed.id, 8, i+30, Route::Compressed);
    }
    std::set<U32> selected;
    for (unsigned flush = 0; flush < 28; ++flush)
    {
        const auto batch = takeRequests(region);
        assert(batch.count > 0 && batch.count <= 16);
        for (U32 i = 0; i < batch.count; ++i)
            assert(selected.insert(batch.ids[i]).second && region.entries.contains(batch.ids[i]));
        requested(&region, batch.ids.data(), batch.count);
    }
    assert(selected.size() == 435);
    none();
    depart(av);
    assert(session->wearersByTask.empty());
    finish();
    gObjectList = {};
    std::cout << "Initial UDP delivery: ordering, identity, cancellation, coalescing and 435 named roots passed\n";
}

static void testExistingPairs()
{
    using namespace LLAttachmentDelivery;
    start();
    LLViewerRegion region;
    LLVOAvatar av(&region, 90, 8);
    Joint joint{nullptr};
    av.mAttachmentPoints[5] = &joint;
    LLViewerObject root(&region, 100, 11);
    root.parent = &av;
    const U64 host = U64{1} << 32;
    gObjectList.mIPAndPortToIndex[host | 7] = 1;
    auto& local = gObjectList.mIndexAndLocalIDToUUID;
    local[host | 8] = 90;
    local[host | 11] = 100;
    gObjectList.scene[av.id] = &av;
    gObjectList.scene[root.id] = &root;
    auto add = [&](U32 slot, U32 id) -> LLVOCacheEntry& {
        auto& entry = region.addEntry(slot);
        entry.packed.id = id;
        entry.local = entry.packed.local = slot;
        entry.parent = 8;
        return entry;
    };
    for (U32 i = 1; i <= 128; ++i) add(200+i, 2000+i).setValid(false);
    add(500, 101);
    add(501, 102).parent = 9;
    auto& stale = add(502, 103);
    stale.recordContentPacket(24);
    stale.setValid(false);
    stale.setValid();
    assert(stale.getContentPacket() == U32_MAX);
    assert(!stale.hasCurrentPair()); // disk/validity alone does not confirm the UUID
    add(503, 104);
    local[host | 503] = 999;
    add(504, 105).packed.local = 700;
    auto& conflict = add(505, 106);
    conflict.recordContentPacket(23);
    checkCacheSlot(&region, 505, 24, nullptr);
    assert(conflict.hasCurrentPair() && conflict.getContentPacket() == 23);
    checkCacheSlot(&region, 505, 26, nullptr);
    assert(!conflict.hasCurrentPair() && conflict.getContentPacket() == U32_MAX);
    auto& reused = add(506,107);
    LLDataPackerBinaryBuffer alias{777};
    checkCacheSlot(&region, 506, 26, &alias);
    assert(!reused.hasCurrentPair());

    receipt(&region, 11, 100, 8, 24, Route::Ordinary);
    receipt(&region, 500, 101, 8, 25, Route::Cached);
    for (U32 i = 0; i < MAX_RECEIPTS; ++i)
        receipt(&region, 10000+i, 10000+i, 77, 30+i, Route::Compressed);
    assert(!session->find(100) && !session->find(101) && session->evictions == 2);
    Outfit outfit;
    for (U32 id = 100; id <= 107; ++id) outfit.tasks[id] = 5;
    const auto serial = session->history.serial;
    appearance(av, std::move(outfit));
    const auto first = takeRequests(region);
    assert(first.count == 1 && first.ids[0] == 11 && session->livePairs == 1);
    assert(session->cachedPairs == 0 && session->ready.at(&region).cursor == 328);
    requested(&region, first.ids.data(), first.count);
    const auto second = takeRequests(region);
    assert(second.count == 1 && second.ids[0] == 500 && session->cachedPairs == 1);
    requested(&region, second.ids.data(), second.count);
    assert(!takeRequests(region).count && session->ready.empty());
    assert(session->history.serial == serial); // lookup does not manufacture receipts
    for (U32 id = 102; id <= 107; ++id) assert(!session->find(id));
    depart(av);
    leaveRegion(&region);
    finish();
    gObjectList = {};
    std::cout << "Existing live and cached pairs survived eviction, stale/invalid slots excluded\n";
}

static void testDeliveryProfile()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono;
    start();
    beginStartup();
    LLViewerRegion region;
    LLVOAvatar av(&region, 90, 8);
    auto& local = gObjectList.mIndexAndLocalIDToUUID;
    const U64 host = U64{1} << 32;
    gObjectList.mIPAndPortToIndex[host | 7] = 1;
    local[host | 8] = 90;
    local[host | 11] = 100;
    gObjectList.scene[av.id] = &av;
    LLViewerObject root(&region, 100, 11);
    Joint joint{nullptr};
    av.mAttachmentPoints[5] = &joint;
    arrive(av);
    session->startup -= milliseconds(40);
    note(&region, 11, 100, Step::Full);
    receipt(&region, 11, 100, 8, 24, Route::Ordinary);
    gObjectList.scene[root.id] = &root;
    session->startup -= milliseconds(40);
    appearance(av, {{{100, U8{5}}}, {}});
    auto* w = lookup(av);
    assert(w->pairMs >= 40 && w->pairMs != U32_MAX && w->firstMatchMs == U32_MAX);
    const auto selected = takeRequests(region);
    assert(selected.count == 1 && selected.ids[0] == 11);
    assert(session->selectedLive == 1 && session->selectedNoDrawable == 1 &&
           session->selectedNoParent == 1 && session->selectedCached == 0);
    requested(&region, selected.ids.data(), selected.count);
    root.parent = &av;
    joint = Joint{&root};
    loglines.str("");
    session->observe(av, *w, nullptr);
    assert(loglines.str().find("gained=1 lost=0") != std::string::npos);
    assert(w->firstMatchMs >= 80 && w->firstMatchMs != U32_MAX && w->completeMs == w->firstMatchMs);
    assert(!takeRequests(region).count && w->firstChildMs == U32_MAX);
    const auto first = w->firstMatchMs;
    LLViewerObject link(&region, 101, 12);
    link.parent = &root;
    root.children.push_back(&link);
    session->startup -= milliseconds(40);
    session->observe(av, *w, nullptr);
    assert(w->firstChildMs >= first + 39 && w->firstChildMs != U32_MAX);
    loglines.str("");
    joint = Joint{nullptr};
    session->observe(av, *w, nullptr);
    assert(loglines.str().find("gained=0 lost=1 children_added=0 children_lost=1") != std::string::npos);
    assert(w->firstMatchMs == first);
    crossing(av);
    appearance(av, {{{100, U8{5}}}, {}});
    assert(w->pairMs == U32_MAX && w->completeMs == U32_MAX && w->firstChildMs == U32_MAX);
    assert(w->firstMatchMs == U32_MAX);
    session->report(session->startup + seconds(2), false);
    assert(!session->selectedLive && loglines.str().find("selection second=2 live=1") != std::string::npos);
    depart(av);
    finish();
    gObjectList = {};
    loglines.str("");
    std::cout << "Profile: delivery selection, identity, matching, children, removal and revisit passed\n";
}

static void testInterestMode()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono_literals;
    LLViewerRegion here, neighbor, other;
    LLWorld::getInstance()->regions = {&here, &neighbor, &other};
    start();
    assert(gAgent.interestList360Enabled());
    gAgent.refreshInterestListModes();
    here.mAlive = false;
    gAgent.enter(&here);
    assert(here.posts.empty() && neighbor.posts.empty() && other.posts.empty());
    here.circuitLive(); // capabilities arrived first
    gAgent.refreshInterestListModes();
    assert(here.interestList360Ready() && here.posts.size() == 1 && here.posts.front() == "360");
    assert(neighbor.posts.empty() && other.posts.empty());

    LLVOAvatar av(&here, 1, 21);
    gObjectList.scene[av.id] = &av;
    arrive(av);
    const auto t = Session::Clock::now();
    auto check = [&](auto offset) { session->checkInterest(t + offset); };
    gAgentAvatarp = nullptr;
    check(0s);
    gAgentAvatarp = &selfAvatar;
    selfAvatar.dead = true;
    check(200s);
    selfAvatar.dead = false;
    selfAvatar.mLastRezzedStatus = 1;
    check(400s);
    assert(!session->interestRegion && !here.attempts);
    selfAvatar.mLastRezzedStatus = 4;
    check(500s);
    check(619999ms);
    assert(!here.attempts);
    gAgent.enter(&here); // a redundant notification must not restart the clock
    check(620s);
    assert(here.resets == 1);
    gAgent.setInterestList360Enabled(false);
    check(800s);
    assert(here.posts.back() == "default" && !session->interestRegion && here.attempts == 1);
    gAgent.setInterestList360Enabled(true);
    check(900s);
    check(1019999ms);
    assert(here.resets == 1 && neighbor.posts.empty() && other.posts.empty());
    check(1020s);
    assert(here.resets == 2);

    // Both tools temporarily need the neighboring regions, even if the
    // automatic preference is toggled while they are open.
    gAgent.mFSAreaSearchActive = true;
    gAgent.refreshInterestListModes();
    gAgent.m360CaptureActive = true;
    gAgent.refreshInterestListModes();
    assert(neighbor.posts.size() == 1 && neighbor.interestList360Ready());
    gAgent.mFSAreaSearchActive = false;
    gAgent.refreshInterestListModes();
    assert(other.posts.size() == 1 && other.interestList360Ready());
    gAgent.setInterestList360Enabled(false);
    check(1240s);
    assert(here.interestList360Ready() && here.resets == 2 && !session->interestRegion);
    gAgent.setInterestList360Enabled(true);
    gAgent.m360CaptureActive = false;
    gAgent.refreshInterestListModes();
    assert(here.posts.size() == 3 && here.interestList360Ready());
    assert(neighbor.posts.size() == 2 && neighbor.posts.back() == "default" && other.posts == neighbor.posts);
    assert(!neighbor.attempts && !other.attempts);

    // The circuit can also arrive before the capability. A refused restore
    // on a previous region must not be stranded, or retried every frame.
    neighbor.ready = false;
    here.rejectPost = true;
    gAgent.enter(&neighbor);
    assert(here.posts.size() == 4 && !here.interestList360Ready() && neighbor.posts.size() == 2);
    neighbor.ready = true;
    neighbor.updateInterestListMode();
    assert(neighbor.interestList360Ready() && neighbor.posts.size() == 3);
    here.rejectPost = false;
    LLFrameTimer::now += 119.;
    here.circuitLive();
    assert(here.posts.size() == 4);
    LLFrameTimer::now += 1.;
    here.circuitLive();
    here.circuitLive();
    assert(here.posts.size() == 5 && here.posts.back() == "default" && here.mInterestListMode == "default");
    assert(other.posts.size() == 2 && !neighbor.attempts && !other.attempts);
    finish();
    LLFrameTimer::now = 0.;
    LLWorld::getInstance()->regions.clear();
    gAgent = {};
    gObjectList = {};
    loglines.str("");
    std::cout << "Interest mode: occupied only, self readiness, manual pause, overlapping tools and restore passed\n";
}

static void testInterestResponses()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono_literals;
    LLViewerRegion a, b;
    a.defer = true;
    gAgent.enter(&a);
    start();
    LLVOAvatar av(&a, 1, 21);
    gObjectList.scene[av.id] = &av;
    arrive(av);
    auto now = Session::Clock::now();
    session->checkInterest(now);
    auto due = [&]() { session->checkInterest(now += 120s); };
    due();
    assert(!a.attempts && a.posts.size() == 1);
    auto reply = a.respond;
    reply(false);
    assert(!a.interestList360Ready() && a.posts.size() == 1);
    due();
    assert(a.posts.size() == 2 && !a.attempts);
    reply = a.respond;
    reply(true);
    due();
    assert(a.attempts == 1);

    // Cross back before A's default request completes. Never overlap posts
    // or allow a reset on a mode that has not been acknowledged.
    gAgent.enter(&b);
    assert(b.interestList360Ready() && a.posts.back() == "default");
    reply = a.respond;
    gAgent.enter(&a);
    assert(!a.interestList360Ready() && a.posts.size() == 3 && b.posts.back() == "default");
    due();
    due();
    assert(a.attempts == 1 && a.posts.size() == 3);
    reply(true);
    assert(a.posts.size() == 4 && a.posts.back() == "360");
    reply = a.respond;
    gAgent.enter(&b);
    reply(true);
    assert(a.posts.size() == 5 && a.posts.back() == "default");
    reply = a.respond;
    reply(true);
    assert(!a.interestList360Ready() && b.interestList360Ready());

    // A replacement seed must invalidate the outstanding reply without
    // assuming the old request never reached the simulator.
    gAgent.enter(&a);
    reply = a.respond;
    a.ready = false;
    a.replaceSeed();
    gAgent.enter(&b);
    a.ready = true;
    a.updateInterestListMode();
    assert(a.posts.size() == 7 && a.posts.back() == "default");
    reply(true);
    assert(!a.mInterestPost.isDead() && !a.interestList360Ready());
    reply = a.respond;
    reply(true);
    a.replaceSeed();
    a.updateInterestListMode();
    assert(a.posts.size() == 7 && a.mInterestListMode == "default");
    b.replaceSeed();
    b.updateInterestListMode();
    assert(b.interestList360Ready() && b.posts.size() == 6);
    gDisconnected = true;
    gAgent.setInterestList360Enabled(false);
    assert(b.posts.size() == 6);
    gDisconnected = false;
    assert(!b.attempts);
    finish();
    gAgent = {};
    gObjectList = {};
    loglines.str("");
    std::cout << "Interest responses: deferred, refused, rapid return, renewed capabilities and disconnect passed\n";
}

static void testInterestSchedule()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono_literals;
    LLViewerRegion here, neighbor;
    LLVOAvatar av(&here, 1, 21), other(&neighbor, 2, 22);
    gAgent.enter(&here);
    gObjectList.scene = {{av.id, &av}, {other.id, &other}};
    start();
    Joint joint{nullptr}, second{nullptr}, adjacent{nullptr};
    av.mAttachmentPoints = {{5, &joint}, {6, &second}};
    other.mAttachmentPoints[5] = &adjacent;
    appearance(other, {{{4, U8{5}}}, {}});
    av.mLastRezzedStatus = 3; // declouded, but still bare
    appearance(av, {{{3, U8{5}}}, {}});
    const auto t = Session::Clock::now();
    auto check = [&](auto offset) { session->checkInterest(t + offset); };
    tick(false);
    assert(!session->interestRegion);
    here.ready = false;
    check(0s);
    here.ready = true;
    check(200s);
    const auto before = gObjectList.lookups;
    for (int i = 0; i < 120000; ++i) check(200s + std::chrono::milliseconds(i));
    assert(!here.attempts && gObjectList.lookups == before);
    check(320s);
    check(320s);
    check(439999ms);
    assert(here.resets == 1);
    here.refuse = true;
    check(440s);
    here.refuse = false;
    check(441s);
    assert(here.attempts == 2 && here.resets == 1);
    check(560s);
    assert(here.resets == 2);

    // The last root arrives just before the check, after the last sample.
    LLViewerObject root(&here, 3, 23), extra(&here, 7, 27);
    root.parent = extra.parent = &av;
    gObjectList.scene[root.id] = &root;
    joint.root = &root;
    av.mLastRezzedStatus = 1; // local work alone does not require more objects
    check(680s);
    check(800s);
    assert(here.resets == 2 && !neighbor.attempts);
    joint.root = &extra; // same count, wrong UUID
    check(920s);
    assert(here.resets == 3);
    joint.root = &root;
    appearance(av, {{{3, U8{5}}}, {6}});
    check(1040s);
    assert(here.resets == 4);
    second.root = &extra;
    check(1160s);
    assert(here.resets == 4);
    root.dead = true;
    check(3600s); // missed frames, beyond the profiling window
    check(3601s);
    check(3719999ms);
    assert(here.resets == 5);
    here.interest = false;
    check(3720s);
    assert(here.resets == 5);
    here.interest = true;
    here.mAlive = false;
    check(3840s);
    here.mAlive = true;
    check(3959s);
    check(4078s);
    assert(here.resets == 5);
    check(4079s);
    assert(here.resets == 6);

    // Re-entering the same connected region between frames restarts the visit.
    gAgent.enter(&neighbor);
    gAgent.enter(&here);
    check(4199s);
    assert(here.resets == 6);
    gAgent.enter(&neighbor);
    check(4319s);
    check(4438999ms);
    assert(here.resets == 6 && !neighbor.attempts);
    check(4439s);
    assert(neighbor.resets == 1);
    leaveRegion(&neighbor);
    appearance(other, {{{4, U8{5}}}, {}});
    check(4559s); // reused region address
    assert(neighbor.resets == 1);
    session->nextInterestCheck = t;
    tick(false); // suppressed while logging out or teleporting
    assert(neighbor.resets == 1);
    tick(true);
    assert(neighbor.resets == 2);
    depart(other);
    check(5000s);
    assert(neighbor.resets == 2 && here.resets == 6);
    finish();
    gAgent = {};
    gObjectList = {};
    loglines.str("");
    std::cout << "Interest schedule: readiness, deadlines, refusal, completion, stalls and visits passed\n";
}

static void testInterestScope()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono_literals;
    start();
    LLViewerRegion region;
    gAgent.enter(&region);
    LLVOAvatar av(&region, 1, 21), replacement(&region, 1, 31);
    gObjectList.scene[av.id] = &av;
    auto now = Session::Clock::now();
    session->checkInterest(now);
    auto due = [&](U32 count)
    {
        session->checkInterest(now += 120s);
        assert(region.attempts == count);
    };
    due(0); // empty region
    arrive(av);
    due(1); // still awaiting appearance
    appearance(av, {});
    due(1); // a legitimate system avatar
    appearance(av, {{{2, U8{5}}}, {}});
    Joint joint{nullptr, true};
    av.mAttachmentPoints[5] = &joint;
    due(1); // HUD
    joint.hud = false;
    appearance(av, {{{2, U8{31}}}, {32}});
    due(1); // remote avatar has no joints for HUD points
    appearance(av, {{{2, U8{5}}}, {}});
    gObjectList.mDerendered[2] = true;
    due(1);
    gObjectList.mDerendered.clear();
    FSAssetBlacklist::getInstance()->blocked = 2;
    due(1);
    FSAssetBlacklist::getInstance()->blocked = av.id;
    due(1);
    FSAssetBlacklist::getInstance()->blocked = {};
    av.dead = true;
    due(1);
    av.dead = false;
    gObjectList.scene[av.id] = &replacement;
    due(1);
    gObjectList.scene[av.id] = &av;
    due(2);
    crossing(av);
    av.mLastRezzedStatus = 3;
    due(2); // do not reuse the previous visit's outfit
    appearance(av, {{{2, U8{5}}}, {}});
    LLViewerObject root(&region, 2, 22);
    gObjectList.scene[root.id] = &root;
    joint.root = &root;
    root.parent = &replacement;
    due(3);
    root.parent = &av;
    due(3);
    appearance(av, {{{2, U8{0}}}, {}});
    joint.root = nullptr;
    due(4); // parented, still waiting for a joint
    joint.root = &root;
    due(4);
    LLViewerObject extra(&region, 3, 23);
    extra.parent = &av;
    Joint second{&extra};
    av.mAttachmentPoints[6] = &second;
    appearance(av, {{{2, U8{0}}}, {5}});
    due(5); // same total, but point 5 has only the named root
    appearance(av, {{{2, U8{0}}}, {6}});
    due(5);
    appearance(av, {{{2, U8{5}}}, {0}});
    due(5);
    second.root = nullptr;
    due(6);
    finish();
    gAgent = {};
    gObjectList = {};
    loglines.str("");
    std::cout << "Interest scope: empty, provisional, blocked, stale and reparented avatars passed\n";
}

static void testInterestCrowd()
{
    using namespace LLAttachmentDelivery;
    using namespace std::chrono;
    LLViewerRegion region;
    gAgent.enter(&region);
    start();
    constexpr U32 people = 72, slots = 20;
    std::vector<LLVOAvatar> avatars;
    std::vector<LLViewerObject> roots;
    std::vector<Joint> joints;
    avatars.reserve(people);
    roots.reserve(people * slots);
    joints.reserve(people * slots);
    for (U32 i = 1; i <= people; ++i)
    {
        auto& av = avatars.emplace_back(&region, i, i);
        gObjectList.scene[av.id] = &av;
        Outfit outfit;
        for (U8 point = 1; point <= slots; ++point)
        {
            const U32 id = people + (i - 1) * slots + point;
            auto& root = roots.emplace_back(&region, id, id);
            gObjectList.scene[root.id] = &root;
            root.parent = &av;
            av.mAttachmentPoints[point] = &joints.emplace_back(&root);
            outfit.tasks[root.id] = point;
        }
        appearance(av, std::move(outfit));
    }
    auto now = Session::Clock::now();
    session->checkInterest(now);
    constexpr U32 samples = 1000;
    const auto startTime = Session::Clock::now();
    for (U32 i = 0; i < samples; ++i) session->checkInterest(now += seconds(120));
    const auto elapsed = Session::Clock::now() - startTime;
    assert(!region.attempts);
    // One regional request for a partial wearer and two bare wearers.
    for (U32 i = 0; i < 2 * slots + 1; ++i) roots[i].dead = true;
    session->checkInterest(now += seconds(120));
    assert(region.attempts == 1);
    for (auto& root : roots) root.dead = false;
    session->checkInterest(now += seconds(120));
    assert(region.attempts == 1);
    finish();
    gAgent = {};
    gObjectList = {};
    loglines.str("");
    std::cout << "Interest crowd: 72 wearers, 1440 attached roots, mean complete check "
              << duration<double, std::micro>(elapsed).count() / samples << " us\n";
}

int main()
{
    selfAvatar.self = true;
    selfAvatar.mLastRezzedStatus = 4;
    testInterestMode();
    testInterestResponses();
    testInterestSchedule();
    testInterestScope();
    testInterestCrowd();
    testExistingPairs();
    testInitialDelivery();
    testStartup();
    testDeliveryProfile();
    testLoginGeometry();
    testEarlyBlocks();
    testDecodeHistory();
    using namespace LLAttachmentDelivery;
    start();
    LLViewerRegion a, b;
    LLVOAvatar av(&a, 1, 21);
    gObjectList.scene[av.id] = &av;
    av.self = true;
    arrive(av);
    assert(session->people.empty());
    av.self = false;
    arrive(av);
    auto* wearer = lookup(av);
    assert(wearer && !wearer->revision);
    appearance(av, {});
    assert(wearer->revision == 1 && !wearer->outfit.size());
    appearance(av, {{{2, U8{0}}, {3, U8{5}}, {4, U8{5}}}, {7, 6, 6}});
    appearance(av, {{{4, U8{5}}, {2, U8{0}}, {3, U8{5}}}, {6, 7, 6}});
    assert(wearer->revision == 2 && wearer->outfit.size() == 6);
    assert(wearer->counts[static_cast<size_t>(Stage::Provisional)] == 4);
    appearance(av, {{{2, U8{5}}, {3, U8{5}}, {4, U8{5}}}, {6, 7, 6}});
    assert(wearer->revision == 3);
    appearance(av, {{{2, U8{5}}}, {}});
    auto expect = [&](Stage stage) {
        checkpoint(av, "test");
        assert(wearer->roots.at(2).stage == stage);
    };
    expect(Stage::Unobserved);
    receipt(&b, 22, 2, 21, 100, Route::Cached);
    expect(Stage::Unobserved);
    receipt(&a, 22, 2, 0, 0, Route::Filtered);
    expect(Stage::Filtered);
    receipt(&a, 22, 2, 21, 101, Route::Compressed);
    receipt(&a, 22, 2, 21, 102, Route::Cached);
    expect(Stage::Received);
    LLViewerObject root(&a, 2, 22);
    gObjectList.scene[root.id] = &root;
    wait(&root, 21);
    expect(Stage::Waiting);
    resolved(&root, &av);
    expect(Stage::Parent);
    root.parent = &av;
    expect(Stage::Joint);
    Joint joint{&root};
    av.mAttachmentPoints[6] = &joint;
    expect(Stage::Point);
    av.mAttachmentPoints.clear();
    av.mAttachmentPoints[5] = &joint;
    expect(Stage::NoMesh);
    LLViewerObject child(&a, 19, 39);
    child.mesh = true;
    child.parent = &root;
    root.children.push_back(&child);
    expect(Stage::Drawable);
    Part p;
    child.mDrawable.part = &p;
    expect(Stage::Demand);
    request(child, p.asset, 2);
    expect(Stage::Geometry);
    p.asset = 334;
    expect(Stage::Demand);
    p.loaded = true;
    p.mNumVertices = 1;
    expect(Stage::Placeholder);
    p.mNumVertices = 3;
    expect(Stage::Usable);
    gMeshRepo.header = false;
    expect(Stage::Skin);
    gMeshRepo.header = true;
    gMeshRepo.skin = true;
    expect(Stage::FailedSkin);
    p.terminal = false;
    expect(Stage::Skin);
    p.mMeshID = 333;
    expect(Stage::Skin);
    p.mMeshID = 334;
    p.mJointNames.clear();
    expect(Stage::Skin);
    p.mJointNames.push_back(1);
    expect(Stage::Usable);
    p.missing = true;
    expect(Stage::Unavailable);
    p.missing = false;
    p.mesh = false;
    expect(Stage::Unavailable);
    p.mesh = true;
    root.mesh = true;
    expect(Stage::Drawable); // a usable child cannot conceal a missing root mesh
    root.mesh = false;
    const auto changes = session->transitions;
    LLFrameTimer::now += 3;
    tick(true);
    assert(session->transitions == changes + 1);
    expect(Stage::Usable);
    assert(session->transitions == changes + 1);
    assert(wearer->roots.at(2).routes == 6);
    receipt(&a, 32, 12, 21, 103, Route::Ordinary);
    appearance(av, {{{12, U8{5}}}, {}}); // same number, new identity, object before appearance
    assert(wearer->revision == 5 && !wearer->roots.contains(2));
    assert(wearer->roots.at(12).stage == Stage::Received);
    receipt(&a, 32, 13, 21, 104, Route::Ordinary);
    retire(&a, 32, 12);
    assert(!session->find(12) && session->find(13));
    receipt(&b, 32, 14, 21, 105, Route::Cached);
    leaveRegion(&a);
    assert(!session->find(13) && session->find(14));
    retire(&b, 32, LLUUID::null);
    assert(session->objects.empty() && session->slots.empty() && session->byID.empty());
    LLVOAvatar replacement(&a, 1, 21);
    arrive(replacement);
    depart(av);
    assert(lookup(replacement) && !lookup(av));
    depart(replacement);
    assert(session->people.empty());

    for (U32 i = 1; i <= MAX_RECEIPTS + 4; ++i) receipt(&a, i, i, 21, i, Route::Compressed);
    assert(session->objects.size() == MAX_RECEIPTS && session->evictions == 4);
    assert(!session->find(4) && session->find(5));
    leaveRegion(&a);
    std::vector<LLVOAvatar> crowd;
    crowd.reserve(84);
    for (U32 i = 0; i < 84; ++i)
    {
        auto& person = crowd.emplace_back(&a, 100 + i, 21 + i);
        gObjectList.scene[person.id] = &person;
        appearance(person, {{{500 + i, U8{5}}}, {}});
        receipt(&a, 500 + i, 500 + i, 21 + i, 4, Route::Cached);
    }
    LLFrameTimer::now += 5;
    for (int i = 0; i < 84; ++i) tick(true);
    for (auto& person : crowd)
    {
        assert(lookup(person)->roots.begin()->second.stage == Stage::Received);
        depart(person);
    }
    for (U32 i = 0; i < 1100; ++i)
    {
        arrive(av);
        appearance(av, {{{2, U8{5}}, {3, U8{7}}}, {}});
        depart(av);
    }
    assert(session->people.empty() && session->transitions > MAX_TRANSITIONS);
    assert(session->entered == session->departed);
    finish();
    finish();
    assert(!session);
    std::cout << "Attachment delivery: identity, cache, adoption, geometry, skin, lifecycle and pressure passed\n";
}
