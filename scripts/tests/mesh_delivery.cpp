// SPDX-License-Identifier: GPL-3.0-or-later
// The generated includes come from llmeshrepository.{h,cpp}, llvovolume.cpp and llvoavatar.cpp.
#include "llfirstmesh.h"
#include "llmeshstream.h"
#include "llmeshretry.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define LL_PROFILE_ZONE_SCOPED
#define LL_PROFILE_ZONE_NAMED(name)
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR
#define LL_WARNS(tag) Sink{}
#define LL_ERRS() Sink{}
#define llassert(what)
#define LL_ENDL 0
struct Sink { template<class T> Sink& operator<<(T) { return *this; } };
struct LLUUID
{
    int value;
    LLUUID(int id = 0) : value(id) {}
    operator int() const { return value; }
    bool notNull() const { return value != 0; }
};
template<> struct std::hash<LLUUID> { std::size_t operator()(const LLUUID& id) const { return std::hash<int>()(id.value); } };
template<class T> T llmax(T a, T b) { return std::max(a, b); }
template<class T> T llmin(T a, T b) { return std::min(a, b); }
using S32 = int;
using U32 = unsigned;
using F32 = float;
using F64 = double;
using U64 = std::uint64_t;
using S64 = std::int64_t;
using U8 = unsigned char;
double mesh_retry_jitter_unit() { return 0.; }
struct LLTimer
{
    inline static double now = 0;
    double start = now;
    double getElapsedTimeF32() const { return now - start; }
    void reset() { start = now; }
    static double getTotalSeconds() { return now; }
};
struct LLFrameTimer : LLTimer
{
    static inline U32 count = 1;
    static inline bool held = false;
    static U32 getFrameCount() { return held ? count : ++count; }
};
struct { double seconds = 0.05; double value() const { return seconds; } } gFrameIntervalSeconds;
enum EMeshRequestType { MESH_REQUEST_LOD, MESH_REQUEST_SKIN };
struct LLMutexLock
{
    bool* busy;
    explicit LLMutexLock(bool* flag) : busy(flag) { assert(!*busy); *busy = true; }
    ~LLMutexLock() { *busy = false; }
};
// counts for objects that have a count, and deletes those made with new
template<class T> struct LLPointer
{
    T* value = nullptr;
    LLPointer(T* ptr = nullptr) : value(ptr) { hold(); }
    LLPointer(const LLPointer& other) : value(other.value) { hold(); }
    LLPointer& operator=(LLPointer other) { std::swap(value, other.value); return *this; }
    ~LLPointer()
    {
        if constexpr (requires { value->refs; }) if (value && !--value->refs && value->heap) delete value;
    }
    void hold() { if constexpr (requires { value->refs; }) if (value) ++value->refs; }
    operator T*() const { return value; }
    T* get() const { return value; }
    T* operator->() const { return value; }
    bool notNull() const { return value; }
};
enum { LL_SCULPT_TYPE_SPHERE = 1, LL_SCULPT_TYPE_MESH = 5, LL_SCULPT_TYPE_MASK = 7 };
struct LLVolumeParams
{
    LLUUID id = 0;
    int type = LL_SCULPT_TYPE_MESH;
    LLUUID getSculptID() const { return id; }
    int getSculptType() const { return id > 0 ? type : 0; }
    bool isMeshSculpt() const { return getSculptType() == LL_SCULPT_TYPE_MESH; }
    bool operator==(const LLVolumeParams& rhs) const { return id == rhs.id && type == rhs.type; }
};
struct LLVolumeLODGroup
{
    static constexpr int NUM_LODS = 4;
    static int getVolumeDetailFromScale(int detail) { return detail; }
    static F32 getVolumeScaleFromDetail(int detail) { return static_cast<F32>(detail); }
};
struct LLVolume
{
    struct Face { int mNumVertices, mNumIndices; };
    LLVolumeParams params;
    int detail = 3, copies = 0, vertices = 3;
    bool loaded = false, missing = false;
    const LLVolumeParams& getParams() const { return params; }
    int getDetail() const { return detail; }
    int getNumVolumeFaces() const { return 1; }
    Face getVolumeFace(int) const { return {vertices, 3}; }
    void setMeshAssetLoaded(bool on) { loaded = on; if (on) missing = false; }
    void setMeshAssetUnavaliable(bool on) { if (!loaded) missing = on; }
    bool isMeshAssetUnavaliable() const { return missing; }
    bool isMeshAssetLoaded() const { return loaded; }
    void copyVolumeFaces(LLVolume*) { ++copies; }
};
struct LLPrimitive
{
    std::map<std::pair<int, int>, LLVolume> cache;
    static LLPrimitive* getVolumeManager() { static LLPrimitive manager; return &manager; }
    LLVolume* refVolume(const LLVolumeParams& params, int detail)
    {
        auto& volume = cache[{params.id, detail}];
        volume.params = params;
        volume.detail = detail;
        return &volume;
    }
    void unrefVolume(LLVolume*) {}
};
struct LLViewerStatsRecorder
{
    static LLViewerStatsRecorder& instance() { static LLViewerStatsRecorder recorder; return recorder; }
    void meshLoaded() {}
};
struct LLMeshSkinInfo
{
    int mMeshID;
    std::vector<int> mJointNames{1}, mInvBindMatrix{1};
    unsigned sizeBytes() const { return 64; }
};
struct LLModel { struct Decomposition { unsigned sizeBytes() const { return 32; } }; };
static bool meshLock = false, resultLock = false;
struct LLVOVolume
{
    inline static int alive = 0;
    int refs = 0;
    bool heap = false;
    LLPointer<LLVolume> mVolumep;
    LLPointer<LLVolume>& volume = mVolumep;
    float urgency = 1.f;
    int requested = 3, loaded = 0, skins = 0, missing = 0, retried = 0;
    int skinPending = -1;
    bool worn = true;
    bool dead = false;
    LLMeshSkinInfo* skin = nullptr;
    std::function<void()> changed;
    explicit LLVOVolume(LLVolume* data = nullptr) : mVolumep(data) { ++alive; }
    LLVOVolume(const LLVOVolume&) = delete;
    ~LLVOVolume() { unregisterOldMeshAndSkin(); --alive; }
    void unregisterOldMeshAndSkin();
    void change(LLVolume& next) // what setVolume() does when the shape becomes another one
    {
        const LLVolumeParams volume_params = next.params;
#include "change.inc"
        mVolumep = &next;
    }
    bool isDead() const { return dead; }
    LLVolume* getVolume() const { return volume; }
    int getMeshID() const { return volume->params.id; }
    int getLOD() const { return requested; }
    bool isAttachment() const { return worn; }
    bool isAnimatedObject() const { return false; }
    bool isSkinInfoUnavaliable() const { return false; }
    template<class Avatar> int firstWornLOD(Avatar&) const { return requested; }
    int skinPendingLOD() const { return skinPending; }
    void forceLOD(int lod) { requested = lod; }
    LLMeshSkinInfo* getSkinInfo() const { return skin; }
    void notifyMeshLoaded()
    {
        assert(!meshLock && !resultLock);
        ++loaded;
        if (changed) changed();
    }
    void notifySkinInfoLoaded(LLMeshSkinInfo* info) { ++skins; skin = info; }
    void notifySkinInfoUnavailable() { ++missing; }
    void setVolume(const LLVolumeParams&, int)
    {
        assert(!meshLock && !resultLock);
        ++missing;
        if (changed) changed();
    }
};
#ifdef __GNUC__
#pragma GCC diagnostic ignored "-Wreorder" // the order of the members in PendingRequestBase
#endif
#include "requests.inc"
#include "waiting.inc"
struct LLMeshRepository
{
    using mesh_load_map = std::unordered_map<LLUUID, MeshLoadData>;
    using skin_load_map = mesh_load_map;
    mesh_load_map mLoadingMeshes[4], mLoadingSkins;
    std::unordered_map<LLUUID, MeshDemand> mSkinInFlight;
    using skin_map = std::map<int, LLPointer<LLMeshSkinInfo>>;
    skin_map mSkinMap;
    std::set<int> mLoadingPhysicsShapes, mLoadingDecompositions;
    bool* mMeshMutex = &meshLock;
    unsigned sCacheBytesSkins = 0, decomp = 0, physics = 0;
    MeshDemand mLastDemand = 0;
    inline static int sLODPending = 0;
    std::vector<std::shared_ptr<PendingRequestBase>> mPendingRequests;
    struct LLMeshRepoThread* mThread = nullptr;
    void unregisterMesh(LLVOVolume*, const LLVolumeParams&, S32);
    void unregisterSkinInfo(const LLUUID&, LLVOVolume*);
    S32 loadMesh(LLVOVolume*, const LLVolumeParams&, S32, S32);
    const LLMeshSkinInfo* getSkinInfo(const LLUUID&, LLVOVolume*);
    void dispatch(S32 active_count, S32 request_high_water);
    void notifyMeshLoaded(const LLVolumeParams&, LLVolume*, int);
    void notifyMeshUnavailable(const LLVolumeParams&, int, int, MeshDemand);
    void notifySkinInfoReceived(LLMeshSkinInfo*);
    void notifySkinInfoUnavailable(const LLUUID&, MeshDemand);
    void notifyDecompositionReceived(LLModel::Decomposition*, bool shape) { shape ? ++physics : ++decomp; }
    bool isAskedFor(const LLVOVolume&) const;
    void retryGivenUp(LLVOVolume* object) { ++object->retried; }
    bool headerGaveUp(int) const { return false; }
    int getActualMeshLOD(const LLVolumeParams&, int requested) const { return requested; }
    static void metricsProgress(int) {}
    // true when the object was not on the list
    bool add(LLVOVolume& object, int lod = 3)
    {
        auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        const LLUUID id = object.getMeshID();
        const std::size_t before = loads.count(id) ? loads.at(id).mVolumes.size() : 0;
        if (lod < 0) getSkinInfo(id, &object);
        else loadMesh(&object, object.getVolume()->getParams(), lod, -1);
        return loads.count(id) && loads.at(id).mVolumes.size() > before;
    }
    void remove(LLVOVolume& object, int lod = 3)
    {
        if (lod < 0) unregisterSkinInfo(object.getMeshID(), &object);
        else unregisterMesh(&object, object.getVolume()->getParams(), lod);
    }
    MeshDemand demand(int id, int lod = 3) const
    {
        const auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        auto it = loads.find(id);
        return it == loads.end() ? 0 : it->second.mDemand;
    }
} gMeshRepo;
struct LLMeshRepoThread
{
#include "results.inc"
    std::vector<std::pair<int, MeshDemand>> asked; // level (-1: skin) and number, in the order of dispatch
    void loadMeshLOD(const LLVolumeParams&, S32 lod, MeshDemand demand) { asked.emplace_back(lod, demand); }
    std::deque<UUIDBasedRequest> mSkinRequests;
    void loadMeshSkinInfo(const LLUUID& id, MeshDemand demand)
    {
        asked.emplace_back(-1, demand);
        mSkinRequests.emplace_back(id, demand);
    }
    void skinFromHeader(const LLUUID&, U8*, S32, S64, S32);
    bool serviceSkin(UUIDBasedRequest&, RequestStats::Clock::time_point&);
    bool releaseSkinForRetry(const LLUUID&, MeshDemand);
    void retrySkin(const LLUUID&, const RequestStats&);
    MeshRepoWake mWake;
    bool header = true, pending = false, givenUp = false, issued = true;
    unsigned decodes = 0, fetches = 0, failures = 0;
    LLMeshSkinInfo decoded{0};
    bool hasHeader(LLUUID) const { return header; }
    bool headerPending(LLUUID) const { return pending; }
    bool headerGaveUp(LLUUID) const { return givenUp; }
    void noteLoadFailure(LLUUID, U8, bool) { ++failures; }
    bool fetchMeshSkinInfo(LLUUID, const RequestStats&)
    {
        assert(!meshLock && !resultLock && !queueLock);
        ++fetches;
        return issued;
    }
    bool skinInfoReceived(const LLUUID& id, U8* data, S32 size)
    {
        assert(!meshLock && !resultLock && !queueLock && size == 1);
        ++decodes;
        if (*data != 42) return false;
        decoded.mMeshID = id;
        mSkinInfoQ.push_back(&decoded);
        return true;
    }
    struct FailedAsk { int mId; bool mPhysics; double mAskAgainAt; };
    bool queueLock = false;
    bool* mMutex = &queueLock;
    bool* mLoadedMutex = &resultLock;
    std::deque<LoadedMesh> mLoadedQ;
    std::deque<LODRequest> mUnavailableQ, mHeldUnavailable;
    llmeshstream::Buffer<LoadedMesh> mStream;
    U32 mStreamFrame = 0;
    std::deque<LLPointer<LLMeshSkinInfo>> mSkinInfoQ;
    std::deque<UUIDBasedRequest> mSkinUnavailableQ;
    std::list<LLModel::Decomposition*> mDecompositionQ, mPhysicsQ;
    std::deque<FailedAsk> mFailedAskQ;
    void notifyLoadedMeshes();
    void complete(LLVolume& volume)
    {
        mLoadedQ.emplace_back(&volume, volume.params, volume.detail, gMeshRepo.demand(volume.params.id, volume.detail));
    }
    void fail(LLVolume& volume)
    {
        mUnavailableQ.emplace_back(volume.params, volume.detail, gMeshRepo.demand(volume.params.id, volume.detail));
    }
    void failSkin(int id) { mSkinUnavailableQ.emplace_back(id, gMeshRepo.demand(id, -1)); }
};
F32 calculate_score(LLVOVolume* object) { return object->urgency; }
#include "skin_jobs.inc"
#include "asking.inc"
#include "intake.inc"
#include "leaving.inc"
void LLMeshRepository::dispatch(S32 active_count, S32 request_high_water)
{
#include "dispatch.inc"
}

