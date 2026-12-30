// SPDX-License-Identifier: GPL-3.0-or-later
// The generated includes come from llmeshrepository.{h,cpp}, llvovolume.cpp and llvoavatar.cpp.
#include "llfirstmesh.h"
#include "llmeshstream.h"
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
struct LLTimer
{
    inline static double now = 0;
    double start = now;
    double getElapsedTimeF32() const { return now - start; }
    void reset() { start = now; }
    static double getTotalSeconds() { return now; }
};
using LLFrameTimer = LLTimer;
struct { double seconds = 0.05; double value() const { return seconds; } } gFrameIntervalSeconds;
// every look is a new frame, unless a test holds it
struct { U32 count = 1; bool held = false; operator U32() { return held ? count : ++count; } } gFrameCount;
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
    static int getVolumeDetailFromScale(F32 detail) { return static_cast<int>(detail); }
    static F32 getVolumeScaleFromDetail(int detail) { return static_cast<F32>(detail); }
};
struct LLVolume
{
    struct Face { int mNumVertices, mNumIndices; };
    LLVolumeParams params;
    int detail = 3, copies = 0, vertices = 3;
    bool loaded = false, missing = false;
    const LLVolumeParams& getParams() const { return params; }
    F32 getDetail() const { return static_cast<F32>(detail); }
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
struct LLMeshSkinInfo { int mMeshID; unsigned sizeBytes() const { return 64; } };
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
    using skin_map = std::map<int, LLPointer<LLMeshSkinInfo>>;
    skin_map mSkinMap;
    enum class PhysicsAsk { Pending, Terminal };
    std::map<int, PhysicsAsk> mLoadingPhysicsShapes, mLoadingDecompositions;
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
    void loadMeshSkinInfo(const LLUUID&, MeshDemand demand) { asked.emplace_back(-1, demand); }
    struct FailedAsk { int mId; bool mPhysics; double mAskAgainAt; bool mTerminal = false; };
    bool mMutex = true;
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
        crowd[i].urgency = static_cast<F32>(1 + (i * 7) % PEOPLE); // the pieces of all people mixed
        assert(repo.add(crowd[i]));
    }
    for (auto& mesh : meshes) worker.complete(mesh);
    LLMeshRepoThread::LODRequest late(meshes[0].params, 3, repo.demand(200000)); // the least urgent also failed once
    worker.mUnavailableQ.push_back(late);
    for (int frame = 1; frame <= PEOPLE / 2; ++frame)
    {
        gFrameCount.held = true;
        ++gFrameCount.count;
        worker.notifyLoadedMeshes();
        worker.notifyLoadedMeshes(); // the shadow passes of the same frame take nothing
        gFrameCount.held = false;
        const auto cutoff = static_cast<F32>(PEOPLE - 2 * frame);
        for (auto& obj : crowd) assert(obj.loaded == static_cast<int>(obj.urgency > cutoff) && !obj.missing);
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
    repo.mLoadingDecompositions.emplace(1, LLMeshRepository::PhysicsAsk::Pending);
    repo.mLoadingPhysicsShapes.emplace(1, LLMeshRepository::PhysicsAsk::Pending);
    worker.notifyLoadedMeshes();
    assert(repo.mLoadingDecompositions.size() == 1 && repo.mLoadingPhysicsShapes.size() == 1);
    LLTimer::now = 2.;
    worker.notifyLoadedMeshes();
    assert(repo.mLoadingDecompositions.empty() && repo.mLoadingPhysicsShapes.empty() && worker.mFailedAskQ.empty());

    const auto pending = LLMeshRepository::PhysicsAsk::Pending;
    const auto terminal = LLMeshRepository::PhysicsAsk::Terminal;
    repo.mLoadingDecompositions.emplace(2, pending);
    repo.mLoadingPhysicsShapes.emplace(2, pending);
    worker.mFailedAskQ.push_back({2, false, 100., true});
    worker.notifyLoadedMeshes();
    assert(repo.mLoadingDecompositions.at(2) == terminal);
    assert(repo.mLoadingPhysicsShapes.at(2) == pending);
    assert(!repo.mLoadingDecompositions.try_emplace(2, pending).second);
    worker.mFailedAskQ.push_back({2, false, 0.}); // a late retry notification cannot re-enable a terminal ask
    worker.notifyLoadedMeshes();
    assert(repo.mLoadingDecompositions.at(2) == terminal);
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
        meshes[i].params.id = 100000 + static_cast<int>(i);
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
    std::puts("PASS mesh delivery: a share per frame, the nearest first, asking again while told, failures of old requests, skin, the wearer's gate, leaving, order of dispatch");
}
