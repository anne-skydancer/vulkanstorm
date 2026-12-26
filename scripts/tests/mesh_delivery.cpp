// SPDX-License-Identifier: GPL-3.0-or-later
// The generated includes come from llmeshrepository.{h,cpp} and llvoavatar.cpp.
#include "llfirstmesh.h"
#include "llmeshdelivery.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#define LL_PROFILE_ZONE_SCOPED
#define LL_PROFILE_ZONE_NAMED(name)
#define LL_WARNS(tag) Sink{}
#define LL_ENDL 0
struct Sink { template<class T> Sink& operator<<(T) { return *this; } };
using LLUUID = int;
using S32 = int;
using U32 = unsigned;
using F32 = float;
using F64 = double;
using llmeshdelivery::Budget;
struct LLTimer
{
    inline static double now = 0;
    double start = now;
    double getElapsedTimeF32() const { return now - start; }
    static double getTotalSeconds() { return now; }
};
using LLFrameTimer = LLTimer;
#include "requests.inc"
struct LLMutexTrylock
{
    bool* busy;
    bool acquired;
    explicit LLMutexTrylock(bool* flag) : busy(flag), acquired(!*flag) { *busy = true; }
    bool isLocked() const { return acquired; }
    ~LLMutexTrylock() { if (acquired) *busy = false; }
};
struct LLMutexLock
{
    bool* busy;
    explicit LLMutexLock(bool* flag) : busy(flag) { assert(!*busy); *busy = true; }
    ~LLMutexLock() { *busy = false; }
};
template<class T> struct LLPointer
{
    T* value;
    LLPointer(T* ptr = nullptr) : value(ptr) {}
    operator T*() const { return value; }
    T* get() const { return value; }
    T* operator->() const { return value; }
};
template<class T> struct LLHandle
{
    std::shared_ptr<T*> target;
    T* get() const { return target ? *target : nullptr; }
    bool operator<(const LLHandle& other) const { return target < other.target; }
};
struct LLVolumeParams
{
    LLUUID id = 0;
    LLUUID getSculptID() const { return id; }
    bool isMeshSculpt() const { return id > 0; }
    bool operator==(const LLVolumeParams& rhs) const { return id == rhs.id; }
};
struct LLVolumeLODGroup
{
    static constexpr int NUM_LODS = 4;
    static int getVolumeDetailFromScale(int detail) { return detail; }
    static int getVolumeScaleFromDetail(int detail) { return detail; }
};
struct LLVolume
{
    struct Face { int mNumVertices, mNumIndices; };
    LLVolumeParams params;
    int detail = 3, copies = 0;
    bool loaded = false, missing = false;
    const LLVolumeParams& getParams() const { return params; }
    int getDetail() const { return detail; }
    int getNumVolumeFaces() const { return 1; }
    Face getVolumeFace(int) const { return {3, 3}; }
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
struct LLMeshSkinInfo { int mMeshID; unsigned sizeBytes() const { return 64; } };
struct LLModel { struct Decomposition { unsigned sizeBytes() const { return 32; } }; };
static bool meshLock = false, resultLock = false;
struct LLVOVolume
{
    LLHandle<LLVOVolume> handle{std::make_shared<LLVOVolume*>(this)};
    LLVolume* volume = nullptr;
    int requested = 3, loaded = 0, skins = 0, missing = 0, retried = 0;
    bool worn = true;
    bool dead = false;
    LLMeshSkinInfo* skin = nullptr;
    std::function<void()> changed;
    explicit LLVOVolume(LLVolume* data = nullptr) : volume(data) {}
    ~LLVOVolume() { *handle.target = nullptr; }
    bool isDead() const { return dead; }
    LLVolume* getVolume() const { return volume; }
    int getMeshID() const { return volume->params.id; }
    int getLOD() const { return requested; }
    bool isAttachment() const { return worn; }
    bool isAnimatedObject() const { return false; }
    bool isSkinInfoUnavaliable() const { return false; }
    template<class Avatar> int firstWornLOD(Avatar&) const { return requested; }
    void forceLOD(int lod) { requested = lod; }
    LLMeshSkinInfo* getSkinInfo() const { return skin; }
    LLHandle<LLVOVolume> meshHandle() const { return handle; }
    void notifyMeshLoaded()
    {
        assert(!meshLock && !resultLock);
        ++loaded;
        if (changed) changed();
    }
    void notifySkinInfoLoaded(LLMeshSkinInfo* info) { ++skins; skin = info; }
    void notifySkinInfoUnavailable() { ++missing; }
    void setVolume(const LLVolumeParams&, int) { ++missing; }
};
struct MeshLoadData
{
    llmeshdelivery::Waiters<LLHandle<LLVOVolume>> mVolumes;
    void untrack() {}
};
struct LLMeshRepository
{
    using mesh_load_map = std::map<LLUUID, MeshLoadData>;
    using skin_load_map = mesh_load_map;
    mesh_load_map mLoadingMeshes[4], mLoadingSkins;
    std::map<int, LLPointer<LLMeshSkinInfo>> mSkinMap;
    std::set<int> mLoadingPhysicsShapes, mLoadingDecompositions;
    bool* mMeshMutex = &meshLock;
    unsigned sCacheBytesSkins = 0, decomp = 0, physics = 0;
#include "delivery.inc"
    void notifyMeshLoaded(const LLVolumeParams&, LLVolume*, int);
    void notifyMeshUnavailable(const LLVolumeParams&, int, int, llmeshdelivery::Serial);
    void notifySkinInfoReceived(LLMeshSkinInfo*);
    void notifySkinInfoUnavailable(const LLUUID&, llmeshdelivery::Serial);
    void notifyDecompositionReceived(LLModel::Decomposition*, bool shape) { shape ? ++physics : ++decomp; }
    bool awaitingMeshDelivery(const LLVOVolume&, int) const;
    bool isAskedFor(const LLVOVolume&) const;
    void retryGivenUp(LLVOVolume* object) { ++object->retried; }
    bool headerGaveUp(int) const { return false; }
    int getActualMeshLOD(const LLVolumeParams&, int requested) const { return requested; }
    void deliverMeshInstances();
    static void metricsProgress(int) {}
    bool add(LLVOVolume& object, int lod = 3)
    {
        auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        return loads[object.getMeshID()].mVolumes.add(object.meshHandle(), mNextWaiter);
    }
    llmeshdelivery::Serial demand(int id, int lod = 3) const
    {
        const auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        auto it = loads.find(id);
        return it == loads.end() ? 0 : it->second.mVolumes.demand();
    }
} gMeshRepo;
struct LLMeshRepoThread
{
#include "results.inc"
    struct FailedAsk { int mId; bool mPhysics; double mAskAgainAt; };
    bool mMutex = true;
    bool* mLoadedMutex = &resultLock;
    unsigned mNextCompletion = 0;
    llmeshdelivery::Batch mMeshBatch, mSkinBatch;
    std::atomic<std::size_t> mQueuedMeshBytes{0};
    std::deque<LoadedMesh> mLoadedQ;
    std::deque<LODRequest> mUnavailableQ;
    std::deque<LLPointer<LLMeshSkinInfo>> mSkinInfoQ;
    std::deque<UUIDBasedRequest> mSkinUnavailableQ;
    std::deque<LLModel::Decomposition*> mDecompositionQ, mPhysicsQ;
    std::deque<FailedAsk> mFailedAskQ;
    void notifyLoadedMeshes();
    void complete(LLVolume& volume, std::size_t bytes = 64)
    {
        mLoadedQ.emplace_back(&volume, volume.params, volume.detail, gMeshRepo.demand(volume.params.id, volume.detail));
        mLoadedQ.back().mBytes = bytes;
        mQueuedMeshBytes += bytes;
    }
    void fail(LLVolume& volume)
    {
        mUnavailableQ.emplace_back(volume.params, volume.detail, gMeshRepo.demand(volume.params.id, volume.detail));
    }
    void failSkin(int id) { mSkinUnavailableQ.emplace_back(id, gMeshRepo.demand(id, -1)); }
};
#include "intake.inc"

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

static void firstPresentation()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    Wearer wearer;
    auto* low = LLPrimitive::getVolumeManager()->refVolume({51}, 1);
    auto* high = LLPrimitive::getVolumeManager()->refVolume({51}, 3);
    LLMeshSkinInfo skin{51};
    std::vector<LLVOVolume> crowd(Budget::waitersPerFrame + 1);
    for (auto& obj : crowd)
    {
        obj.volume = low;
        obj.requested = 1;
        obj.skin = &skin;
        assert(repo.add(obj, 1));
    }
    worker.fail(*low);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    auto& last = crowd.back();
    assert(low->missing && !last.missing);
    assert(wearer.inspect(last).waiting == 1); // shared failure precedes this wearer's remap
    repo.deliverMeshInstances();
    assert(last.missing && wearer.inspect(last).failed == 1); // terminal failure on the target