struct Wearer
{
    llfirstmesh::Budget budget;
    unsigned gFrameCount = 1;
    void visit(LLVOVolume* volume, llfirstmesh::Scan& scan)
    {
        LLVolume* mesh = volume->getVolume();
        const auto& params = mesh->getParams();
#include "wearer.inc"
    }

    llfirstmesh::Scan inspect(LLVOVolume& volume)
    {
        llfirstmesh::Scan scan;
        visit(&volume, scan);
        return scan;
    }
};

// A crowd arrives in one go: one share per frame, person by person, the nearest first, and nobody is left out.
static void stream()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    constexpr int PEOPLE = 60, PIECES = 4; // 2 MB a piece, 8 MB a person: two people a frame
    std::vector<LLVolume> meshes(PEOPLE * PIECES);
    std::vector<LLVOVolume> crowd(PEOPLE * PIECES);
    for (int i = 0; i < PEOPLE * PIECES; ++i)
    {
        meshes[i].params.id = 200000 + i;
        meshes[i].vertices = 32000;
        crowd[i].volume = &meshes[i];
        crowd[i].urgency = 1.f + (i * 7) % PEOPLE; // the pieces of all people mixed
        assert(repo.add(crowd[i]));
    }
    for (auto& mesh : meshes) worker.complete(mesh);
    LLMeshRepoThread::LODRequest late(meshes[0].params, 3, repo.demand(200000)); // the least urgent also failed once
    worker.mUnavailableQ.push_back(late);
    for (int frame = 1; frame <= PEOPLE / 2; ++frame)
    {
        LLFrameTimer::held = true;
        ++LLFrameTimer::count;
        worker.notifyLoadedMeshes();
        // An accidental repeated entry still cannot spend another geometry share.
        for (int extra = 0; extra < frame % 3 * 24; ++extra) worker.notifyLoadedMeshes();
        LLFrameTimer::held = false;
        for (auto& obj : crowd) assert(obj.loaded == (obj.urgency > PEOPLE - 2 * frame) && !obj.missing);
        assert((int)worker.mStream.size() == (PEOPLE - 2 * frame) * PIECES);
    }
    assert(worker.mHeldUnavailable.empty() && repo.mLoadingMeshes[3].empty());

    // a slow frame: at least one piece, and no more than the time allows
    for (int i = 0; i < 3; ++i)
    {
        crowd[i].changed = []() { LLTimer::now += 0.005; };
        assert(repo.add(crowd[i]));
        worker.complete(meshes[i]);
    }
    for (std::size_t left : {2, 1, 0}) { worker.notifyLoadedMeshes(); assert(worker.mStream.size() == left); }

    // the pace is the clock's: after a frame of half a second ten shares come in, 43 of these pieces of 3.7 MB; after one
    // that took a minute no more than forty shares, 174 of them
    for (auto& obj : crowd) obj.changed = nullptr;
    for (auto& mesh : meshes) mesh.vertices = 60000;
    for (double length : {0.5, 60.})
    {
        for (int i = 0; i < 200; ++i) { assert(repo.add(crowd[i])); worker.complete(meshes[i]); }
        gFrameIntervalSeconds.seconds = length;
        worker.notifyLoadedMeshes();
        assert(worker.mStream.size() == (length < 1. ? 200 - 43 : 200 - 174));
        while (worker.mStream.size()) worker.notifyLoadedMeshes();
    }
    gFrameIntervalSeconds.seconds = 0.025; // half a frame, half a share: two pieces of 3.7 MB
    for (int i = 0; i < 10; ++i) { assert(repo.add(crowd[i])); worker.complete(meshes[i]); }
    worker.notifyLoadedMeshes();
    assert(worker.mStream.size() == 8);
    // three of the eight left the region: their pieces go without taking up a share, the next two come in as before
    for (int i = 0, left = 0; left < 3; ++i) if (repo.isAskedFor(crowd[i])) { repo.remove(crowd[i]); ++left; }
    worker.notifyLoadedMeshes();
    assert(worker.mStream.size() == 3);
    while (worker.mStream.size()) worker.notifyLoadedMeshes();
    gFrameIntervalSeconds.seconds = 0.05;

    // near pieces keep coming: the far one still gets its turn
    crowd[5].urgency = 0.05f; // 50 m away
    const int before = crowd[5].loaded;
    assert(repo.add(crowd[5]));
    worker.complete(meshes[5]);
    int frames = 0;
    for (; crowd[5].loaded == before; ++frames)
    {
        assert(frames < 1000);
        for (int i = 8; i < 18; ++i)
        {
            crowd[i].urgency = 2.f;
            if (!repo.isAskedFor(crowd[i])) { assert(repo.add(crowd[i])); worker.complete(meshes[i]); }
        }
        LLTimer::now += 0.05;
        worker.notifyLoadedMeshes();
    }
    assert(frames > 100); // it did have to wait behind the near ones
    while (worker.mStream.size()) worker.notifyLoadedMeshes();
    LLTimer::now = 0;
}

