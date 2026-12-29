// SPDX-License-Identifier: GPL-3.0-or-later
// Include the production tracker with a small scene and a deterministic clock.
#include <cassert>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <vector>
#include <map>
#include <unordered_map>

using U8 = uint8_t;
using U32 = uint32_t;
using S32 = int32_t;
using U64 = uint64_t;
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
    S32 size = 21;
    const U8* getBuffer() const { return reinterpret_cast<const U8*>(id.mData); }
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

struct TestVector
{
    double x = 0;
    double length() const { return x < 0 ? -x : x; }
    double operator*(TestVector b) const { return x * b.x; }
    TestVector operator-(TestVector b) const { return {x - b.x}; }
};
struct LLViewerCamera
{
    static LLViewerCamera* getInstance() { static LLViewerCamera camera; return &camera; }
    TestVector getOrigin() const { return {}; }
    TestVector getAtAxis() const { return {1}; }
};

struct Part
{
    TestVector position;
    TestVector getWorldPosition() const { return position; }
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
class LLViewerRegion
{
public:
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
    bool isObjectAttached(LLViewerObject* obj) const { return root == obj; }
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
    size_t getAttachmentCount() const { return mAttachmentPoints.size(); }
};
LLVOAvatar* LLViewerObject::asAvatar() { return static_cast<LLVOAvatar*>(this); }
struct ObjectList
{
    std::unordered_map<LLUUID, LLViewerObject*> scene;
    LLViewerObject* findObject(LLUUID id) const
    {
        auto it = scene.find(id);
        return it == scene.end() ? nullptr : it->second;
    }
} gObjectList;

struct TestMessages
{
    U32 starts = 0;
    std::vector<std::pair<U32, bool>> reports;
    void startAttachmentIntake() { ++starts; }
    void reportAttachmentIntake(U32 second, bool finish) { reports.emplace_back(second, finish); }
} messages;
TestMessages* gMessageSystem = &messages;
namespace LLAttachmentTraffic
{
    U32 starts = 0, hits = 0, incomplete = 0;
    std::vector<std::pair<U32, bool>> reports;
    void start() { ++starts; }
    void report(U32 second, bool finish) { reports.emplace_back(second, finish); }
    U32 regionAlias(LLViewerRegion* region) { return region ? 7 : 0; }
    void cached(LLViewerRegion*, U32, const LLUUID* id) { id ? ++hits : ++incomplete; }
    [[maybe_unused]] void full(LLViewerRegion*, U32, const LLUUID*, bool) {}
}
namespace LLAttachmentPresentation
{
    U32 starts = 0, stops = 0, arrivals = 0, departures = 0;
    void start() { ++starts; }
    void stop() { ++stops; }
    void arrive(LLVOAvatar&) { ++arrivals; }
    void forget(LLVOAvatar&) { ++departures; }
    void append(std::ostream& out, LLVOAvatar&) { out << " draw_fixture=1"; }
}

#include "delivery.inc"

static void testStartup()
{
    using namespace LLAttachmentDelivery;
    start();
    tick(); // login screen
    assert(!session->started && messages.reports.empty());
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
    body.position.x = -20;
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
    assert(!session->measuring && LLAttachmentPresentation::stops == 1);
    beginDisplay();
    endDisplay();
    session->report(at + seconds(102), false);
    assert(!session->displays && messages.reports.size() == 3);
    session->report(at + seconds(103), false);
    assert(messages.reports.size() == 4);
    depart(av);
    assert(LLAttachmentPresentation::departures == 1);
    session->startup -= seconds(104);
    finish();
    finish();
    assert(LLAttachmentPresentation::stops == 1 && messages.reports.size() == 5);
    assert(messages.reports.back().second && messages.reports == LLAttachmentTraffic::reports);
    gObjectList.scene.clear();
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

int main()
{
    testStartup();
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
    tick();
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
    for (int i = 0; i < 84; ++i) tick();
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