    last.requested = 3;
    assert(repo.add(last, 3));
    worker.complete(*high);
    worker.notifyLoadedMeshes();
    assert(high->loaded && wearer.inspect(last).waiting == 1);
    last.volume = high;
    assert(wearer.inspect(last).waiting == 1); // shared faces alone cannot open the gate
    last.volume = low;
    repo.deliverMeshInstances();
    assert(last.loaded && wearer.inspect(last).waiting == 1); // rebuild has only been queued
    last.volume = high;
    const auto ready = wearer.inspect(last);
    assert(ready.meshes == 1 && !ready.waiting && !ready.failed);
}

static void intake()
{
    LLMeshRepoThread worker;
    LLVolume huge{{10}}, small{{11}};
    worker.complete(huge, Budget::bytesPerFrame + 1);
    worker.complete(small);
    resultLock = true;
    worker.notifyLoadedMeshes();
    assert(worker.mLoadedQ.size() == 2);
    resultLock = false;
    worker.notifyLoadedMeshes();
    assert(worker.mLoadedQ.size() == 1 && worker.mQueuedMeshBytes == 64);
    worker.notifyLoadedMeshes();
    assert(!worker.mQueuedMeshBytes);

    LLModel::Decomposition data;
    worker.mDecompositionQ.push_back(&data);
    worker.mPhysicsQ.push_back(&data);
    for (unsigned i = 0; i < 1000; ++i) worker.complete(small);
    worker.notifyLoadedMeshes();
    assert(gMeshRepo.decomp == 1 && gMeshRepo.physics == 1);
    assert(worker.mLoadedQ.size() == 1002 - Budget::assetsPerFrame);
    worker.mFailedAskQ.push_back({1, false, 1.});
    gMeshRepo.mLoadingDecompositions.insert(1);
    worker.notifyLoadedMeshes();
    assert(gMeshRepo.mLoadingDecompositions.count(1));
    LLTimer::now = 2.;
    worker.notifyLoadedMeshes();
    assert(gMeshRepo.mLoadingDecompositions.empty());
}