// Whatever fits into one frame's share is handed over in one go.
static void intake()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    std::vector<LLVolume> meshes(1000);
    LLVolume other{{9}};
    std::vector<LLVOVolume> crowd(10000);
    for (unsigned i = 0; i < meshes.size(); ++i) meshes[i].params.id = 1000 + i;
    for (unsigned i = 0; i < crowd.size(); ++i)
    {
        crowd[i].volume = &meshes[i % meshes.size()];
        assert(repo.add(crowd[i]) && !repo.add(crowd[i]));
    }
    crowd[1].dead = true; // still registered
    crowd[2].change(other);
    for (auto& mesh : meshes) worker.complete(mesh);
    worker.complete(meshes[0]); // a duplicate does not copy the faces again
    LLModel::Decomposition data;
    worker.mDecompositionQ.push_back(&data);
    worker.mPhysicsQ.push_back(&data);
    worker.notifyLoadedMeshes();
    for (unsigned i = 0; i < crowd.size(); ++i) assert(crowd[i].loaded == (i == 1 || i == 2 ? 0 : 1));
    assert(LLPrimitive::getVolumeManager()->refVolume(meshes[0].params, 3)->copies == 1);
    assert(repo.mLoadingMeshes[3].empty() && worker.mLoadedQ.empty() && repo.decomp == 1 && repo.physics == 1);

    worker.mFailedAskQ.push_back({1, false, 1.});
    worker.mFailedAskQ.push_back({1, true, 1.});
    repo.mLoadingDecompositions.insert(1);
    repo.mLoadingPhysicsShapes.insert(1);
    worker.notifyLoadedMeshes();
    assert(repo.mLoadingDecompositions.size() == 1 && repo.mLoadingPhysicsShapes.size() == 1);
    LLTimer::now = 2.;
    worker.notifyLoadedMeshes();
    assert(repo.mLoadingDecompositions.empty() && repo.mLoadingPhysicsShapes.empty() && worker.mFailedAskQ.empty());
}

