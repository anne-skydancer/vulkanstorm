// SPDX-License-Identifier: GPL-3.0-or-later
// The generated includes come from llmeshrepository.{h,cpp} and llvoavatar.cpp.
#include "llfirstmesh.h"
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
#define LL_WARNS(tag) Sink{}
#define LL_ENDL 0
struct Sink { template<class T> Sink& operator<<(T) { return *this; } };
using LLUUID = int;
using S32 = int;
using U32 = unsigned;
using F32 = float;
using F64 = double;
using U64 = std::uint64_t;
struct LLTimer
{
    inline static double now = 0;
    double start = now;
    double getElapsedTimeF32() const { return now - start; }
    static double getTotalSeconds() { return now; }
};
using LLFrameTimer = LLTimer;
#include "requests.inc"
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
    LLVolume* volume = nullptr;
    int requested = 3, loaded = 0, skins = 0, missing = 0, retried = 0;
    int skinPending = -1;
    bool worn = true;
    bool dead = false;
    LLMeshSkinInfo* skin = nullptr;
    std::function<void()> changed;
    explicit LLVOVolume(LLVolume* data = nullptr) : volume(data) {}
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
struct PendingRequestBase
{
    void trackData(void*) {}
    void untrackData() {}
    void setScoreDirty() {}
};
#include "waiting.inc"
struct LLMeshRepository
{
    using mesh_load_map = std::unordered_map<LLUUID, MeshLoadData>;
    using skin_load_map = mesh_load_map;
    mesh_load_map mLoadingMeshes[4], mLoadingSkins;
    std::map<int, LLPointer<LLMeshSkinInfo>> mSkinMap;
    std::set<int> mLoadingPhysicsShapes, mLoadingDecompositions;
    bool* mMeshMutex = &meshLock;
    unsigned sCacheBytesSkins = 0, decomp = 0, physics = 0;
    MeshDemand mLastDemand = 0;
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
    // as loadMesh() and getSkinInfo() do
    bool add(LLVOVolume& object, int lod = 3)
    {
        auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        const auto entry = loads.find(object.getMeshID());
        if (entry == loads.end())
        {
            auto request = std::make_shared<PendingRequestBase>();
            loads[object.getMeshID()].initData(&object, request, ++mLastDemand);
            return true;
        }
        if (entry->second.mVolumes.count(&object)) return false;
        entry->second.addVolume(&object);
        return true;
    }
    // as unregisterMesh() and unregisterSkinInfo() do
    void remove(LLVOVolume& object, int lod = 3)
    {
        auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        const auto entry = loads.find(object.getMeshID());
        if (entry == loads.end()) return;
        entry->second.mVolumes.erase(&object);
        if (entry->second.mVolumes.empty()) loads.erase(entry);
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
    struct FailedAsk { int mId; bool mPhysics; double mAskAgainAt; };
    bool mMutex = true;
    bool* mLoadedMutex = &resultLock;
    std::deque<LoadedMesh> mLoadedQ;
    std::deque<LODRequest> mUnavailableQ;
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

// Everything that has arrived is handed over at once, however much it is.
static void intake()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    std::vector<LLVolume> meshes(1000);
    std::vector<LLVOVolume> crowd(10000);
    for (unsigned i = 0; i < meshes.size(); ++i) meshes[i].params.id = 1000 + i;
    for (unsigned i = 0; i < crowd.size(); ++i)
    {
        crowd[i].volume = &meshes[i % meshes.size()];
        assert(repo.add(crowd[i]) && !repo.add(crowd[i]));
    }
    crowd[1].dead = true; // still registered
    LLVolume other{{9}};
    crowd[2].volume = &other;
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
    worker.mSkinUnavailableQ.emplace_back(61, 0); // the skin the header asked for on the side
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

int main()
{
    intake();
    askAgain();
    lodAndSkin();
    failureGenerations();
    asked();
    std::puts("PASS mesh delivery: all at once, asking again while told, failures of old requests, skin, the wearer's gate");
}