static void fanout()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume mesh{{21}}, small{{22}};
    std::vector<LLVOVolume> crowd(10000);
    for (auto& obj : crowd)
    {
        obj.volume = &mesh;
        assert(repo.add(obj));
        assert(!repo.add(obj));
    }
    worker.complete(mesh);
    worker.complete(mesh); // duplicate completion must not recopy the faces
    worker.notifyLoadedMeshes();
    assert(LLPrimitive::getVolumeManager()->refVolume(mesh.params, 3)->copies == 1);
    assert(repo.awaitingMeshDelivery(crowd.front(), 3));
    meshLock = true;
    repo.deliverMeshInstances();
    meshLock = false;
    assert(!crowd.front().loaded);
    repo.deliverMeshInstances();
    assert(!repo.awaitingMeshDelivery(crowd.front(), 3));
    assert(crowd[Budget::waitersPerFrame - 1].loaded == 1 && !crowd[Budget::waitersPerFrame].loaded);

    LLVOVolume other(&small);
    assert(repo.add(other));
    worker.complete(small);
    worker.notifyLoadedMeshes();
    crowd[512].dead = true;
    crowd[513].volume = &small; // same lifetime, new asset
    repo.mLoadingMeshes[3][21].mVolumes.erase(crowd[514].meshHandle());
    repo.deliverMeshInstances();
    assert(other.loaded == 1 && !crowd.back().loaded);
    while (!repo.mDeliveries.empty()) repo.deliverMeshInstances();
    for (unsigned i = 0; i < crowd.size(); ++i)
        assert(crowd[i].loaded == ((i >= 512 && i <= 514) ? 0 : 1));
    assert(repo.mLoadingMeshes[3].empty());
}