// An object that is told of its mesh may ask at once: for others, and for the same one.
static void askAgain()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume mesh{{20}};
    std::vector<LLVolume> more(5000);
    std::vector<LLVOVolume> askers(5000), crowd(50);
    for (unsigned i = 0; i < more.size(); ++i)
    {
        more[i].params.id = 20000 + i;
        askers[i].volume = &more[i];
    }
    unsigned next = 0;
    for (auto& obj : crowd)
    {
        obj.volume = &mesh;
        obj.changed = [&repo, &askers, &next, &obj]()
        {
            for (int i = 0; i < 100; ++i) assert(repo.add(askers[next++])); // the lists grow and move
            repo.add(obj);
        };
        assert(repo.add(obj));
    }
    const auto first = repo.demand(20);
    worker.complete(mesh);
    worker.notifyLoadedMeshes();
    for (auto& obj : crowd) assert(obj.loaded == 1 && repo.isAskedFor(obj));
    assert(next == askers.size() && repo.demand(20) > first && repo.mLoadingMeshes[3].at(20).mVolumes.size() == crowd.size());

    // the same when a request fails, and a failure of the finished request does not touch the new one
    mesh.loaded = false;
    next = 0;
    repo.mLoadingMeshes[3].clear();
    for (auto& obj : crowd) assert(repo.add(obj));
    worker.fail(mesh);
    worker.mUnavailableQ.push_back(worker.mUnavailableQ.back());
    worker.notifyLoadedMeshes();
    for (auto& obj : crowd) assert(obj.missing == 1 && repo.isAskedFor(obj));
    repo.mLoadingMeshes[3].clear();
}

static void lodAndSkin()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume low{{41}, 0};
    low.loaded = true;
    LLVOVolume object(&low);
    LLMeshSkinInfo skin{41};
    assert(repo.add(object, -1));
    worker.mSkinInfoQ.push_back(&skin);
    worker.notifyLoadedMeshes();
    assert(object.skins == 1 && object.skin == &skin);
    repo.mSkinMap.erase(41); // aged out
    assert(repo.add(object, -1));
    worker.failSkin(41);
    worker.notifyLoadedMeshes();
    assert(object.skin == &skin && !object.missing); // a failure does not take a skin away

    LLVolume broken{{42}};
    LLVOVolume missing(&broken);
    assert(repo.add(missing) && repo.add(missing, -1));
    worker.failSkin(42);
    worker.fail(broken);
    worker.notifyLoadedMeshes();
    assert(missing.missing == 2 && !missing.loaded && !repo.isAskedFor(missing));

    // both answers are there: the success counts
    LLVolume valid{{44}};
    LLVOVolume duplicate(&valid);
    assert(repo.add(duplicate));
    worker.fail(valid);
    worker.complete(valid);
    worker.notifyLoadedMeshes();
    assert(duplicate.loaded == 1 && !duplicate.missing);
}

// A failure ends the request it belongs to, never a later one for the same mesh.
static void failureGenerations()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    auto* asset = LLPrimitive::getVolumeManager()->refVolume({61}, 3);
    LLVOVolume old(asset), next(asset);
    assert(repo.add(old) && repo.add(old, -1));
    LLMeshRepoThread::LODRequest lod(asset->params, 3, repo.demand(61));
    LLMeshRepoThread::UUIDBasedRequest skin(61, repo.demand(61, -1));
    repo.remove(old);
    repo.remove(old, -1);
    assert(!repo.demand(61) && !repo.demand(61, -1));
    assert(repo.add(next) && repo.add(next, -1) && repo.demand(61) > lod.mDemand && repo.demand(61, -1) > skin.mDemand);
    // through the constructors that carry a request on to its retries
    worker.mUnavailableQ.emplace_back(asset->params, 3, lod);
    worker.mSkinUnavailableQ.emplace_back(61, skin);
    worker.mSkinUnavailableQ.emplace_back(61, 0); // an unowned failure has no authority
    worker.notifyLoadedMeshes();
    assert(!old.missing && !next.missing && !asset->missing && repo.isAskedFor(next));

    // one that leaves does not end the request for another that shares it
    LLVOVolume peer(asset);
    assert(repo.add(peer) && repo.add(peer, -1));
    worker.fail(*asset);
    worker.failSkin(61);
    repo.remove(next);
    repo.remove(next, -1);
    worker.notifyLoadedMeshes();
    assert(peer.missing == 2 && !next.missing && asset->missing);

    // a late success of the old request serves the new one
    LLVolume late{{62}};
    LLVOVolume first(&late), second(&late);
    assert(repo.add(first));
    worker.complete(late);
    repo.remove(first);
    assert(repo.add(second));
    worker.notifyLoadedMeshes();
    assert(!first.loaded && second.loaded == 1 && !repo.isAskedFor(second));

    // the header can start a skin request before anything waits for it
    LLVolume prefetched{{63}};
    LLVOVolume joined(&prefetched);
    const auto demand = repo.mLoadingSkins[63].mDemand = ++repo.mLastDemand;
    worker.failSkin(63);
    assert(repo.add(joined, -1) && repo.demand(63, -1) == demand);
    worker.notifyLoadedMeshes();
    assert(joined.missing == 1 && !repo.mLoadingSkins.count(63));
}