static void lifetime()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume asset{{31}};
    std::optional<LLVOVolume> instance;
    instance.emplace(&asset);
    assert(repo.add(*instance));
    worker.complete(asset);
    worker.notifyLoadedMeshes();
    instance.emplace(&asset); // same storage, same UUID, new lifetime
    assert(repo.add(*instance));
    repo.deliverMeshInstances();
    assert(!instance->loaded && !repo.awaitingMeshDelivery(*instance, 3));
    worker.complete(asset);
    worker.notifyLoadedMeshes();
    assert(repo.awaitingMeshDelivery(*instance, 3));
    repo.mLoadingMeshes[3].clear(); // cancellation and recreation of the asset entry itself
    assert(repo.add(*instance));
    repo.deliverMeshInstances();
    assert(!instance->loaded);
    worker.complete(asset);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(instance->loaded == 1);

    LLVOVolume first(&asset), second(&asset), late(&asset);
    assert(repo.add(first) && repo.add(second));
    first.changed = [&]()
    {
        assert(repo.add(late)); // distinct request, outside the terminal range
        LLTimer::now += 0.002; // indivisible callback overrun
    };
    worker.complete(asset);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(first.loaded && !second.loaded && !late.loaded);
    worker.complete(asset);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(second.loaded == 1 && late.loaded == 1);
}

static void lodAndSkin()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume low{{41}, 0}, high{{41}, 3}, stale{{41}, 1};
    low.loaded = high.loaded = true;
    LLVOVolume object(&low);
    LLMeshSkinInfo skin{41};
    for (int lod : {0, 1, 3, -1}) assert(repo.add(object, lod));
    worker.complete(high);
    worker.complete(stale);
    worker.mSkinInfoQ.push_back(&skin);
    worker.notifyLoadedMeshes();
    repo.mSkinMap.erase(41); // A later duplicate aged out, the ticket still holds its own answer.
    repo.deliverMeshInstances();
    assert(object.loaded == 1 && object.skins == 1 && object.skin == &skin);
    object.volume = &high;
    worker.complete(low);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(object.loaded == 1);
    assert(repo.add(object, -1));
    worker.failSkin(41);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(object.skin == &skin && !object.missing);

    LLVolume broken{{42}};
    LLVOVolume missing(&broken);
    assert(repo.add(missing) && repo.add(missing, -1));
    worker.failSkin(42);
    worker.fail(broken);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(missing.missing == 2 && !missing.loaded);

    LLVolume empty{{43}, 3}, fallback{{43}, 1};
    LLVOVolume waiting(&empty);
    assert(repo.add(waiting, 1));
    worker.complete(fallback);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(waiting.loaded == 1 && waiting.requested == 3);

    // Both results were already queued. A byte-limited yield and rotating
    // service must not allow the old failure to suppress the successful LOD.
    LLVolume valid{{44}, 3};
    LLVOVolume duplicate(&valid);
    assert(repo.add(duplicate));
    worker.mNextCompletion = 1;
    worker.complete(fallback, Budget::bytesPerFrame);
    worker.complete(valid);
    worker.fail(valid);
    worker.notifyLoadedMeshes();
    assert(worker.mUnavailableQ.size() == 1 && worker.mLoadedQ.size() == 1);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(duplicate.loaded == 1 && !duplicate.missing);
}