// What the wearer's gate asks while a mesh waits: from the request to its answer, whichever.
static void asked()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    auto* mesh = LLPrimitive::getVolumeManager()->refVolume({71}, 3);
    LLMeshSkinInfo skin{71};
    LLVOVolume first(mesh), second(mesh);
    assert(!repo.isAskedFor(first));
    assert(repo.add(first) && repo.isAskedFor(first) && !repo.isAskedFor(second));
    worker.fail(*mesh); // given up at the end of its retries
    assert(repo.isAskedFor(first));
    worker.notifyLoadedMeshes();
    assert(!repo.isAskedFor(first));
    assert(repo.add(second, -1) && repo.isAskedFor(second));
    worker.mSkinInfoQ.push_back(&skin);
    worker.notifyLoadedMeshes();
    assert(second.skins == 1 && !repo.isAskedFor(second));

    // The skin comes after its worn mesh was given up: the mesh is asked for again.
    LLVolume lost{{72}}, there{{72}};
    lost.missing = there.loaded = true;
    LLMeshSkinInfo late{72};
    LLVOVolume bare(&lost), dressed(&there), inworld(&lost);
    inworld.worn = false;
    assert(repo.add(bare, -1) && repo.add(dressed, -1) && repo.add(inworld, -1));
    worker.mSkinInfoQ.push_back(&late);
    worker.notifyLoadedMeshes();
    assert(bare.skins == 1 && dressed.skins == 1 && inworld.skins == 1);
    assert(bare.retried == 1 && !dressed.retried && !inworld.retried);

    // The wanted level fails for good while a lower one is shown: the wearer is not held for it.
    Wearer wearer;
    auto* low = LLPrimitive::getVolumeManager()->refVolume({73}, 0);
    auto* high = LLPrimitive::getVolumeManager()->refVolume({73}, 3);
    low->loaded = true;
    LLVOVolume body(low);
    body.skin = &skin;
    assert(repo.add(body) && wearer.inspect(body).waiting == 1);
    worker.fail(*high);
    worker.notifyLoadedMeshes();
    assert(high->missing && !wearer.inspect(body).waiting);
    assert(repo.add(body) && wearer.inspect(body).waiting == 1); // asked for again: held again
    worker.fail(*high);
    worker.notifyLoadedMeshes();
    assert(!wearer.inspect(body).waiting);
    body.skin = nullptr;
    assert(wearer.inspect(body).waiting == 1); // still held for its skin
    // while the skin is on its way the wearer's level is the wanted one, not the level of the piece's own size
    body.requested = 1;
    body.skinPending = 3;
    assert(wearer.inspect(body).waiting == 1 && body.requested == 3);
    body.skin = &skin;
    body.volume = high;
    assert(wearer.inspect(body).failed == 1 && !wearer.inspect(body).waiting); // nothing at all to show
    high->loaded = true;
    high->missing = false;
    assert(!wearer.inspect(body).waiting && !wearer.inspect(body).failed);
    assert(!meshLock);
}

// An object can become another mesh, or go, while it waits.
static void leaving()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume before{{81}}, after{{82}};
    const int alive = LLVOVolume::alive;
    LLPointer<LLVOVolume> object(new LLVOVolume(&before));
    object->heap = true;
    assert(repo.add(*object) && repo.add(*object, 0) && repo.add(*object, -1));
    object->change(after);
    assert(!repo.demand(81) && !repo.demand(81, 0) && !repo.demand(81, -1) && !repo.isAskedFor(*object));
    assert(repo.add(*object) && repo.add(*object, -1));
    object->change(after); // the same mesh: it stays on the lists
    assert(repo.isAskedFor(*object) && repo.demand(82) && repo.demand(82, -1));
    LLVolume sculpt{{82, LL_SCULPT_TYPE_SPHERE}}, none{{0}};
    object->change(sculpt); // the same id, no longer a mesh
    assert(!repo.demand(82) && !repo.demand(82, -1));

    object->change(none); // the shape shown for a mesh that does not exist
    assert(!repo.add(*object) && !repo.demand(0));
    object->change(after);
    assert(repo.add(*object) && repo.add(*object, -1));
    object = nullptr;
    assert(LLVOVolume::alive == alive && !repo.demand(82) && !repo.demand(82, -1));

    // the first to be told lets both go: they last until everyone is told
    LLPointer<LLVOVolume> one(new LLVOVolume(&before)), two(new LLVOVolume(&before));
    int told = 0;
    for (auto* obj : {one.get(), two.get()})
    {
        obj->heap = true;
        obj->changed = [&]() { one = nullptr; two = nullptr; ++told; assert(LLVOVolume::alive == alive + 2); };
        assert(repo.add(*obj));
    }
    worker.complete(before);
    worker.notifyLoadedMeshes();
    assert(told == 2 && LLVOVolume::alive == alive);
}