static void failureGenerations()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    LLVolume filler{{60}};
    auto* asset = LLPrimitive::getVolumeManager()->refVolume({61}, 3);
    LLVOVolume old(asset), replacement(asset);
    assert(repo.add(old));
    const auto oldDemand = repo.demand(61);
    assert(oldDemand);
    // The entire first frame is spent admitting unrelated successes. A
    // failure remains in its batch while a new wearer requests the same LOD.
    for (unsigned i = 0; i < Budget::assetsPerFrame; ++i) worker.complete(filler);
    worker.fail(*asset);
    worker.notifyLoadedMeshes();
    assert(worker.mUnavailableQ.size() == 1 && worker.mLoadedQ.empty());
    repo.mLoadingMeshes[3].erase(61);
    assert(repo.add(replacement) && repo.demand(61) > oldDemand);
    worker.complete(*asset);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(!old.loaded && !old.missing && !replacement.missing && replacement.loaded == 1);
    assert(asset->copies == 1 && asset->loaded && !asset->missing);

    // Failures still in flight at detach carry their original identity
    // through the production request and retry constructors.
    auto* object = LLPrimitive::getVolumeManager()->refVolume({62}, 3);
    LLVOVolume first(object), next(object);
    assert(repo.add(first) && repo.add(first, -1));
    LLMeshRepoThread::LODRequest lod(object->params, 3, repo.demand(62));
    LLMeshRepoThread::UUIDBasedRequest skin(62, repo.demand(62, -1));
    repo.mLoadingMeshes[3].erase(62);
    repo.mLoadingSkins.erase(62);
    assert(repo.add(next) && repo.add(next, -1));
    worker.mUnavailableQ.emplace_back(object->params, 3, lod);
    worker.mSkinUnavailableQ.emplace_back(62, skin);
    worker.mSkinUnavailableQ.emplace_back(62, 0); // speculative duplicate prefetch
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(!next.missing && !object->missing && repo.demand(62) && repo.demand(62, -1));
    // Removing the original waiter must not invalidate the request for
    // another object that already shared it.
    LLVOVolume peer(object);
    assert(repo.add(peer) && repo.add(peer, -1));
    worker.fail(*object);
    worker.failSkin(62);
    repo.mLoadingMeshes[3][62].mVolumes.erase(next.meshHandle());
    repo.mLoadingSkins[62].mVolumes.erase(next.meshHandle());
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(peer.missing == 2 && !next.missing && object->missing);

    // Header prefetch can start before any instance exists.
    LLVolume prefetched{{63}};
    LLVOVolume joined(&prefetched);
    const auto demand = repo.mLoadingSkins[63].mVolumes.prefetch(repo.mNextWaiter);
    worker.failSkin(63);
    assert(repo.add(joined, -1) && repo.demand(63, -1) == demand);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(joined.missing == 1 && !repo.mLoadingSkins.count(63));
}

// What the wearer's gate asks while a mesh waits: from the registration to the delivery of its answer, whichever.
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
    worker.notifyLoadedMeshes();
    assert(repo.isAskedFor(first));
    repo.deliverMeshInstances();
    assert(!repo.isAskedFor(first));
    assert(repo.add(second, -1) && repo.isAskedFor(second));
    worker.mSkinInfoQ.push_back(&skin);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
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
    while (!repo.mDeliveries.empty()) repo.deliverMeshInstances();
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
    assert(high->missing && wearer.inspect(body).waiting == 1);
    repo.deliverMeshInstances();
    assert(!wearer.inspect(body).waiting);
    assert(repo.add(body) && high->missing && wearer.inspect(body).waiting == 1); // asked for again: held again
    worker.fail(*high);
    worker.notifyLoadedMeshes();
    repo.deliverMeshInstances();
    assert(!wearer.inspect(body).waiting);
    body.skin = nullptr;
    assert(wearer.inspect(body).waiting == 1); // still held for its skin
    assert(!meshLock);
}

static void scoring()
{
    struct Request
    {
        int score;
        bool hasTrackedData() const { return score >= 0; }
        void checkScore(std::size_t& remaining) { --remaining; }
    };
    std::deque<std::shared_ptr<Request>> requests;
    for (int score : {0, -1, 1, 3, 5, 2}) requests.emplace_back(new Request{score});
    auto compare = [](const auto& a, const auto& b) { return a->score > b->score; };
    int cancelled = 0;
    auto cancel = [&cancelled](Request&) { ++cancelled; };
    assert(llmeshdelivery::prioritize(requests, 2, compare, []() { return false; }, cancel) == 2);
    assert(cancelled == 1 && requests[0]->score == 5 && requests[1]->score == 3);
    assert(llmeshdelivery::prioritize(requests, 2, compare, []() { return true; }, cancel) == 1);

    llmeshdelivery::Waiters<int> waiters;
    llmeshdelivery::Serial serial = 0, cursor = 0;
    for (int i = 1; i <= 10000; ++i) assert(waiters.add(i, serial));
    int visits = 0;
    auto visit = [&visits](int i) { assert(i == ++visits); };
    for (int pass = 0; pass < 3; ++pass)
    {
        auto left = Budget::scoresPerFrame;
        assert(waiters.visitPending(cursor, left, visit) == (pass == 2));
        if (!pass) assert(waiters.add(10001, serial));
    }
    assert(visits == 10001);
}

int main()
{
    intake();
    fanout();
    lifetime();
    lodAndSkin();
    firstPresentation();
    failureGenerations();
    asked();
    scoring();
    std::puts("mesh delivery passed, 10000 instances, first presentation, failure generations, LOD, skin and pressure");
}