// The most urgent of the whole queue go first, wherever they stand in it.
static void dispatch()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    repo.mPendingRequests.clear();
    repo.sLODPending = 0;
    std::vector<LLVolume> meshes(10000);
    std::vector<LLVOVolume> crowd(10000);
    for (unsigned i = 0; i < crowd.size(); ++i)
    {
        meshes[i].params.id = 100000 + i;
        crowd[i].volume = &meshes[i];
        crowd[i].urgency = static_cast<F32>(i % 100);
        assert(repo.add(crowd[i]));
    }
    crowd[9999].urgency = 1000;
    crowd[9998].urgency = 999;
    repo.remove(crowd[9998]); // nothing waits for it any more: not asked for, and no place taken
    assert(repo.add(crowd[5000], -1));
    crowd[5000].urgency = 998; // its mesh and its skin
    repo.dispatch(90, 90);
    assert(worker.asked.empty());
    repo.dispatch(90, 100);
    assert(worker.asked.size() == 10 && worker.asked[0].first == 3 && worker.asked[0].second == repo.demand(109999));
    assert(worker.asked[1].first != worker.asked[2].first);
    for (int i : {1, 2}) assert(worker.asked[i].second == repo.demand(105000, worker.asked[i].first));
    assert(repo.mPendingRequests.size() == 9990 && repo.sLODPending == 9990);
    LLVOVolume close(&meshes[7]); // someone near joins a waiting request
    close.urgency = 2000;
    assert(repo.add(close));
    repo.dispatch(0, 1);
    assert(worker.asked.back().second == repo.demand(100007));
    repo.dispatch(0, 100000);
    assert(repo.mPendingRequests.empty() && !repo.sLODPending && worker.asked.size() == 10000);
    repo.mThread = nullptr;
}

// Exercise the real admission and delivery code. Only transport and decode are stubbed.
static void skinJobs()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    repo.mPendingRequests.clear();
    auto next = RequestStats::Clock::time_point::max();
    auto take = [&]()
    {
        assert(worker.mSkinRequests.size() == 1);
        auto req = worker.mSkinRequests.front();
        worker.mSkinRequests.pop_front();
        assert(req.mDemand);
        return req;
    };
    U8 bytes[] = {0, 42};
    assert(!contains_skin(nullptr, 1, 0, 1) && !contains_skin(bytes, 0, 0, 0));
    assert(!contains_skin(bytes, 1, 0, 2) && !contains_skin(bytes, 2, -1, 1));
    assert(!contains_skin(bytes, 2, 0x7fffffffull, 0x7fffffffull));
    assert(contains_skin(bytes, 2, 0, 1) && contains_skin(bytes, 2, 0, 2));
    LLMeshSkinInfo binding{800};
    assert(has_skin_bindings(binding));
    binding.mInvBindMatrix.clear();
    assert(!has_skin_bindings(binding));
    binding.mJointNames.clear();
    assert(!has_skin_bindings(binding));
    LLVolume one{{801}}, two{{802}}, three{{803}}, four{{804}}, five{{805}};
    std::vector<LLVOVolume> crowd(80);
    for (auto& obj : crowd)
    {
        obj.volume = &one;
        assert(repo.add(obj, -1));
    }
    repo.dispatch(0, 1);
    auto shared = take();
    worker.header = false;
    assert(worker.serviceSkin(shared, next) && !shared.getRetries() && !worker.fetches);
    assert(next == shared.mHeaderDeadline && next != RequestStats::Clock::time_point::max());
    worker.pending = true;
    assert(worker.serviceSkin(shared, next) && !shared.getRetries() && !worker.fetches);
    worker.header = true;
    worker.pending = false;
    worker.skinFromHeader(801, bytes, 1, 1, 1); // too short, keep the parked request
    assert(worker.mSkinRequests.empty() && !worker.decodes);
    assert(!worker.serviceSkin(shared, next) && worker.fetches == 1);
    assert(!worker.serviceSkin(shared, next) && worker.fetches == 1);
    repo.remove(crowd.front(), -1);
    LLMeshSkinInfo ready{801};
    worker.mSkinInfoQ.push_back(&ready);
    worker.failSkin(801);
    worker.notifyLoadedMeshes();
    assert(repo.mSkinInFlight.empty() && !repo.demand(801, -1));
    for (const auto& obj : crowd) assert(!obj.missing && obj.skins == (&obj != &crowd.front()));

    // The complete skin exactly fills the header. Delivery may lag a worker pass.
    LLVOVolume before(&two);
    assert(repo.add(before, -1));
    repo.dispatch(0, 1);
    auto fromHeader = take();
    worker.skinFromHeader(802, bytes, 2, 1, 1);
    assert(worker.decodes == 1 && worker.mSkinRequests.empty());
    assert(!worker.serviceSkin(fromHeader, next) && worker.fetches == 1);
    worker.notifyLoadedMeshes();
    assert(before.skins == 1 && !before.missing && repo.mSkinInFlight.empty());
    assert(!worker.serviceSkin(fromHeader, next) && worker.fetches == 1);

    // Header first, malformed inline skin. A subscriber joins the one fallback.
    worker.skinFromHeader(803, bytes, 2, 0, 1);
    auto first = take();
    LLVOVolume old(&three), replacement(&three);
    assert(worker.decodes == 2 && repo.add(old, -1) && repo.demand(803, -1) == first.mDemand);
    assert(!worker.serviceSkin(first, next) && worker.fetches == 2);
    repo.remove(old, -1);
    assert(repo.add(replacement, -1));
    repo.dispatch(0, 1);
    auto fresh = take();
    assert(fresh.mDemand != first.mDemand && worker.serviceSkin(fresh, next) && worker.fetches == 2);
    assert(worker.mWake.wait(RequestStats::Clock::time_point::max())); // last subscriber left
    worker.retrySkin(803, first); // canceled during transport
    assert(worker.mWake.wait(RequestStats::Clock::time_point::max())); // the parked replacement can proceed
    assert(worker.mSkinRequests.empty() && repo.mSkinInFlight.empty());
    assert(!worker.serviceSkin(fresh, next) && worker.fetches == 3);
    worker.mSkinUnavailableQ.push_back(first); // a late failure cannot free the replacement
    worker.notifyLoadedMeshes();
    assert(!replacement.missing && repo.mSkinInFlight.at(803) == fresh.mDemand);
    fresh.updateTime();
    worker.retrySkin(803, fresh);
    auto retry = take();
    assert(retry.getRetries() == 1 && worker.serviceSkin(retry, next));
    assert(next != RequestStats::Clock::time_point::max() && worker.fetches == 3);
    repo.remove(replacement, -1);
    assert(!worker.serviceSkin(retry, next) && repo.mSkinInFlight.empty());

    LLVOVolume canceled(&four), live(&four);
    assert(repo.add(canceled, -1));
    repo.dispatch(0, 1);
    auto canceledReq = take();
    assert(!worker.serviceSkin(canceledReq, next) && worker.fetches == 4);
    repo.remove(canceled, -1);
    assert(repo.add(live, -1));
    repo.dispatch(0, 1);
    auto joined = take();
    assert(worker.serviceSkin(joined, next));
    LLMeshSkinInfo late{804};
    worker.mSkinInfoQ.push_back(&late);
    worker.notifyLoadedMeshes();
    assert(!canceled.skins && live.skins == 1 && !worker.serviceSkin(joined, next) && worker.fetches == 4);

    LLVOVolume unavailable(&five);
    assert(repo.add(unavailable, -1));
    repo.dispatch(0, 1);
    auto terminal = take();
    worker.header = false;
    worker.givenUp = true;
    assert(!worker.serviceSkin(terminal, next));
    worker.notifyLoadedMeshes();
    assert(unavailable.missing == 1 && repo.mSkinInFlight.empty() && worker.fetches == 4);

    // A late physics header overlaps a canceled visual header failure.
    // Speculation must not create a request without a dispatch path.
    LLVolume six{{806}};
    LLVOVolume gone(&six), newcomer(&six);
    assert(repo.add(gone, -1));
    repo.dispatch(0, 1);
    auto failed = take();
    assert(!worker.serviceSkin(failed, next));
    repo.remove(gone, -1);
    worker.skinFromHeader(806, bytes, 2, 1, 1);
    worker.notifyLoadedMeshes();
    assert(!repo.mLoadingSkins.count(806) && !repo.mSkinInFlight.count(806) && !gone.missing);
    assert(repo.add(newcomer, -1));
    repo.dispatch(0, 1);
    auto freshAfterFailure = take();
    worker.header = true;
    worker.givenUp = false;
    assert(!worker.serviceSkin(freshAfterFailure, next) && worker.fetches == 5);
    worker.failSkin(806);
    worker.notifyLoadedMeshes();
    assert(newcomer.missing == 1 && repo.mSkinInFlight.empty());

    LLVolume seven{{807}};
    LLVOVolume noGeometry(&seven);
    assert(repo.add(noGeometry, -1));
    repo.dispatch(0, 1);
    auto orphan = take();
    worker.header = false;
    assert(worker.serviceSkin(orphan, next) && !orphan.getRetries());
    orphan.mHeaderDeadline = RequestStats::Clock::now();
    assert(!worker.serviceSkin(orphan, next) && worker.failures == 1 && worker.fetches == 5);
    worker.notifyLoadedMeshes();
    assert(noGeometry.missing == 1 && repo.mSkinInFlight.empty());
    repo.mThread = nullptr;
}

// The enclosing process timeout catches any lost signal, including stop before wait.
static void workerWake()
{
    using Clock = RequestStats::Clock;
    const auto forever = Clock::time_point::max();
    MeshRepoWake wake;
    wake.signal();
    assert(wake.wait(forever));
    // No further frame signal. A pending GET must still get its next update.
    assert(wake.wait(forever, true));
    auto next = forever;
    RequestStats later, sooner;
    later.delayFor(60.f);
    sooner.delayFor(0.01f);
    assert(later.isDelayed(next));
    auto last = next;
    if (sooner.isDelayed(next))
    {
        assert(next < last && wake.wait(next));
        assert(Clock::now() >= next && !sooner.isDelayed(next));
    }
    wake.stop();
    assert(!wake.wait(forever));
    for (int i = 0; i != 200; ++i)
    {
        MeshRepoWake ending;
        std::thread consumer([&] { while (ending.wait(forever)) {} });
        ending.signal();
        ending.stop();
        consumer.join();
        assert(ending.stopped());
    }
}

int main()
{
    stream();
    intake();
    askAgain();
    lodAndSkin();
    failureGenerations();
    asked();
    leaving();
    dispatch();
    skinJobs();
    workerWake();
    std::puts("PASS skin ownership, cancellation, retry, delivery, wake and shutdown");
    std::puts("PASS mesh delivery: a share per frame, the nearest first, asking again while told, failures of old requests, skin, the wearer's gate, leaving, order of dispatch");
}
