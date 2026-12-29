// SPDX-License-Identifier: GPL-3.0-or-later
// The generated includes come from llmeshrepository, llvolume, llvovolume and llvoavatar.
#include "llfirstmesh.h"
#include "llmeshstream.h"
#include "llmeshdeliverylog.h"
#include "llmeshretry.h"
#include <boost/unordered/unordered_flat_set.hpp>
#include <boost/unordered/unordered_flat_map.hpp>
#include <boost/container/small_vector.hpp>
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <vector>

#define LL_PROFILE_ZONE_SCOPED
#define LL_PROFILE_ZONE_NAMED(name)
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR
#define LL_WARNS(...) Sink{}
#define LL_INFOS(tag) Sink{}
#define LL_DEBUGS(tag) Sink{}
#define llassert_msg(what, message)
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
template<class T> T llclamp(T a, T lo, T hi) { return std::clamp(a, lo, hi); }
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
#include "sculpt.inc"
static_assert(LL_SCULPT_FLAG_MASK == 192);
struct LLVolumeParams
{
    LLUUID id = 0;
    int type = LL_SCULPT_TYPE_MESH;
    int path = 0; // the same asset can have several independent volume groups
    LLUUID getSculptID() const { return id; }
    U8 getSculptType() const { return id > 0 ? static_cast<U8>(type) : 0; }
    void setSculptID(LLUUID asset, U8 shape) { id = asset; type = shape; }
    bool isMeshSculpt() const { return (getSculptType() & LL_SCULPT_TYPE_MASK) == LL_SCULPT_TYPE_MESH; }
    bool operator==(const LLVolumeParams&) const = default;
    bool operator<(const LLVolumeParams& rhs) const
    {
        return std::tie(id, type, path) < std::tie(rhs.id, rhs.type, rhs.path);
    }
};
struct LLVolumeLODGroup
{
    static constexpr int NUM_LODS = 4;
    static int getVolumeDetailFromScale(int detail) { return detail; }
    static F32 getVolumeScaleFromDetail(int detail) { return static_cast<F32>(detail); }
};
// One scalar texture extent and a synthetic vertex/index payload suffice for
// testing the real transfer and release methods. A face cannot be copied here.
using LLVector2 = float;
struct LLVolumeFace
{
    LLVector2 mTexCoordExtents[2]{};
    std::vector<U8> geometry;
    LLVolumeFace() = default;
    LLVolumeFace(LLVolumeFace&&) = default;
    LLVolumeFace(const LLVolumeFace&) = delete;
};
struct LLVolume
{
    using face_list_t = std::vector<LLVolumeFace>;
    struct Face { int mNumVertices, mNumIndices; };
    LLVolumeParams params;
    int detail = 3, publications = 0, vertices = 3, indices = 3;
    bool mIsMeshAssetLoaded = false, missing = false, unique = true;
    face_list_t mVolumeFaces{1};
    std::shared_ptr<face_list_t> mMeshFaces{};
    std::unique_ptr<LLVector2[]> mMeshUVScale{};
    U32 mMeshUVCapacity = 0;
    int mSculptLevel = -1;
    const LLVolumeParams& getParams() const { return params; }
    int getDetail() const { return detail; }
    bool isUnique() const { return unique; }
    int getNumVolumeFaces() const { return static_cast<int>(getVolumeFaces().size()); }
    U32 getNumTriangles() const { return mIsMeshAssetLoaded ? 1u : 0u; }
    Face getVolumeFace(int) const { return {vertices, indices}; }
    void setMeshAssetLoaded(bool on) { mIsMeshAssetLoaded = on; if (on) missing = false; }
    void setMeshAssetUnavaliable(bool on) { if (!mIsMeshAssetLoaded) missing = on; }
    bool isMeshAssetUnavaliable() const { return missing; }
    bool isMeshAssetLoaded() const { return mIsMeshAssetLoaded; }
#include "faces.inc"
    void releaseMeshFaces();
    void copyVolumeFaces(const LLVolume*) = delete;
    void shareMeshFaces(LLVolume* decoded)
    {
        ++publications;
#include "share.inc"
    }
    void fill(U8 pattern, std::size_t bytes = 1024)
    {
        releaseMeshFaces();
        mVolumeFaces.resize(1);
        mVolumeFaces.front().geometry.assign(bytes, pattern);
    }
    const auto& geometry() const { return getVolumeFaces().front().geometry; }
};
#include "release.inc"
struct LLPrimitive
{
    std::map<std::pair<LLVolumeParams, int>, LLVolume> cache;
    static LLPrimitive* getVolumeManager() { static LLPrimitive manager; return &manager; }
    LLVolume* refVolume(const LLVolumeParams& params, int detail)
    {
        auto& volume = cache[{params, detail}];
        volume.params = params;
        volume.detail = detail;
        volume.unique = false;
        return &volume;
    }
    void unrefVolume(LLVolume*) {}
};
struct LLViewerStatsRecorder
{
    static LLViewerStatsRecorder& instance() { static LLViewerStatsRecorder recorder; return recorder; }
    int published = 0;
    void meshLoaded() { ++published; }
};
struct LLMeshSkinInfo
{
    int mMeshID;
    std::vector<int> mJointNames{1}, mInvBindMatrix{1};
    unsigned sizeBytes() const { return 64; }
};
struct LLModel
{
    static constexpr int NUM_LODS = 5;
    struct Decomposition { unsigned sizeBytes() const { return 32; } };
};
namespace mesh_cache { constexpr S32 skin = LLModel::NUM_LODS; }
constexpr S32 MAX_MESH_VERSION = 999;
struct LLMeshHeader
{
    bool m404 = false;
    S32 mVersion = 1;
    std::array<S32, LLVolumeLODGroup::NUM_LODS> mLodSize = {1, 1, 1, 1};
};
static bool meshLock = false, resultLock = false;
struct LLVOVolume
{
    inline static int alive = 0;
    int refs = 0;
    bool heap = false;
    LLPointer<LLVolume> mVolumep;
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
    bool isSculpted() const { return mVolumep->params.id != 0; }
    bool isMesh() const { return mVolumep->params.isMeshSculpt(); }
    U32 getLODTriangleCount(S32 lod);
    LLVolume* getVolume() const { return mVolumep; }
    int getMeshID() const { return mVolumep->params.id; }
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
    void markMeshLoaded() { ++loaded; }
    void finishMeshLoaded() { if (changed) changed(); }
    void notifySkinInfoLoaded(LLMeshSkinInfo* info, bool marked = false)
    {
        ++skins;
        skin = info;
        if (marked) finishMeshLoaded();
    }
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
    llmeshstream::DeliveryLog mDeliveryLog;
    std::unordered_map<LLUUID, MeshDemand> mSkinInFlight;
    using skin_map = std::map<int, LLPointer<LLMeshSkinInfo>>;
    skin_map mSkinMap;
    std::set<int> mLoadingPhysicsShapes, mLoadingDecompositions;
    bool* mMeshMutex = &meshLock;
    unsigned sCacheBytesSkins = 0, decomp = 0, physics = 0;
    MeshDemand mLastDemand = 0;
    inline static int sLODPending = 0;
    inline static int sLODProcessing = 0;
    std::vector<std::shared_ptr<PendingRequestBase>> mPendingRequests;
    struct LLMeshRepoThread* mThread = nullptr;
    void unregisterMesh(LLVOVolume*, const LLVolumeParams&, S32);
    void unregisterSkinInfo(const LLUUID&, LLVOVolume*);
    S32 loadMesh(LLVOVolume*, const LLVolumeParams&, S32, S32 = -1);
    const LLMeshSkinInfo* getSkinInfo(const LLUUID&, LLVOVolume*);
    void dispatch(S32 active_count, S32 request_high_water);
    S32 activeCount() const;
    void finishWorker();
    void notifyMeshLoaded(const LLVolumeParams&, LLVolume*, int, struct MeshSkinBatch* = nullptr);
    void notifyMeshUnavailable(const LLVolumeParams&, int, int, MeshDemand,
                               RequestStats::Failure = RequestStats::Failure::Unrecorded);
    void notifySkinInfoReceived(LLMeshSkinInfo*, MeshDemand, MeshSkinBatch* = nullptr);
    void notifySkinInfoUnavailable(const LLUUID&, MeshDemand, RequestStats::Failure = RequestStats::Failure::Unrecorded);
    void notifyDecompositionReceived(LLModel::Decomposition*, bool shape) { shape ? ++physics : ++decomp; }
    bool isAskedFor(const LLVOVolume&) const;
    void retryGivenUp(LLVOVolume* object) { ++object->retried; }
    bool headerGaveUp(int) const { return false; }
    std::map<LLUUID, LLMeshHeader> headers;
    static S32 getActualMeshLOD(LLMeshHeader&, S32);
    int getActualMeshLOD(const LLVolumeParams& params, int requested)
    {
        auto it = headers.find(params.id);
        return it == headers.end() ? requested : getActualMeshLOD(it->second, requested);
    }
    static void metricsProgress(int) {}
    // true when the object was not on the list
    bool add(LLVOVolume& object, int lod = 3)
    {
        auto& loads = lod < 0 ? mLoadingSkins : mLoadingMeshes[lod];
        const LLUUID id = object.getMeshID();
        const bool present = loads.count(id) && loads.at(id).mVolumes.contains(&object);
        if (lod < 0) getSkinInfo(id, &object);
        else loadMesh(&object, object.getVolume()->getParams(), lod, -1);
        return !present && loads.count(id) && loads.at(id).mVolumes.contains(&object);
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

// Hold the actual cache-hit closures until the test schedules each worker.
// The cache read and decode are stand-ins. Allocation, post, fallback,
// cancellation, generation checks and handoff use the viewer code.
struct CachedJobs
{
    std::deque<std::function<void()>> jobs;
    std::unordered_map<LLUUID, LLVolume*> decoded;
    bool accept = true, valid = true, readable = true;
    std::size_t decodes = 0, bytes = 0;
    CachedJobs& getQueue() { return *this; }
    bool post(std::function<void()> job)
    {
        if (accept) jobs.push_back(std::move(job));
        return accept;
    }
    void run()
    {
        assert(!jobs.empty());
        auto job = std::move(jobs.front());
        jobs.pop_front();
        job();
    }
};

static bool subscribed_lod(const LLUUID&, S32, MeshDemand, bool);
struct LLMeshRepoThread
{
#include "results.inc"
    std::queue<HeaderRequest> mHeaderReqQ;
    std::set<LLUUID> mPhysicsHeaderWait;
    std::unordered_map<LLUUID, LLMeshHeader> mMeshHeader;
    bool pendingLock = false, headerLock = false;
    bool* mPendingMutex = &pendingLock;
    bool* mHeaderMutex = &headerLock;
    bool retainLOD(const LODRequest&);
    bool retainHeader(const LLVolumeParams&, MeshDemand, bool, bool first_attempt = false);
    void retryLOD(const LLVolumeParams&, int, const RequestStats&);
    void failLOD(const LLVolumeParams&, int, const RequestStats&, bool);
    void failSkin(const LLUUID&, const RequestStats&, bool);
    void headerFailed(const LLVolumeParams&, bool, const RequestStats&, bool);
    bool requestPhysicsHeader(const LLUUID&);
    void loadMeshLOD(const LLUUID&, const LLVolumeParams&, S32, MeshDemand);
    bool isShuttingDown() const { return mWake.stopped(); }
    inline static int headers = 0, levels = 0, skins = 0;
    inline static int& sActiveHeaderRequests = headers;
    inline static int& sActiveLODRequests = levels;
    inline static int& sActiveSkinRequests = skins;
    int mWaitingLODs = 0, mWaitingHeaders = 0, mWaitingSkins = 0;
    static void decActiveHeaderRequests() { --headers; }
    static void decActiveLODRequests() { --levels; }
    static void decActiveSkinRequests() { --skins; }
    std::queue<LODRequest> mLODReqQ;
    std::vector<LODRequest> inlineDecodes;
    std::vector<int> withdrawn;
    void invalidateMeshPart(const LLUUID&, int part, U32 revision)
    {
        assert(!revision && !meshLock && !resultLock && !queueLock);
        withdrawn.push_back(part);
    }
    void receiveHeader(const LLVolumeParams& mesh_params, const PendingLODs& pending_lods,
                       bool from_cache = false, U32 flags = 0, bool valid = true, bool first_header = true)
    {
        const bool has_pending_lods = true;
        const int lod_size[] = {0, 1, 2, 0, 0}, lod_offset[] = {0, 0, 1, 0, 0};
        const int header_size = 1, data_size = 2, MESH_OK = 0;
        U8 data[data_size] = {};
        auto lodReceived = [&](const LLVolumeParams& params, int level, U8*, int, MeshDemand token)
        {
            assert(!meshLock && !resultLock && !queueLock);
            inlineDecodes.emplace_back(params, level, token);
            return valid ? MESH_OK : 1;
        };
#include "header_lods.inc"
    }
    std::vector<std::pair<int, MeshDemand>> asked; // level (-1: skin) and number, in the order of dispatch
    LLVolumeParams requestedParams;
    void loadMeshLOD(const LLVolumeParams& params, S32 lod, MeshDemand demand)
    {
        requestedParams = params;
        asked.emplace_back(lod, demand);
        if (mMeshThreadPool) loadMeshLOD(params.getSculptID(), params, lod, demand);
    }
    CachedJobs* mMeshThreadPool = nullptr;
    bool readMeshPart(LLUUID, S32, S32, S32 size, U8* buffer, U32&)
    {
        assert(size > 0);
        if (!mMeshThreadPool->readable) return false;
        buffer[0] = buffer[size - 1] = 42;
        mMeshThreadPool->bytes += size;
        return true;
    }
    int lodReceived(const LLVolumeParams& params, S32 lod, U8* buffer, S32 size, MeshDemand token)
    {
        auto& pool = *mMeshThreadPool;
        assert(buffer[0] == 42 && buffer[size - 1] == 42 && pool.bytes >= static_cast<std::size_t>(size));
        pool.bytes -= size;
        ++pool.decodes;
        if (!pool.valid) return 1;
        mLoadedQ.emplace_back(pool.decoded.at(params.id), params, lod, token);
        return 0;
    }
    bool readCachedLOD(const LODRequest&, S32, S32);
    S32 refillCachedLODs();
    bool cachedLOD(const LODRequest& req, S32 size)
    {
        S32 reads_left = CacheReads::max_jobs;
        return cachedLOD(req, size, reads_left);
    }
    bool cachedLOD(const LODRequest& req, S32 size, S32& reads_left)
    {
        const S32 offset = 0;
        const bool in_cache = true;
#include "cache_hit.inc"
        return false;
    }
    int httpID = 0, httpRequests = 0;
    bool fetchMeshLOD(const LODRequest& req, S32& reads_left)
    {
        if (req.mMeshParams.getSculptID().value != httpID) return cachedLOD(req, 4096, reads_left);
        ++httpRequests;
        return true;
    }
    void serviceLODs()
    {
        const bool have_caps = true;
        auto can_issue = [&] { return !isShuttingDown() && httpRequests < 80; };
        auto queued = [&](auto& q) { LLMutexLock lock(mMutex); return q.size(); };
        auto next_wake = RequestStats::Clock::time_point::max();
#include "lod_pass.inc"
    }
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
    bool header = true, givenUp = false, issued = true;
    unsigned decodes = 0, fetches = 0;
    LLMeshSkinInfo decoded{0};
    bool hasHeader(LLUUID) const { return header; }
    bool headerPending(const LLUUID&, MeshDemand);
    bool headerGaveUp(LLUUID) const { return givenUp; }
    void noteLoadFailure(const LLUUID&, U8, bool);
    bool fetchMeshSkinInfo(LLUUID, const RequestStats&)
    {
        assert(!meshLock && !resultLock && !queueLock);
        ++fetches;
        return issued;
    }
    bool skinInfoReceived(const LLUUID& id, U8* data, S32 size, MeshDemand demand)
    {
        assert(!meshLock && !resultLock && !queueLock && size == 1);
        ++decodes;
        if (*data != 42) return false;
        decoded.mMeshID = id;
        mSkinInfoQ.push_back({&decoded, demand});
        return true;
    }
    struct FailedAsk { int mId; bool mPhysics; double mAskAgainAt; };
    bool queueLock = false;
    struct QueueLock
    {
        bool* busy;
        operator bool*() const { return busy; }
        QueueLock* operator->() { return this; }
        void lock() { assert(!*busy); *busy = true; }
        void unlock() { assert(*busy); *busy = false; }
    } mMutex{&queueLock};
    bool* mLoadedMutex = &resultLock;
    std::deque<LoadedMesh> mLoadedQ;
    std::deque<LODRequest> mUnavailableQ, mHeldUnavailable;
    llmeshstream::Buffer<LoadedMesh> mStream;
    U32 mStreamFrame = 0;
    std::deque<LoadedSkin> mSkinInfoQ;
    std::deque<UUIDBasedRequest> mSkinUnavailableQ;
    std::list<LLModel::Decomposition*> mDecompositionQ, mPhysicsQ;
    std::deque<FailedAsk> mFailedAskQ;
    void notifyLoadedMeshes();
    MeshDemand responseToken(const LLVolume& volume) const
    {
        // Dispatch captures the generation before subscribers can change.
        // Stream-only tests inject results without dispatching a request.
        const auto& job = gMeshRepo.mLoadingMeshes[volume.detail].at(volume.params.id);
        return job.mIssued ? job.mIssued : job.mDemand;
    }
    void complete(LLVolume& volume)
    {
        mLoadedQ.emplace_back(&volume, volume.params, volume.detail, responseToken(volume));
    }
    void fail(LLVolume& volume)
    {
        mUnavailableQ.emplace_back(volume.params, volume.detail, responseToken(volume));
    }
    MeshDemand claimSkin(int id)
    {
        return gMeshRepo.mSkinInFlight.try_emplace(id, gMeshRepo.demand(id, -1)).first->second;
    }
    void failSkin(int id) { mSkinUnavailableQ.emplace_back(id, claimSkin(id)); }
    void completeSkin(LLMeshSkinInfo& info) { mSkinInfoQ.push_back({&info, claimSkin(info.mMeshID)}); }
};
struct LLApp { static bool isExiting() { return false; } };
struct LLMeshHeaderHandler
{
    LLVolumeParams mMeshParams;
    RequestStats mStats;
    bool mPhysicsOnly = false, mProcessed = false;
    ~LLMeshHeaderHandler();
};
struct LLMeshLODHandler
{
    LLVolumeParams mMeshParams;
    RequestStats mStats;
    S32 mLOD;
    bool mProcessed = false;
    ~LLMeshLODHandler();
};
struct LLMeshSkinInfoHandler
{
    LLUUID mMeshID;
    RequestStats mStats;
    bool mProcessed = false;
    ~LLMeshSkinInfoHandler();
};
#include "ownership.inc"
struct LLAppViewer
{
    static LLAppViewer* instance() { std::abort(); }
    void outOfMemorySoftQuit() {}
};
constexpr int MESH_OK = 0;
#include "cache_reads.inc"
#include "cancellation.inc"
F32 calculate_score(LLVOVolume* object) { return object->urgency; }
#include "skin_jobs.inc"
#include "asking.inc"
#include "intake.inc"
#include "leaving.inc"
void LLMeshRepository::dispatch(S32 active_count, S32 request_high_water)
{
#include "dispatch.inc"
}
S32 LLMeshRepository::activeCount() const
{
#include "admission.inc"
    return active_count;
}
void LLMeshRepository::finishWorker()
{
#include "stop.inc"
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

// The volume manager keys on the whole parameter set. Transport and the decode
// worker may share the bytes, but one published group cannot stand in for another.
static LLVolume* groupFor(int id, int path, int lod = 2)
{
    return LLPrimitive::getVolumeManager()->refVolume({id, LL_SCULPT_TYPE_MESH, path}, lod);
}

static void sharedDestinations(int groups, bool failed, bool reverse)
{
    constexpr int size = 72;
    const int id = 300000 + groups + 10 * failed + 100 * reverse;
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    std::vector<LLVOVolume> crowd(size);
    for (int i = 0; i < size; ++i)
    {
        auto& obj = crowd[reverse ? size - 1 - i : i];
        obj.mVolumep = groupFor(id, i % groups);
        obj.requested = 2;
    }
    if (failed) repo.headers[id].mLodSize[2] = 0;

    // Check publication order on the first callback without assuming hash order.
    int callbacks = 0, published = 0;
    for (auto& obj : crowd)
    {
        obj.changed = [&]()
        {
            if (++callbacks != 1) return;
            for (const auto& peer : crowd)
                published += failed ? peer.mVolumep->missing : peer.mVolumep->isMeshAssetLoaded();
        };
    }

    // Repeat with empty destinations and with a preceding result to replace.
    // Measure delivery including release of any replaced payload. Allocation
    // of the next decoded payload and the ownership checks are outside.
    using Clock = std::chrono::steady_clock;
    constexpr int repeats = 21;
    constexpr std::size_t bytes = 4096 * 64 + 3 * 2;
    std::array<double, repeats> cold{}, warm{};
    std::weak_ptr<LLVolume::face_list_t> previous;
    for (int round = 0; round < (failed ? 1 : repeats * 2); ++round)
    {
        for (int path = 0; path < groups; ++path)
        {
            auto* target = groupFor(id, path);
            target->publications = 0;
            target->setMeshAssetLoaded(false);
            if (round % 2 == 0)
            {
                target->releaseMeshFaces();
                target->mVolumeFaces.resize(1);
                target->mVolumeFaces.front().mTexCoordExtents[1] = static_cast<float>(path + 1);
            }
        }
        assert(previous.use_count() == (round % 2 ? groups : 0));
        worker.asked.clear();
        callbacks = published = 0;
        for (auto& obj : crowd)
        {
            obj.missing = obj.loaded = 0;
            assert(repo.add(obj, 2));
        }
        assert(repo.sLODPending == 1);
        repo.dispatch(0, 100);
        assert(worker.asked.size() == 1 && worker.asked.front().first == 2);
        assert(worker.requestedParams == crowd.front().mVolumep->params);
        auto decoded = std::make_unique<LLVolume>(worker.requestedParams, 2);
        decoded->vertices = 4096;
        const auto pattern = static_cast<U8>(0x5a + round);
        decoded->fill(pattern, bytes);
        const auto* source = decoded->geometry().data();
        if (failed) worker.fail(*decoded);
        else worker.complete(*decoded);
        const auto start = Clock::now();
        worker.notifyLoadedMeshes();
        (round % 2 ? warm : cold)[round / 2] =
            std::chrono::duration<double, std::micro>(Clock::now() - start).count();

        std::weak_ptr<LLVolume::face_list_t> payload = decoded->mMeshFaces;
        decoded.reset();
        assert(previous.expired());
        assert(payload.use_count() == (failed ? 0 : groups));
        previous = payload;
        int publications = 0, served = 0;
        for (int path = 0; path < groups; ++path)
        {
            const auto* target = groupFor(id, path);
            assert(target->publications == !failed);
            publications += target->publications;
            if (failed) assert(!target->mMeshFaces);
            else
            {
                assert(target->mMeshFaces == payload.lock() && target->geometry().data() == source);
                assert(target->geometry().size() == bytes);
                assert(target->geometry().front() == pattern && target->geometry().back() == pattern);
                assert(target->getTextureExtentScale(0) == static_cast<float>(path + 1));
            }
        }
        for (const auto& obj : crowd)
        {
            assert(!repo.isAskedFor(obj));
            served += failed ? obj.missing == 1 && !obj.loaded && obj.mVolumep->missing
                             : obj.loaded == 1 && !obj.missing && obj.mVolumep->isMeshAssetLoaded();
        }
        if (!round)
            std::printf("groups=%d failed=%d reverse=%d notified=%d served=%d ready_before_first=%d publications=%d shared_bytes=%zu\n",
                        groups, failed, reverse, callbacks, served, published, publications,
                        payload.expired() ? 0 : payload.lock()->front().geometry.size());
        assert(callbacks == size && published == size && served == size);
        assert(publications == (failed ? 0 : groups));
        assert(!repo.mLoadingMeshes[2].count(id) && worker.mStream.size() == 0);
    }
    if (!failed)
    {
        std::sort(cold.begin(), cold.end());
        std::sort(warm.begin(), warm.end());
        std::printf("72 subscribers groups=%d reverse=%d median delivery us fresh=%.2f reused=%.2f\n",
                    groups, reverse, cold[repeats / 2], warm[repeats / 2]);
    }
    // Drop the consumers and evict groups out of order. Every survivor retains
    // the same readable payload until its last owner, including after reload.
    crowd.clear();
    int remaining = groups;
    for (int n : {1, 3, 0, 2})
    {
        if (n >= groups) continue;
        const int path = reverse ? groups - 1 - n : n;
        const auto* target = groupFor(id, path);
        if (!failed)
        {
            assert(target->mMeshFaces == previous.lock());
            const auto pattern = static_cast<U8>(0x5a + 2 * repeats - 1);
            assert(std::all_of(target->geometry().begin(), target->geometry().end(),
                               [pattern](U8 byte) { return byte == pattern; }));
        }
        assert(LLPrimitive::getVolumeManager()->cache.erase({target->params, 2}) == 1);
        --remaining;
        assert(previous.use_count() == (failed ? 0 : remaining));
    }
    assert(!remaining && previous.expired());
    repo.headers.erase(id);
    repo.mThread = nullptr;
}

// The highest-scoring owner can leave while the job remains pending.
// Exercise the inline list and its overflow, for both mesh and skin.
static void departurePriority()
{
    auto& repo = gMeshRepo;
    for (int lod : {3, -1})
    for (int count : {2, 8})
    {
        repo.mThread = new LLMeshRepoThread;
        auto& worker = *repo.mThread;
        const int id = 302000 + 10 * count + lod;
        std::vector<LLVOVolume> owners(count);
        for (int i = 0; i < count; ++i)
        {
            owners[i].mVolumep = groupFor(id, i, 3);
            owners[i].urgency = i + 1 == count ? 1.25f : 2.5f / 73.f;
            assert(repo.add(owners[i], lod));
        }
        LLVOVolume nearby(groupFor(id + 1, 0, 3));
        nearby.urgency = 2.5f / 3.f;
        assert(repo.add(nearby, lod));
        const auto token = repo.demand(id, lod);
        auto& request = repo.mPendingRequests.front();
        request->checkScore();
        assert(request->getScore() == owners.back().urgency);
        repo.remove(owners.back(), lod);
        repo.remove(owners.back(), lod);
        repo.dispatch(0, 1);
        assert(worker.asked.size() == 1 && worker.asked.front().second == repo.demand(id + 1, lod));
        assert(repo.mPendingRequests.front()->getScore() == owners.front().urgency);
        repo.dispatch(0, 1);
        assert(worker.asked.back().second == token);
        repo.finishWorker();
    }
}

// One header supplies inline LOD 1 and queues indexed LOD 2. Either can
// lose its subscriber while the other still needs the header.
static void headerSubscribers()
{
    auto& repo = gMeshRepo;
    int id = 302100;
    for (bool disk : {false, true})
    for (int withdrawn : {1, 2})
    for (bool overlap : {false, true})
    for (int flags : {-1, 0, int(LL_SCULPT_FLAG_MIRROR), int(LL_SCULPT_FLAG_INVERT)})
    {
        if (overlap && flags < 0) continue;
        ++id;
        repo.mThread = new LLMeshRepoThread;
        auto& worker = *repo.mThread;
        CachedJobs pool;
        worker.mMeshThreadPool = &pool;
        worker.header = false;
        LLVOVolume first(groupFor(id, 0, 1)), second(groupFor(id, 1, 2));
        LLVolumeParams params{id, LL_SCULPT_TYPE_MESH | std::max(flags, 0), 2};
        LLVOVolume replacement(LLPrimitive::getVolumeManager()->refVolume(params, withdrawn));
        auto& removed = withdrawn == 1 ? first : second;
        auto& live = withdrawn == 1 ? second : first;
        assert(repo.add(first, 1) && repo.add(second, 2));
        repo.dispatch(0, 2);
        assert(worker.mHeaderReqQ.size() == 1);
        const auto header = worker.mHeaderReqQ.front();
        worker.mHeaderReqQ.pop();
        const auto pending = worker.mPendingLOD.at(id);
        const auto original = pending.demands[withdrawn];
        if (overlap) assert(repo.add(replacement, withdrawn) && repo.demand(id, withdrawn) == original);
        repo.remove(removed, withdrawn);
        if (!overlap && flags >= 0) assert(repo.add(replacement, withdrawn));
        if (flags >= 0) assert((repo.demand(id, withdrawn) == original) == (overlap && flags == 0));
        assert(worker.retainHeader(header.mMeshParams, header.mDemand, false, header.firstAttempt()));
        worker.mPendingLOD.erase(id);
        worker.header = true;
        worker.receiveHeader(header.mMeshParams, pending, disk, (1u << 1) | (1u << 2));
        assert(worker.mLODReqQ.size() == 1);
        const auto range = worker.mLODReqQ.front();
        assert(range.mDemand == pending.demands[2] && range.mLOD == 2);
        LLVolume embedded{pending.paramsFor(1, params), 1}, indexed{range.mMeshParams, 2};
        assert(worker.inlineDecodes.size() == std::size_t(withdrawn != 1 || flags == 0));
        if (!worker.inlineDecodes.empty())
        {
            const auto& req = worker.inlineDecodes.front();
            assert(req.mLOD == 1 && req.mDemand == pending.demands[1]);
            worker.mLoadedQ.emplace_back(&embedded, req.mMeshParams, req.mLOD, req.mDemand);
        }
        pool.decoded.emplace(id, &indexed);
        worker.serviceLODs();
        assert(pool.jobs.size() == std::size_t(withdrawn != 2 || flags == 0));
        if (!pool.jobs.empty()) pool.run();
        worker.notifyLoadedMeshes();
        assert(live.loaded == 1 && !live.missing && !removed.loaded && !removed.missing);
        assert(replacement.loaded == (flags == 0) && !replacement.missing);
        assert(repo.sLODPending == (flags > 0) && worker.withdrawn.empty());
        LLVolume fresh{params, withdrawn};
        if (flags > 0)
        {
            repo.dispatch(0, 1);
            assert(worker.mLODReqQ.size() == 1);
            const auto& next = worker.mLODReqQ.front();
            assert(next.mDemand != original && next.mMeshParams == params && next.firstAttempt());
            assert(repo.mLoadingMeshes[withdrawn].at(id).mMatching == 1);
            pool.decoded[id] = &fresh;
            worker.serviceLODs();
            assert(pool.jobs.size() == 1);
            pool.run();
            worker.notifyLoadedMeshes();
            assert(replacement.getVolume()->sharesMeshFaces(&fresh));
        }
        assert(replacement.loaded == (flags >= 0) && !replacement.missing);
        assert(worker.asked.size() == 2u + (flags > 0) && !repo.sLODPending && !repo.sLODProcessing);
        assert(repo.mLoadingMeshes[1].empty() && repo.mLoadingMeshes[2].empty());
        repo.finishWorker();
    }
}

// The header itself may still be waiting for its first turn. Its owner
// token survives a compatible vacancy, but no failure or back-off survives.
static void freshHeaderOwner()
{
    auto& repo = gMeshRepo;
    enum Outcome { Success, InvalidRange, Canceled, Backoff };
    for (auto outcome : {Success, InvalidRange, Canceled, Backoff})
    {
        const int id = 302200 + outcome;
        repo.mThread = new LLMeshRepoThread;
        auto& worker = *repo.mThread;
        CachedJobs pool;
        worker.mMeshThreadPool = &pool;
        worker.header = false;
        LLVOVolume old(groupFor(id, 0, 1)), next(groupFor(id, 1, 1));
        assert(repo.add(old, 1));
        repo.dispatch(0, 1);
        auto header = worker.mHeaderReqQ.front();
        worker.mHeaderReqQ.pop();
        if (outcome == Backoff) header.updateTime();
        repo.remove(old, 1);
        assert(repo.add(next, 1) && repo.demand(id, 1) != header.mDemand);
        const auto demand = repo.demand(id, 1);
        const bool kept = worker.retainHeader(header.mMeshParams, header.mDemand, false, header.firstAttempt());
        assert(kept == (outcome != Backoff));
        LLVolume result{header.mMeshParams, 1};
        if (outcome == Canceled)
        {
            ++worker.headers;
            LLMeshHeaderHandler canceled{header.mMeshParams, header};
        }
        else if (kept)
        {
            const auto pending = worker.mPendingLOD.at(id);
            worker.mPendingLOD.erase(id);
            worker.header = true;
            worker.receiveHeader(header.mMeshParams, pending, false, 0, outcome == Success);
            assert(worker.inlineDecodes.size() == 1 && worker.inlineDecodes.front().mDemand == header.mDemand);
            if (outcome == Success) worker.complete(result);
            else
            {
                assert(worker.mLODReqQ.size() == 1 && !worker.mLODReqQ.front().firstAttempt());
                worker.serviceLODs();
                assert(pool.jobs.empty() && worker.mUnavailableQ.size() == 1);
            }
        }
        worker.notifyLoadedMeshes();
        assert(!old.loaded && !old.missing && !next.missing && next.loaded == (outcome == Success));
        assert(worker.mPendingLOD.empty() && worker.mHeaderReqQ.empty() && worker.mGaveUp.empty());
        if (outcome != Success)
        {
            assert(repo.sLODPending == 1 && repo.demand(id, 1) == demand);
            repo.dispatch(0, 1);
            assert(worker.asked.back().second == demand);
            if (worker.header) assert(worker.mLODReqQ.front().firstAttempt());
            else assert(worker.mHeaderReqQ.front().firstAttempt());
        }
        else assert(!repo.sLODPending && repo.mLoadingMeshes[1].empty());
        repo.finishWorker();
    }
}

// Hold the byte credit through 100 vacancies. The last matching
// subscriber can leave even when an incompatible orientation remains.
static void deferredReplacement()
{
    auto& repo = gMeshRepo;
    for (bool withdraw : {false, true})
    {
        const int id = 302300 + withdraw;
        repo.mThread = new LLMeshRepoThread;
        auto& worker = *repo.mThread;
        CachedJobs pool;
        worker.mMeshThreadPool = &pool;
        LLVOVolume a(groupFor(id, 0, 3)), b(groupFor(id, 1, 3));
        LLVolumeParams other{id, LL_SCULPT_TYPE_MESH | LL_SCULPT_FLAG_MIRROR};
        LLVOVolume mirrored(LLPrimitive::getVolumeManager()->refVolume(other, 3));
        const int full = LLMeshRepoThread::CacheReads::max_bytes;
        assert(worker.mCacheReads.reserve(full));
        assert(repo.add(a));
        repo.dispatch(0, 1);
        const auto original = repo.demand(id);
        worker.serviceLODs();
        assert(worker.mCachedLODs.size() == 1 && pool.jobs.empty());
        for (int i = 0; i < 100; ++i)
        {
            repo.remove(i % 2 ? b : a);
            assert(repo.add(i % 2 ? a : b));
            worker.serviceLODs();
            assert(worker.mCachedLODs.size() == 1 && worker.mUnavailableQ.empty());
        }
        const auto latest = repo.demand(id);
        assert(latest != original && repo.mLoadingMeshes[3].at(id).mIssued == original);
        if (withdraw)
        {
            assert(repo.add(mirrored));
            repo.remove(a);
            repo.remove(a);
        }
        worker.mCacheReads.release(full, worker.mWake);
        LLVolume decoded{withdraw ? other : a.getVolume()->params, 3};
        pool.decoded.emplace(id, &decoded);
        worker.serviceLODs();
        assert(worker.mCachedLODs.empty() && worker.asked.size() == 1);
        if (withdraw)
        {
            assert(pool.jobs.empty() && worker.mUnavailableQ.size() == 1);
            worker.notifyLoadedMeshes();
            assert(!mirrored.missing && repo.sLODPending == 1);
            repo.dispatch(0, 1);
            assert(worker.asked.back().second == latest && worker.requestedParams == other);
            worker.serviceLODs();
        }
        assert(pool.jobs.size() == 1);
        pool.run();
        assert(worker.mLoadedQ.front().mDemand == (withdraw ? latest : original));
        worker.notifyLoadedMeshes();
        assert(a.loaded == int(!withdraw) && mirrored.loaded == int(withdraw) && !b.loaded && pool.decodes == 1);
        assert(!a.missing && !b.missing && !mirrored.missing && !pool.bytes && repo.mLoadingMeshes[3].empty());
        repo.finishWorker();
    }
}

// Cold headers and pre-dispatch cancellation must keep the winning orientation.
static void queuedOrientations()
{
    constexpr int id = 300240;
    const LLVolumeParams plain{id}, reflected{id, LL_SCULPT_TYPE_MESH | LL_SCULPT_FLAG_MIRROR};
    const LLVolumeParams inverted{id, LL_SCULPT_TYPE_MESH | LL_SCULPT_FLAG_INVERT};
    auto& repo = gMeshRepo;
    LLMeshRepoThread dispatch;
    repo.mThread = &dispatch;
    LLVOVolume embedded(groupFor(id, 0, 1));
    assert(repo.add(embedded, 1));
    repo.dispatch(0, 1);
    const auto issued = dispatch.asked.at(0).second;
    LLMeshRepoThread worker;
    LLMeshRepoThread::PendingLODs pending;
    pending.add(1, issued, plain);
    pending.add(2, 16, reflected);
    pending.add(2, 14, plain); // stale retry cannot overwrite either field
    pending.add(3, 17, plain);
    pending.add(3, 18, inverted);
    worker.receiveHeader(plain, pending);
    auto check = [](const auto& req, int lod, const LLVolumeParams& params, MeshDemand token)
    {
        assert(req.mLOD == lod && req.mMeshParams == params && req.mDemand == token);
    };
    assert(worker.inlineDecodes.size() == 1 && worker.mLODReqQ.size() == 1 && worker.mUnavailableQ.size() == 1);
    check(worker.inlineDecodes.front(), 1, plain, issued);
    check(worker.mLODReqQ.front(), 2, reflected, 16);
    check(worker.mUnavailableQ.front(), 3, inverted, 18);
    LLMeshRepoThread raced;
    raced.mPendingLOD[id] = pending;
    assert(!raced.retainHeader(inverted, pending.owner, false) && raced.mPendingLOD.empty());
    assert(raced.mLODReqQ.size() == 3 && LLMeshRepository::sLODProcessing == 4);
    check(raced.mLODReqQ.front(), 1, plain, issued);
    raced.mLODReqQ.pop();
    check(raced.mLODReqQ.front(), 2, reflected, 16);
    raced.mLODReqQ.pop();
    check(raced.mLODReqQ.front(), 3, inverted, 18);
    // Reserved bytes in a disk file can fit a level without containing it.
    // Fresh network bytes are usable directly. Disk bytes need that level's bit.
    for (U32 flags : {0u, 1u << 2, 1u << 1})
    {
        LLMeshRepoThread disk;
        disk.receiveHeader(plain, pending, true, flags);
        const bool present = flags == (1u << 1);
        assert(disk.inlineDecodes.size() == (present ? 1u : 0u));
        assert(disk.mLODReqQ.size() == (present ? 1u : 2u));
        if (present) check(disk.inlineDecodes.front(), 1, plain, issued);
        else check(disk.mLODReqQ.front(), 1, plain, issued);
        check(disk.mLODReqQ.back(), 2, reflected, 16);
        check(disk.mUnavailableQ.front(), 3, inverted, 18);
    }
    for (bool firstHeader : {true, false})
    {
        LLMeshRepoThread disk;
        disk.receiveHeader(plain, pending, true, 1u << 1, false, firstHeader);
        assert(disk.inlineDecodes.size() == 1 && disk.mLODReqQ.size() == 2);
        if (firstHeader) assert(disk.withdrawn == std::vector<int>{1});
        else assert(disk.withdrawn.empty());
    }
    LLMeshRepository::sLODProcessing = 0;
    repo.remove(embedded, 1);
    dispatch.fail(*embedded.getVolume());
    dispatch.notifyLoadedMeshes();
    assert(!repo.mLoadingMeshes[1].count(id));
    dispatch.asked.clear();
    auto* manager = LLPrimitive::getVolumeManager();
    LLVOVolume first(manager->refVolume(plain, 2)), second(manager->refVolume(reflected, 2));
    assert(repo.add(first, 2) && repo.add(second, 2));
    repo.remove(first, 2);
    repo.dispatch(0, 1);
    assert(dispatch.asked.size() == 1 && dispatch.requestedParams == reflected);
    assert(repo.mLoadingMeshes[2].at(id).mOrientation == LL_SCULPT_FLAG_MIRROR);
    LLVolume result{reflected, 2};
    result.fill(37);
    dispatch.complete(result);
    dispatch.notifyLoadedMeshes();
    assert(!first.loaded && second.loaded == 1 && !repo.sLODPending && !repo.isAskedFor(second));
    repo.mThread = nullptr;
}

// Mirror and invert affect the decoded vertices. Paths can share a given
// variant, but a different variant of the same UUID and LOD needs its own turn.
static void sculptModifiers(bool reverse)
{
    const int id = 300216 + reverse;
    constexpr int variants[] = {0, LL_SCULPT_FLAG_INVERT, LL_SCULPT_FLAG_MIRROR, LL_SCULPT_FLAG_MASK};
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    std::vector<LLVOVolume> crowd(72);
    for (int i = 0; i < 72; ++i)
    {
        const LLVolumeParams params{id, LL_SCULPT_TYPE_MESH | variants[i % 4], (i / 4) % 2};
        auto& obj = crowd[reverse ? 71 - i : i];
        obj.mVolumep = LLPrimitive::getVolumeManager()->refVolume(params, 2);
    }
    for (auto& obj : crowd) assert(repo.add(obj, 2));
    std::set<int> delivered;
    for (unsigned round = 1; round <= 4; ++round)
    {
        assert(repo.sLODPending == 1);
        repo.dispatch(0, 100);
        assert(worker.asked.size() == round && worker.asked.back().first == 2);
        const auto& params = worker.requestedParams;
        if (round == 1) assert(params == crowd.front().getVolume()->params);
        const int flags = params.getSculptType() & LL_SCULPT_FLAG_MASK;
        assert(params.id == id && delivered.insert(flags).second);
        LLVolume decoded{params, 2};
        decoded.fill(static_cast<U8>(flags));
        const auto* source = decoded.geometry().data();
        worker.complete(decoded);
        worker.notifyLoadedMeshes();
        assert(decoded.mMeshFaces.use_count() == 3); // decoder and two paths
        for (const auto& obj : crowd)
        {
            const auto* target = obj.getVolume();
            const int expected = target->getParams().getSculptType() & LL_SCULPT_FLAG_MASK;
            const bool ready = delivered.contains(expected);
            assert(obj.loaded == int(ready) && !obj.missing && repo.isAskedFor(obj) == !ready);
            assert(target->publications == int(ready) && target->isMeshAssetLoaded() == ready);
            if (ready) assert(target->geometry().front() == expected);
            if (expected == flags) assert(target->geometry().data() == source);
            else assert(target->mMeshFaces != decoded.mMeshFaces);
        }
    }
    repo.dispatch(0, 100);
    assert(!repo.mLoadingMeshes[2].count(id) && !repo.sLODPending && worker.asked.size() == 4);
    repo.mThread = nullptr;
}

// A duplicate completion for an earlier orientation must not replace the
// pending or already dispatched request for the next one.
static void staleOrientation(bool dispatched)
{
    const int id = 300230 + dispatched;
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    LLVOVolume plain(groupFor(id, 0));
    LLVOVolume mirrored(LLPrimitive::getVolumeManager()->refVolume({id, LL_SCULPT_TYPE_MESH | LL_SCULPT_FLAG_MIRROR}, 2));
    MeshDemand next = 0;
    plain.changed = [&]()
    {
        assert(!next && repo.isAskedFor(mirrored));
        next = repo.demand(id, 2);
        if (dispatched) repo.dispatch(0, 1);
    };
    assert(repo.add(plain, 2) && repo.add(mirrored, 2));
    repo.dispatch(0, 1);
    LLVolume first{worker.requestedParams, 2};
    first.fill(43);
    worker.complete(first);
    const auto duplicate = worker.mLoadedQ.front();
    worker.mLoadedQ.push_back(duplicate); // buffered before the first callback
    worker.notifyLoadedMeshes();
    assert(plain.loaded == 1 && !mirrored.loaded && repo.isAskedFor(mirrored));
    assert(next && next == repo.demand(id, 2));
    worker.mLoadedQ.push_back(duplicate); // arrives on the next tick
    worker.notifyLoadedMeshes();
    repo.dispatch(0, 10);
    assert(worker.asked.size() == 2 && worker.asked.back().second == next);
    assert(worker.requestedParams == mirrored.getVolume()->params && repo.demand(id, 2) == next);
    LLVolume second{worker.requestedParams, 2};
    second.fill(47);
    worker.complete(second);
    worker.notifyLoadedMeshes();
    assert(plain.loaded == 1 && mirrored.loaded == 1 && !repo.sLODPending);
    assert(plain.getVolume()->geometry().front() == 43 && mirrored.getVolume()->geometry().front() == 47);
    assert(!repo.mLoadingMeshes[2].count(id));
    repo.mThread = nullptr;
}

// A displayed managed volume and lookups from a private shape and a different
// displayed LOD all resolve to one destination for the requested level.
static void mixedTargets(bool reverse)
{
    const int id = 300240 + reverse;
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    auto* target = groupFor(id, 0);
    auto* low = groupFor(id, 0, 0);
    LLVolume unique{target->params, 2}, decoded{target->params, 2};
    LLVOVolume direct(target), privateShape(&unique), substitute(low);
    std::array<LLVOVolume*, 3> subscribers{&direct, &privateShape, &substitute};
    if (reverse) std::reverse(subscribers.begin(), subscribers.end());
    for (auto* object : subscribers) assert(repo.add(*object, 2));
    repo.dispatch(0, 10);
    worker.complete(decoded);
    worker.notifyLoadedMeshes();
    assert(worker.asked.size() == 1 && target->publications == 1 && target->sharesMeshFaces(&decoded));
    assert(!low->publications && !unique.publications);
    for (auto* object : subscribers) assert(object->loaded == 1 && !repo.isAskedFor(*object));
    repo.mThread = nullptr;
}

// Grow, erase and repopulate the same subscriber set across a dispatch. All
// survivors wait for one decode, regardless of the number of hash-table grows.
static void manySubscribers()
{
    constexpr int size = 8192, id = 300242;
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    std::vector<LLVOVolume> crowd(size);
    for (int i = 0; i < size; ++i)
    {
        crowd[i].mVolumep = groupFor(id, i % 4);
        assert(repo.add(crowd[i], 2) && !repo.add(crowd[i], 2));
    }
    for (int i = 0; i < size; i += 3) repo.remove(crowd[i], 2);
    repo.dispatch(0, 100);
    LLVolume decoded{worker.requestedParams, 2};
    worker.complete(decoded);
    for (int i = 0; i < size; i += 6) assert(repo.add(crowd[i], 2));
    repo.dispatch(0, 100);
    worker.notifyLoadedMeshes();
    assert(worker.asked.size() == 1 && !repo.sLODPending && !repo.mLoadingMeshes[2].count(id));
    for (int i = 0; i < size; ++i)
    {
        assert(crowd[i].loaded == (i % 6 != 3) && !crowd[i].missing && !crowd[i].refs);
        assert(crowd[i].getVolume()->publications == 1 && crowd[i].getVolume()->sharesMeshFaces(&decoded));
    }
    repo.mThread = nullptr;
}

// The texture scale belongs to the destination. A shrinking face list loses
// discarded extents, and growth past the previous storage starts fresh.
static void textureExtentReuse()
{
    LLVolume target{{300218}, 2};
    target.mVolumeFaces.resize(3);
    const auto capacity = target.mVolumeFaces.capacity();
    for (int i = 0; i < 3; ++i)
        target.mVolumeFaces[i].mTexCoordExtents[1] = static_cast<float>(i + 1);
    auto publish = [&](std::size_t count)
    {
        LLVolume decoded{target.params, 2};
        decoded.mVolumeFaces.resize(count);
        target.shareMeshFaces(&decoded);
        assert(target.mMeshFaces == decoded.mMeshFaces && target.mVolumeFaces.empty());
    };
    publish(3);
    for (int i = 0; i < 3; ++i) assert(target.getTextureExtentScale(i) == static_cast<float>(i + 1));
    publish(1);
    publish(3);
    assert(target.getTextureExtentScale(0) == 1.f);
    assert(target.getTextureExtentScale(1) == 0.f && target.getTextureExtentScale(2) == 0.f);
    publish(capacity + 1);
    for (int i = 0; i < target.getNumVolumeFaces(); ++i) assert(target.getTextureExtentScale(i) == 0.f);
    target.releaseMeshFaces();
    assert(!target.mMeshFaces && !target.mMeshUVScale && !target.mMeshUVCapacity);
}

// Reload one group while another still holds the previous decode. Neither
// publication may invalidate an independent group or prolong its lifetime.
static void partialReload()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    LLVOVolume a(groupFor(300215, 0)), b(groupFor(300215, 1));
    auto deliver = [&](U8 pattern)
    {
        repo.dispatch(0, 1);
        LLVolume decoded{a.getVolume()->params, 2};
        decoded.fill(pattern);
        worker.complete(decoded);
        worker.notifyLoadedMeshes();
        return std::weak_ptr<LLVolume::face_list_t>(decoded.mMeshFaces);
    };
    assert(repo.add(a, 2) && repo.add(b, 2));
    const auto old = deliver(13);
    assert(old.use_count() == 2);
    a.getVolume()->setMeshAssetLoaded(false);
    assert(repo.add(a, 2));
    const auto fresh = deliver(17);
    assert(worker.asked.size() == 2 && a.loaded == 2 && b.loaded == 1);
    assert(a.getVolume()->publications == 2 && b.getVolume()->publications == 1);
    assert(old.use_count() == 1 && b.getVolume()->mMeshFaces == old.lock());
    assert(fresh.use_count() == 1 && a.getVolume()->mMeshFaces == fresh.lock());
    assert(b.getVolume()->geometry().front() == 13 && a.getVolume()->geometry().front() == 17);
    b.getVolume()->releaseMeshFaces();
    assert(old.expired() && !fresh.expired() && !b.getVolume()->isMeshAssetLoaded());
    a.getVolume()->releaseMeshFaces();
    assert(fresh.expired() && !a.getVolume()->isMeshAssetLoaded());
    repo.mThread = nullptr;
}

static void replacements()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    std::vector<LLVOVolume> crowd(72);
    LLVolume decoded{{300200}, 2};
    decoded.fill(17);
    for (std::size_t i = 0; i < crowd.size(); ++i)
    {
        if (i) repo.remove(crowd[i - 1], 2);
        auto& obj = crowd[i];
        obj.mVolumep = groupFor(300200, static_cast<int>(i % 4));
        assert(repo.add(obj, 2));
        repo.dispatch(0, 100);
        if (!i) worker.complete(decoded); // already decoded, yet to be applied
    }
    worker.notifyLoadedMeshes();
    std::printf("71 replacements before delivery dispatched=%zu\n", worker.asked.size());
    assert(worker.asked.size() == 1 && !repo.mLoadingMeshes[2].count(300200));
    for (const auto& obj : crowd) assert(!obj.missing && obj.loaded == (&obj == &crowd.back()));
    assert(crowd.back().mVolumep->isMeshAssetLoaded() && !crowd.front().mVolumep->isMeshAssetLoaded());
    for (int path = 0; path < 4; ++path)
    {
        const auto* target = groupFor(300200, path);
        assert(target->publications == (target == crowd.back().getVolume()));
        assert(target->publications ? target->mMeshFaces == decoded.mMeshFaces : !target->mMeshFaces);
    }
    repo.mThread = nullptr;
}

static void geometryOwnership()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    LLVOVolume old(groupFor(300201, 0)), next(groupFor(300201, 1));
    auto& requests = repo.mLoadingMeshes[2];

    // Last cancellation before dispatch leaves no live owner and costs no slot.
    assert(repo.add(old, 2));
    repo.remove(old, 2);
    assert(!requests.count(300201));
    repo.dispatch(0, 1);
    assert(worker.asked.empty() && !repo.sLODPending);

    // Cancel after dispatch. A replacement waits for the result, but a stale
    // failure has authority over the issued generation alone.
    assert(repo.add(old, 2));
    repo.dispatch(0, 1);
    const auto first = worker.asked.at(0).second;
    repo.remove(old, 2);
    assert(requests.at(300201).mIssued == first && !repo.isAskedFor(old));
    assert(repo.add(next, 2));
    const auto second = repo.demand(300201, 2);
    assert(second != first && requests.at(300201).mIssued == first);
    repo.dispatch(0, 1);
    assert(worker.asked.size() == 1);
    worker.fail(*old.getVolume());
    const auto stale = worker.mUnavailableQ.front();
    assert(stale.mDemand == first);
    worker.mUnavailableQ.push_back(stale);
    worker.notifyLoadedMeshes();
    assert(!old.missing && !next.missing && !next.getVolume()->missing && repo.isAskedFor(next));
    assert(repo.mPendingRequests.size() == 1 && repo.sLODPending == 1);
    repo.dispatch(0, 1);
    assert(worker.asked.size() == 2 && worker.asked.back().second == second);
    worker.mUnavailableQ.push_back(stale);
    worker.notifyLoadedMeshes();
    assert(requests.at(300201).mIssued == second && !next.missing && !repo.sLODPending);
    LLVolume valid{next.getVolume()->params, 2};
    worker.complete(valid);
    worker.notifyLoadedMeshes();
    assert(next.loaded == 1 && !next.missing && !old.loaded && !requests.count(300201));

    // A canceled result can already have entered the main-thread stream.
    LLVOVolume empty(groupFor(300202, 0));
    LLVolume orphan{empty.getVolume()->params, 2};
    orphan.fill(19);
    assert(repo.add(empty, 2));
    repo.dispatch(0, 1);
    LLFrameTimer::held = true;
    worker.complete(orphan);
    worker.notifyLoadedMeshes();
    assert(worker.mStream.size() == 1);
    repo.remove(empty, 2);
    LLFrameTimer::held = false;
    worker.notifyLoadedMeshes();
    assert(worker.mStream.size() == 0 && !requests.count(300202) && !empty.loaded);
    assert(!empty.getVolume()->publications && !orphan.mMeshFaces && orphan.geometry().front() == 19);

    // A terminal failure must also reclaim an abandoned owner.
    assert(repo.add(empty, 2));
    repo.dispatch(0, 1);
    worker.fail(orphan);
    repo.remove(empty, 2);
    worker.notifyLoadedMeshes();
    assert(!requests.count(300202) && !empty.missing && !empty.getVolume()->missing);

    // The decode finishes after a vacancy and a new registration. Its
    // original generation can still serve the compatible replacement.
    LLVOVolume joined(groupFor(300202, 1));
    assert(repo.add(empty, 2));
    repo.dispatch(0, 1);
    const auto issued = worker.asked.back().second;
    repo.remove(empty, 2);
    assert(requests.at(300202).mVolumes.empty() && requests.at(300202).mIssued == issued);
    assert(repo.add(joined, 2) && repo.demand(300202, 2) != issued);
    worker.complete(orphan);
    assert(worker.mLoadedQ.front().mDemand == issued);
    worker.notifyLoadedMeshes();
    assert(joined.loaded == 1 && !joined.missing && !empty.loaded && !empty.missing);
    assert(!requests.count(300202) && !repo.sLODPending && repo.mPendingRequests.empty());

    // markDead can precede unregistering by many frames. A retained corpse
    // cannot tie the next wearer to an exhausted retry chain.
    LLVOVolume departing(groupFor(300212, 0)), replacement(groupFor(300212, 1));
    assert(repo.add(departing, 2));
    repo.dispatch(0, 1);
    const auto retired = repo.demand(300212, 2);
    departing.dead = true;
    assert(repo.add(replacement, 2) && repo.demand(300212, 2) != retired);
    assert(requests.at(300212).mVolumes.size() == 1 && !repo.isAskedFor(departing));
    worker.mUnavailableQ.emplace_back(departing.getVolume()->params, 2, retired);
    worker.notifyLoadedMeshes();
    assert(!replacement.missing && !replacement.getVolume()->missing);
    assert(repo.isAskedFor(replacement) && repo.sLODPending == 1);
    repo.remove(departing, 2);
    repo.dispatch(0, 1);
    LLVolume ready{replacement.getVolume()->params, 2};
    worker.complete(ready);
    worker.notifyLoadedMeshes();
    assert(!departing.loaded && replacement.loaded == 1 && requests.empty());
    repo.mThread = nullptr;
}

static void liveDestinations()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    LLVOVolume a(groupFor(300203, 0)), b(groupFor(300203, 1)), gone(groupFor(300203, 2));
    assert(repo.add(a, 2) && repo.add(b, 2) && repo.add(gone, 2));
    repo.dispatch(0, 1);
    LLVolume decoded{a.getVolume()->params, 2};
    decoded.fill(23);
    worker.complete(decoded);
    a.change(*groupFor(300203, 3)); // new path on the same mesh
    b.change(*groupFor(300204, 0)); // new mesh
    gone.dead = true;
    worker.notifyLoadedMeshes();
    assert(a.loaded == 1 && a.getVolume()->publications == 1 && !b.loaded && !gone.loaded);
    assert(a.getVolume()->mMeshFaces == decoded.mMeshFaces);
    for (int path = 0; path < 3; ++path) assert(!groupFor(300203, path)->publications);
    assert(!b.getVolume()->publications && !repo.mLoadingMeshes[2].count(300203));

    // The first callback changes all remaining subscriptions. Every original
    // group is published first, but no stale callback may act on a new shape.
    for (bool failed : {false, true})
    {
        const int id = 300205 + failed;
        std::vector<LLVOVolume> peers(4);
        int callbacks = 0;
        for (int i = 0; i < 4; ++i)
        {
            auto& obj = peers[i];
            obj.mVolumep = groupFor(id, i);
            obj.changed = [&]()
            {
                assert(++callbacks == 1);
                for (auto& peer : peers)
                {
                    assert(peer.refs > 0);
                    assert(failed ? peer.getVolume()->missing : peer.getVolume()->isMeshAssetLoaded());
                    if (peer.loaded || peer.missing) continue;
                    const int path = peer.getVolume()->params.path;
                    peer.change(*groupFor(id, path + 4));
                    assert(repo.add(peer, 2));
                }
            };
            assert(repo.add(obj, 2));
        }
        repo.dispatch(0, 1);
        LLVolume data{peers.front().getVolume()->params, 2};
        data.fill(29);
        if (failed) worker.fail(data);
        else worker.complete(data);
        worker.notifyLoadedMeshes();
        assert(callbacks == 1);
        for (int path = 0; path < 4; ++path)
        {
            const auto* target = groupFor(id, path);
            assert(target->publications == !failed);
            assert(failed ? !target->mMeshFaces : target->mMeshFaces == data.mMeshFaces);
            assert(!groupFor(id, path + 4)->publications);
        }
        assert(repo.mLoadingMeshes[2].at(id).mVolumes.size() == 3);
        for (auto& obj : peers)
        {
            obj.changed = nullptr;
            if (obj.loaded || obj.missing) continue;
            assert(repo.isAskedFor(obj) && !obj.getVolume()->missing && !obj.getVolume()->isMeshAssetLoaded());
        }
        repo.dispatch(0, 1);
        data.fill(31);
        worker.complete(data);
        worker.notifyLoadedMeshes();
        assert(!repo.mLoadingMeshes[2].count(id));
        for (const auto& obj : peers)
        {
            assert(obj.loaded + obj.missing == 1);
            const auto* target = obj.getVolume();
            assert(target->publications == obj.loaded);
            assert((target->mMeshFaces == data.mMeshFaces) == (target->params.path >= 4));
        }
    }
    repo.mThread = nullptr;
}

static void destinationBudget()
{
    auto& repo = gMeshRepo;
    auto& log = repo.mDeliveryLog;
    log = {};
    constexpr std::size_t cost = 100000 * 64 + 6;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    LLVOVolume near(groupFor(300207, 0)), far(groupFor(300208, 0)), joined(groupFor(300208, 1));
    LLVOVolume distant(groupFor(300214, 0));
    near.urgency = 10.f;
    far.urgency = 5.f;
    assert(repo.add(near, 2) && repo.add(far, 2) && repo.add(distant, 2));
    repo.dispatch(0, 3);
    LLVolume first{near.getVolume()->params, 2}, second{far.getVolume()->params, 2}, third{distant.getVolume()->params, 2};
    first.vertices = second.vertices = third.vertices = 100000; // ~6.4 MB per decoded piece, 16 MiB per tick
    second.fill(37, 100000 * 64 + 6);
    LLFrameTimer::held = true;
    worker.notifyLoadedMeshes();
    worker.complete(first);
    worker.complete(second);
    worker.complete(third);
    worker.notifyLoadedMeshes();
    assert(worker.mStream.size() == 3);
    assert(log.window.peak == 3 && log.window.left_bytes == cost * 3 && !log.window.served);
    assert(repo.add(joined, 2)); // joins after intake but before the stream is played
    ++LLFrameTimer::count;
    worker.notifyLoadedMeshes();
    // Sharing the second payload must cost exactly one stream admission.
    assert(near.loaded == 1 && far.loaded == 1 && joined.loaded == 1 && !distant.loaded);
    assert(log.pass.results.served == 2 && log.pass.callbacks == 3 && log.pass.after_bytes == cost);
    assert(log.window.peak_bytes == cost * 3 && log.window.served_bytes == cost * 2);
    assert(far.getVolume()->mMeshFaces == second.mMeshFaces && joined.getVolume()->mMeshFaces == second.mMeshFaces);
    assert(worker.mStream.size() == 1);
    worker.notifyLoadedMeshes();
    assert(!distant.loaded);
    LLFrameTimer::held = false;
    LLTimer::now += 2.;
    gFrameIntervalSeconds.seconds = 2.;
    distant.changed = [] { LLTimer::now += 0.002; };
    worker.notifyLoadedMeshes();
    gFrameIntervalSeconds.seconds = 0.05;
    LLTimer::now = 0.;
    const auto& stall = log.window.stall;
    assert(log.window.passes == 1 && stall.interval_us == 2000000 && stall.geometry_us == 2000);
    assert(stall.before == 1 && stall.before_bytes == cost && !stall.after && !stall.after_bytes);
    assert(distant.loaded == 1 && !worker.mStream.size());
    assert(worker.asked.size() == 3 && !repo.sLODPending);

    // The nearest callback removes the middle piece after the stream's
    // initial drop pass. Only the two live destinations spend the budget.
    LLVOVolume a(groupFor(3002111, 0)), b(groupFor(3002112, 0)), c(groupFor(3002113, 0));
    a.urgency = 9.f;
    b.urgency = 6.f;
    c.urgency = 3.f;
    a.changed = [&]() { repo.remove(b, 2); };
    assert(repo.add(a, 2) && repo.add(b, 2) && repo.add(c, 2));
    repo.dispatch(0, 3);
    LLVolume pieces[] = {{a.getVolume()->params, 2}, {b.getVolume()->params, 2}, {c.getVolume()->params, 2}};
    for (auto& piece : pieces)
    {
        piece.vertices = 100000;
        worker.complete(piece);
    }
    const int before = LLViewerStatsRecorder::instance().published;
    worker.notifyLoadedMeshes();
    assert(a.loaded && !b.loaded && c.loaded && !b.getVolume()->publications);
    assert(log.pass.results.discarded_bytes == cost && log.pass.results.bytes == cost * 2);
    assert(log.window.discarded == 1 && log.window.callbacks == 3 && !log.window.left_bytes);
    assert(log.window.stall.interval_us == 2000000 && log.window.stall.callbacks == 1);
    assert(LLViewerStatsRecorder::instance().published == before + 2);
    assert(!worker.mStream.size() && repo.mLoadingMeshes[2].empty());
    repo.mThread = nullptr;
}

// The same header can settle several LODs and paths. Only a missing authored
// level redirects a loaded substitute. A triangle query still needs its exact
// level to be marked, even if no drawable ever selects it.
static void authoredLevels()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    for (int selected : {1, 3})
    {
        const int id = 300220 + selected;
        LLVOVolume placeholder(groupFor(id, 0)), substitute(groupFor(id, 1, 0));
        LLVOVolume resident(groupFor(id, 2, selected)), query(groupFor(id, 3, 0));
        for (auto* object : {&substitute, &resident, &query})
            object->getVolume()->setMeshAssetLoaded(true);
        for (auto* object : {&placeholder, &substitute, &resident})
        {
            object->requested = 2;
            assert(repo.add(*object, 2));
        }
        query.requested = 0;
        assert(query.getLODTriangleCount(2) == 0 && repo.isAskedFor(query));
        repo.dispatch(0, 10);
        assert(worker.asked.size() == 1 && worker.asked.front().first == 2);
        // The header arrived after registration. Exercise the production
        // selector and simulate the two setVolume callbacks asking for it.
        repo.headers[id].mLodSize = {0, selected == 1 ? 1 : 0, 0, 1};
        for (auto* object : {&placeholder, &substitute})
        {
            object->changed = [&, object]()
            {
                if (object->loaded) return;
                const auto& params = object->getVolume()->getParams();
                const auto lod = repo.getActualMeshLOD(params, object->getLOD());
                assert(lod == selected && repo.add(*object, lod));
            };
        }
        worker.fail(*placeholder.getVolume());
        worker.notifyLoadedMeshes();
        assert(placeholder.missing == 1 && substitute.missing == 1 && !resident.missing && !query.missing);
        for (int path = 0; path < 4; ++path) assert(groupFor(id, path)->missing);
        assert(!repo.mLoadingMeshes[2].count(id) && !repo.isAskedFor(query));
        assert(query.getLODTriangleCount(2) == 0 && !repo.isAskedFor(query));
        assert(query.getLODTriangleCount(0) == 1 && !repo.isAskedFor(query));
        repo.dispatch(0, 10);
        assert(worker.asked.size() == 2 && worker.asked.back().first == selected);
        // The header supplied the parameters of an unrelated group.
        LLVolume decoded{query.getVolume()->params, selected};
        decoded.fill(41);
        worker.complete(decoded);
        worker.notifyLoadedMeshes();
        assert(placeholder.loaded == 1 && substitute.loaded == 1 && !resident.loaded && !query.loaded);
        for (int path = 0; path < 4; ++path)
        {
            const auto* target = groupFor(id, path, selected);
            assert(target->publications == (path < 2));
            assert((target->mMeshFaces == decoded.mMeshFaces) == (path < 2));
            assert(!groupFor(id, path)->publications);
        }
        assert(!repo.mLoadingMeshes[selected].count(id) && !repo.sLODPending);
        assert(placeholder.getLODTriangleCount(selected) == 1 && !repo.isAskedFor(placeholder));
        repo.headers.erase(id);
        worker.asked.clear();
    }

    // A genuine failure on an authored level does not displace a loaded lower
    // level or redirect the exact query to a fallback.
    LLVOVolume lower(groupFor(300225, 0, 0));
    lower.requested = 2;
    lower.getVolume()->setMeshAssetLoaded(true);
    repo.headers[300225].mLodSize = {1, 1, 1, 1};
    assert(repo.add(lower, 2));
    repo.dispatch(0, 10);
    worker.fail(*groupFor(300225, 0));
    worker.notifyLoadedMeshes();
    assert(!lower.loaded && !lower.missing && lower.getVolume()->isMeshAssetLoaded());
    assert(groupFor(300225, 0)->missing && lower.getLODTriangleCount(2) == 0);
    assert(!repo.isAskedFor(lower) && !repo.sLODPending);
    repo.headers.erase(300225);
    repo.mThread = nullptr;
}

static void geometryShutdown()
{
    auto& repo = gMeshRepo;
    repo.mThread = new LLMeshRepoThread;
    LLVOVolume first(groupFor(300209, 0)), second(groupFor(300210, 0)), third(groupFor(300211, 0));
    assert(repo.add(first, 2) && repo.add(second, 2));
    repo.dispatch(0, 2);
    repo.remove(first, 2);
    assert(repo.add(third, 2));
    assert(repo.add(second, -1) && repo.add(third, -1));
    repo.mSkinInFlight.emplace(second.getMeshID(), repo.demand(second.getMeshID(), -1));
    repo.mThread->retryLOD(second.getVolume()->params, 2, RequestStats(repo.demand(second.getMeshID(), 2)));
    assert(repo.sLODProcessing == 1);
    assert(repo.sLODPending == 1 && repo.mLoadingMeshes[2].size() == 3);
    repo.finishWorker();
    assert(!repo.mThread && !repo.sLODPending && repo.mPendingRequests.empty());
    assert(!repo.sLODProcessing && repo.mLoadingSkins.empty() && repo.mSkinInFlight.empty());
    assert(repo.mLoadingMeshes[2].empty() && !repo.isAskedFor(second) && !repo.isAskedFor(third));
}

// A crowd arrives in one go: one share per frame, person by person, the nearest first, and nobody is left out.
static void stream()
{
    auto& repo = gMeshRepo;
    repo.mDeliveryLog = {};
    LLMeshRepoThread worker;
    constexpr int PEOPLE = 60, PIECES = 4; // 2 MB a piece, 8 MB a person: two people a frame
    std::vector<LLVolume> meshes(PEOPLE * PIECES);
    std::vector<LLVOVolume> crowd(PEOPLE * PIECES);
    for (int i = 0; i < PEOPLE * PIECES; ++i)
    {
        meshes[i].params.id = 200000 + i;
        meshes[i].vertices = 32000;
        crowd[i].mVolumep = &meshes[i];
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
    const auto& pass = repo.mDeliveryLog.pass;
    assert(pass.results.discarded_bytes == 3 * (60000 * 64 + 6));
    assert(pass.before == 8 && pass.after_bytes == 3 * (60000 * 64 + 6));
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
    repo.mDeliveryLog = {};
    LLMeshRepoThread worker;
    std::vector<LLVolume> meshes(1000);
    LLVolume other{{9}};
    std::vector<LLVOVolume> crowd(10000);
    for (unsigned i = 0; i < meshes.size(); ++i) meshes[i].params.id = 1000 + i;
    for (unsigned i = 0; i < crowd.size(); ++i)
    {
        crowd[i].mVolumep = &meshes[i % meshes.size()];
        assert(repo.add(crowd[i]) && !repo.add(crowd[i]));
    }
    crowd[1].dead = true; // still registered
    crowd[2].change(other);
    for (auto& mesh : meshes) worker.complete(mesh);
    worker.complete(meshes[0]); // a duplicate must not publish the same result twice
    LLModel::Decomposition data;
    worker.mDecompositionQ.push_back(&data);
    worker.mPhysicsQ.push_back(&data);
    worker.notifyLoadedMeshes();
    for (unsigned i = 0; i < crowd.size(); ++i) assert(crowd[i].loaded == (i == 1 || i == 2 ? 0 : 1));
    const auto& sample = repo.mDeliveryLog.window;
    assert(sample.callbacks == 9998 && sample.served == 1000 && sample.discarded == 1 && !sample.left_bytes);
    assert(LLPrimitive::getVolumeManager()->refVolume(meshes[0].params, 3)->publications == 1);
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
        askers[i].mVolumep = &more[i];
    }
    unsigned next = 0;
    for (auto& obj : crowd)
    {
        obj.mVolumep = &mesh;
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
    mesh.setMeshAssetLoaded(false);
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
    low.setMeshAssetLoaded(true);
    LLVOVolume object(&low);
    LLMeshSkinInfo skin{41};
    assert(repo.add(object, -1));
    worker.completeSkin(skin);
    worker.notifyLoadedMeshes();
    assert(repo.mDeliveryLog.pass.skins == 1 && !repo.mDeliveryLog.pass.callbacks);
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
    worker.completeSkin(skin);
    worker.notifyLoadedMeshes();
    assert(second.skins == 1 && !repo.isAskedFor(second));

    // The skin comes after its worn mesh was given up: the mesh is asked for again.
    LLVolume lost{{72}}, there{{72}};
    lost.missing = true;
    there.setMeshAssetLoaded(true);
    LLMeshSkinInfo late{72};
    LLVOVolume bare(&lost), dressed(&there), inworld(&lost);
    inworld.worn = false;
    assert(repo.add(bare, -1) && repo.add(dressed, -1) && repo.add(inworld, -1));
    worker.completeSkin(late);
    worker.notifyLoadedMeshes();
    assert(bare.skins == 1 && dressed.skins == 1 && inworld.skins == 1);
    assert(bare.retried == 1 && !dressed.retried && !inworld.retried);

    // The wanted level fails for good while a lower one is shown: the wearer is not held for it.
    Wearer wearer;
    auto* low = LLPrimitive::getVolumeManager()->refVolume({73}, 0);
    auto* high = LLPrimitive::getVolumeManager()->refVolume({73}, 3);
    low->setMeshAssetLoaded(true);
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
    body.mVolumep = high;
    assert(wearer.inspect(body).failed == 1 && !wearer.inspect(body).waiting); // nothing at all to show
    high->setMeshAssetLoaded(true);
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

// The repository thread can find cache hits faster than the pool decodes.
// Bound posted work without using up the HTTP slots for disk reads.
static void cachedAdmission()
{
    auto& repo = gMeshRepo;
    CachedJobs pool;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    worker.mMeshThreadPool = &pool;
    constexpr int limit = 80, ticks = 12, count = limit * ticks, compressed = 4096;
    std::vector<LLVolume> results(count);
    std::vector<LLVOVolume> owners(count), replacements(count);
    for (int i = 0; i < count; ++i)
    {
        const int id = 910000 + i;
        auto* target = groupFor(id, 0, 3);
        results[i].params = target->params;
        results[i].vertices = 16383; // just under 1 MiB of estimated work
        owners[i].mVolumep = target;
        replacements[i].mVolumep = target;
        pool.decoded.emplace(id, &results[i]);
        assert(repo.add(owners[i]));
    }

    // At the same limit, outstanding HTTP operations withhold every slot.
    worker.levels = limit;
    repo.dispatch(repo.activeCount(), limit);
    assert(worker.asked.empty());
    worker.levels = 0;
    auto admit = [&]
    {
        repo.dispatch(repo.activeCount(), limit);
        assert(worker.mLODReqQ.size() <= limit);
        while (!worker.mLODReqQ.empty())
        {
            auto req = worker.mLODReqQ.front();
            worker.mLODReqQ.pop();
            --repo.sLODProcessing;
            if (worker.retainLOD(req)) assert(worker.cachedLOD(req, compressed));
        }
    };
    for (int tick = 0; tick < ticks; ++tick)
    {
        worker.notifyLoadedMeshes();
        admit();
    }
    const auto held = pool.jobs.size();
    const auto parked = worker.mCachedLODs.size();
    assert(held == 64 && pool.bytes == held * compressed && held + parked == count);
    const auto visible = repo.activeCount();
    assert(!visible && !repo.sLODProcessing && !repo.sLODPending);

    // One third departed, another third acquired a new subscriber after
    // dispatch. A late successful decode still serves that replacement.
    for (int i = 0; i < count; ++i)
    {
        if (i % 3 != 0) repo.remove(owners[i]);
        if (i % 3 == 2) assert(repo.add(replacements[i]));
    }
    int passes = 0;
    while (!repo.mLoadingMeshes[3].empty() || !repo.mPendingRequests.empty())
    {
        assert(++passes <= count);
        while (!pool.jobs.empty())
        {
            pool.run();
            worker.refillCachedLODs();
            assert(pool.jobs.size() <= held && pool.bytes == pool.jobs.size() * compressed);
        }
        assert(!pool.bytes && worker.mCachedLODs.empty());
        worker.notifyLoadedMeshes();
        admit();
    }
    for (int i = 0; i < count; ++i)
    {
        assert(owners[i].loaded == (i % 3 == 0) && !owners[i].missing);
        assert(replacements[i].loaded == (i % 3 == 2) && !replacements[i].missing);
    }
    assert(worker.mLoadedQ.empty() && !worker.mStream.size() && pool.jobs.empty() && !pool.bytes);
    assert(!repo.sLODProcessing && !repo.sLODPending && !repo.activeCount());
    assert(pool.decodes >= 640 && pool.decodes <= 640 + held);
    std::printf("cache admission limit=%d ticks=%d held=%zu parked=%zu counted=%d input_bytes=%zu decodes=%zu "
                "delivered=%d replaced=%d withdrawn=%d drain_passes=%d\n",
                limit, ticks, held, parked, visible, held * compressed, pool.decodes,
                2 * count / 3, count / 3, count / 3, passes);

    // A bad cached payload returns its original request for fallback.
    // A rejected post must decode inline without a second subscriber.
    pool.valid = false;
    assert(repo.add(owners[0]));
    const auto demand = repo.demand(910000);
    admit();
    pool.run();
    assert(!pool.bytes && worker.withdrawn.size() == 1 && worker.mLODReqQ.size() == 1);
    assert(worker.mLODReqQ.front().mDemand == demand && !worker.mLODReqQ.front().getRetries());
    pool.valid = true;
    pool.accept = false;
    admit();
    assert(!pool.bytes && pool.jobs.empty() && worker.mLoadedQ.size() == 1);
    worker.notifyLoadedMeshes();
    assert(owners[0].loaded == 2 && !repo.isAskedFor(owners[0]) && !repo.activeCount());

    // Unlike a successful decode, an obsolete failure cannot be inherited
    // by the new owner. Its original token must be retired on dequeue.
    pool.accept = true;
    pool.valid = false;
    assert(repo.add(owners[0]));
    admit();
    const auto obsolete = repo.demand(910000);
    repo.remove(owners[0]);
    assert(repo.add(replacements[0]));
    const auto current = repo.demand(910000);
    assert(current != obsolete);
    pool.run();
    assert(worker.mLODReqQ.size() == 1 && worker.mLODReqQ.front().mDemand == obsolete);
    admit();
    assert(pool.jobs.empty() && worker.mUnavailableQ.size() == 1);
    worker.notifyLoadedMeshes();
    assert(repo.sLODPending == 1 && repo.demand(910000) == current);
    pool.valid = true;
    admit();
    assert(worker.asked.back().second == current && pool.jobs.size() == 1);
    pool.run();
    worker.notifyLoadedMeshes();
    assert(!replacements[0].missing && replacements[0].loaded == 1 && owners[0].loaded == 2);
    assert(!pool.bytes && repo.mLoadingMeshes[3].empty() && !repo.activeCount());
    repo.mThread = nullptr;
    repo.mDeliveryLog = {};
}

// Hold a full byte budget, then a single oversized read. A small job
// behind either may not pass the head. No frame signal assists the wake.
static void cachedPressure()
{
    using Budget = LLMeshRepoThread::CacheReads;
    constexpr int full = Budget::max_bytes, large = full + 1, small = 64;
    const auto forever = RequestStats::Clock::time_point::max();
    auto& repo = gMeshRepo;
    CachedJobs pool;
    repo.mThread = new LLMeshRepoThread;
    auto& worker = *repo.mThread;
    worker.mMeshThreadPool = &pool;
    constexpr int first = 8, count = first + 2 * Budget::max_jobs + 1;
    std::vector<LLVolume> results(count);
    std::vector<LLVOVolume> owners(count);
    auto take = [&]
    {
        assert(worker.mLODReqQ.size() == 1 && repo.sLODProcessing == 1);
        auto req = worker.mLODReqQ.front();
        worker.mLODReqQ.pop();
        --repo.sLODProcessing;
        assert(worker.retainLOD(req));
        return req;
    };
    auto submit = [&](int i, int bytes)
    {
        const int id = 920000 + i;
        owners[i].mVolumep = groupFor(id, 0, 3);
        results[i].params = owners[i].getVolume()->params;
        pool.decoded.emplace(id, &results[i]);
        assert(repo.add(owners[i]));
        repo.dispatch(repo.activeCount(), 80);
        assert(worker.cachedLOD(take(), bytes));
    };
    submit(0, full / 2);
    submit(1, full / 2);
    submit(2, large);
    submit(3, small);
    submit(4, small);
    assert(pool.jobs.size() == 2 && pool.bytes == full && worker.mCachedLODs.size() == 3);
    std::swap(pool.jobs.front(), pool.jobs.back());
    pool.run();
    worker.refillCachedLODs();
    assert(pool.jobs.size() == 1 && pool.bytes == full / 2 && worker.mCachedLODs.size() == 3);
    pool.run();
    assert(worker.mWake.wait(forever));
    worker.levels = 80; // HTTP full does not block a committed cache hit
    worker.refillCachedLODs();
    worker.levels = 0;
    assert(pool.jobs.size() == 1 && pool.bytes == large && worker.mCachedLODs.size() == 2);
    pool.run();
    assert(worker.mWake.wait(forever));
    repo.remove(owners[3]);
    const auto generation = repo.demand(920004);
    pool.readable = false; // a block was withdrawn while it waited
    worker.refillCachedLODs();
    assert(worker.mCachedLODs.empty() && !pool.bytes && pool.decodes == 3);
    assert(worker.mUnavailableQ.size() == 1 && pool.jobs.empty());
    auto retry = take();
    assert(retry.mDemand == generation && !retry.getRetries());
    pool.readable = true;
    pool.accept = false;
    pool.valid = false;
    assert(!worker.cachedLOD(retry, full)); // inline failure returns to the ordinary HTTP fallback
    assert(!pool.bytes && worker.withdrawn.size() == 1 && worker.mLODReqQ.empty());
    pool.valid = true;
    assert(worker.cachedLOD(retry, full) && !pool.bytes && !worker.mCachedLODs.size());
    worker.notifyLoadedMeshes();
    for (int i = 0; i != 5; ++i)
        assert(owners[i].loaded == (i != 3) && !owners[i].missing && !repo.isAskedFor(owners[i]));

    // A withdrawn backlog yields to other work and requests its next pass
    // even when no more decoders or frames remain to wake the repository.
    pool.accept = true;
    submit(first, full);
    for (int i = first + 1; i < count; ++i)
    {
        submit(i, small);
        repo.remove(owners[i]);
    }
    pool.run();
    assert(worker.mWake.wait(forever));
    worker.serviceLODs();
    assert(worker.mCachedLODs.size() == Budget::max_jobs && pool.jobs.empty());
    assert(worker.mWake.wait(forever));
    worker.serviceLODs();
    assert(worker.mCachedLODs.empty() && worker.mUnavailableQ.size() == 2 * Budget::max_jobs);
    worker.notifyLoadedMeshes();
    assert(owners[first].loaded == 1 && repo.mLoadingMeshes[3].empty());

    // Shutdown drains or discards posted work before destroying the thread.
    // No retry, decode or further read, even if an extra callable copy lives.
    submit(5, full / 2);
    submit(6, full / 2);
    submit(7, large);
    const auto done = pool.decodes;
    worker.mWake.stop();
    auto copy = pool.jobs.front();
    pool.run();
    pool.jobs.clear();
    assert(!worker.mCacheReads.reserve(large));
    copy = {};
    assert(worker.mCacheReads.reserve(large));
    worker.mCacheReads.release(large, worker.mWake);
    worker.refillCachedLODs();
    assert(worker.mCachedLODs.size() == 1 && pool.decodes == done && worker.mLoadedQ.empty());
    assert(worker.mLODReqQ.empty() && worker.mUnavailableQ.empty());
    repo.finishWorker();
    assert(!repo.mThread && !repo.sLODProcessing && !repo.sLODPending && repo.mLoadingMeshes[3].empty());
    repo.mDeliveryLog = {};
    std::puts("PASS cached LOD byte limit, oversized FIFO, withdrawal, fallback, rejection and shutdown");
}

// Fast completions can return all credits before the next read. Exercise
// the actual repository loop, including the final HTTP request in the pass.
static void cachePassFairness(bool held)
{
    auto& repo = gMeshRepo;
    const auto forever = RequestStats::Clock::time_point::max();
    constexpr int n = 144, budget = LLMeshRepoThread::CacheReads::max_jobs;
    CachedJobs pool;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    worker.mMeshThreadPool = &pool;
    pool.accept = held; // hold all posted jobs, or finish each rejected post inline
    std::vector<LLVolume> results(n);
    std::vector<LLVOVolume> owners(n);
    auto enqueue = [&](int i)
    {
        const int id = 930000 + i;
        owners[i].mVolumep = groupFor(id, 0, 3);
        results[i].params = owners[i].getVolume()->params;
        pool.decoded.emplace(id, &results[i]);
        assert(repo.add(owners[i]));
        repo.dispatch(0, 1);
    };
    const int full = LLMeshRepoThread::CacheReads::max_bytes;
    assert(worker.mCacheReads.reserve(full));
    for (int i = 0; i != budget; ++i) enqueue(i);
    worker.serviceLODs();
    assert(!pool.decodes && worker.mCachedLODs.size() == budget);
    worker.serviceLODs(); // still blocked, no finished job to refill
    const auto deadline = RequestStats::Clock::now() + std::chrono::milliseconds(5);
    assert(worker.mWake.wait(deadline) && RequestStats::Clock::now() >= deadline);
    worker.mCacheReads.release(full, worker.mWake);
    assert(worker.mWake.wait(forever));
    for (int i = budget; i != n; ++i) enqueue(i);
    worker.httpID = owners.back().getMeshID();
    const auto http = worker.mLODReqQ.back();
    worker.serviceLODs();
    if (held)
    {
        assert(pool.jobs.size() == budget && !pool.decodes);
        const auto limit = RequestStats::Clock::now() + std::chrono::milliseconds(5);
        assert(worker.mWake.wait(limit) && RequestStats::Clock::now() >= limit);
        while (!pool.jobs.empty()) pool.run();
        pool.accept = false;
    }
    assert(pool.decodes == budget && !pool.bytes && worker.mCachedLODs.size() == n - 1 - budget);
    assert(worker.httpRequests == 1 && worker.mLODReqQ.empty() && !repo.sLODProcessing);
    assert(worker.mWake.wait(forever));
    worker.serviceLODs();
    assert(pool.decodes == 2 * budget && worker.mCachedLODs.size() == n - 1 - 2 * budget);
    assert(worker.mWake.wait(forever));
    worker.serviceLODs();
    assert(worker.mCachedLODs.empty() && pool.decodes == n - 1 && worker.httpRequests == 1);
    worker.failLOD(http.mMeshParams, http.mLOD, http, false);
    worker.notifyLoadedMeshes();
    for (int i = 0; i < n - 1; ++i) assert(owners[i].loaded == 1 && !owners[i].missing);
    assert(!owners.back().loaded && repo.mLoadingMeshes[3].empty());
    repo.mThread = nullptr;
    repo.mDeliveryLog = {};
}

// Race the producer's failed reservation with both workers returning bytes.
// A lost completion hangs the producer and trips the outer test timeout.
static void concurrentCacheReads()
{
    using Budget = LLMeshRepoThread::CacheReads;
    Budget budget;
    MeshRepoWake wake;
    std::mutex mutex;
    std::condition_variable changed;
    std::queue<int> jobs;
    int bytes = 0, completed = 0;
    bool stop = false;
    auto consume = [&]
    {
        for (;;)
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return stop || !jobs.empty(); });
            if (jobs.empty()) return;
            const auto size = jobs.front();
            jobs.pop();
            bytes -= size;
            ++completed;
            lock.unlock();
            budget.release(size, wake);
        }
    };
    std::thread a(consume), b(consume);
    constexpr int count = 16384;
    for (int i = 0; i < count; ++i)
    {
        const int size = i % 127 == 0 ? 0x7fffffff : (i % 5 == 0 ? Budget::max_bytes / 3 : 1);
        while (!budget.reserve(size)) assert(wake.wait(RequestStats::Clock::time_point::max()));
        {
            std::lock_guard lock(mutex);
            assert(jobs.size() < Budget::max_jobs && (jobs.empty() || size <= Budget::max_bytes - bytes));
            jobs.push(size);
            bytes += size;
        }
        changed.notify_one();
    }
    {
        std::lock_guard lock(mutex);
        stop = true;
    }
    changed.notify_all();
    a.join();
    b.join();
    assert(completed == count && jobs.empty() && !bytes && budget.reserve(Budget::max_bytes));
    budget.release(Budget::max_bytes, wake);
    std::puts("PASS two decoders returning credits across 16384 synchronous and racing reservations");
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
        crowd[i].mVolumep = &meshes[i];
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
        obj.mVolumep = &one;
        assert(repo.add(obj, -1));
    }
    repo.dispatch(0, 1);
    auto shared = take();
    worker.header = false;
    assert(worker.serviceSkin(shared, next) && !shared.getRetries() && !worker.fetches);
    assert(next == shared.mHeaderDeadline && next != RequestStats::Clock::time_point::max());
    worker.mPendingLOD[801].add(3, 1, one.params);
    assert(worker.serviceSkin(shared, next) && !shared.getRetries() && !worker.fetches);
    worker.header = true;
    worker.mPendingLOD.erase(801);
    worker.skinFromHeader(801, bytes, 1, 1, 1); // too short, keep the parked request
    assert(worker.mSkinRequests.empty() && !worker.decodes);
    assert(!worker.serviceSkin(shared, next) && worker.fetches == 1);
    assert(!worker.serviceSkin(shared, next) && worker.fetches == 1);
    repo.remove(crowd.front(), -1);
    LLMeshSkinInfo ready{801};
    worker.completeSkin(ready);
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
    assert(worker.withdrawn == std::vector<int>{LLModel::NUM_LODS});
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
    worker.completeSkin(late);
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
    assert(!worker.serviceSkin(orphan, next) && worker.mGaveUp.empty() && worker.fetches == 5);
    worker.notifyLoadedMeshes();
    assert(worker.mGaveUp.at(807) == LLMeshRetry::GAVE_UP_SKIN);
    assert(noGeometry.missing == 1 && repo.mSkinInFlight.empty());
    repo.mThread = nullptr;
}

// Exercise the real queue ownership checks, handler destruction and handoff.
static void requestOwners()
{
    auto& repo = gMeshRepo;
    LLMeshRepoThread worker;
    repo.mThread = &worker;
    repo.dispatch(0, 100);
    worker.asked.clear();
    const auto processing = repo.sLODProcessing;
    auto takeLOD = [&]()
    {
        assert(!worker.mLODReqQ.empty());
        auto req = worker.mLODReqQ.front();
        worker.mLODReqQ.pop();
        --repo.sLODProcessing;
        return req;
    };
    auto takeHeader = [&]()
    {
        assert(!worker.mHeaderReqQ.empty());
        auto req = worker.mHeaderReqQ.front();
        worker.mHeaderReqQ.pop();
        return req;
    };
    auto exhaust = [](RequestStats stats)
    {
        while (stats.canRetry()) stats.updateTime();
        assert(stats.getRetries() == LLMeshRetry::MAX_REASKS);
        return stats;
    };
    LLVOVolume dead(groupFor(301000, 0));
    assert(repo.add(dead, 2));
    dead.dead = true;
    repo.dispatch(0, 1);
    assert(worker.asked.empty() && !repo.isAskedFor(dead) && !repo.sLODPending);

    // Two levels and a skin share a single header. Losing the first
    // subscriber must not strand the other two or restore a spent retry.
    constexpr int id = 301001;
    worker.header = false;
    LLVOVolume high(groupFor(id, 0, 3)), low(groupFor(id, 1, 2)), fresh(groupFor(id, 2, 3));
    const auto params = high.getVolume()->params;
    auto mirrored = low.getVolume()->params;
    mirrored.type |= LL_SCULPT_FLAG_MIRROR;
    assert(repo.add(high, 3) && repo.add(low, 2) && repo.add(low, -1));
    repo.dispatch(0, 3);
    worker.loadMeshLOD(id, params, 3, repo.demand(id, 3));
    worker.loadMeshLOD(id, mirrored, 2, repo.demand(id, 2));
    auto original = takeHeader();
    assert(original.mDemand == repo.demand(id, 3) && worker.mHeaderReqQ.empty());
    assert(worker.mPendingLOD.at(id).skin == repo.demand(id, -1));
    auto skin = worker.mSkinRequests.front();
    worker.mSkinRequests.pop_front();
    auto wake = RequestStats::Clock::time_point::max();
    assert(worker.serviceSkin(skin, wake));
    repo.remove(high, 3);
    assert(worker.retainHeader(params, original.mDemand, false));
    {
        ++worker.headers;
        LLMeshHeaderHandler canceled{params, original};
    }
    auto reask = takeHeader();
    assert(!worker.headers && reask.mDemand == original.mDemand && reask.getRetries() == 1);
    repo.remove(low, 2);
    assert(worker.retainHeader(params, reask.mDemand, false)); // the skin alone remains
    assert(worker.requestPhysicsHeader(id) && worker.requestPhysicsHeader(id));
    auto physics = takeHeader();
    assert(physics.mPhysicsOnly && worker.mHeaderReqQ.empty());
    repo.remove(low, -1);
    assert(repo.add(fresh, 3) && repo.add(fresh, -1));
    assert(!worker.retainHeader(params, reask.mDemand, false) && worker.mPendingLOD.empty());
    assert(worker.mPhysicsHeaderWait.count(id)); // the independent physics request still owns its wait
    worker.notifyLoadedMeshes();
    assert(!fresh.missing && repo.sLODPending == 1 && worker.mGaveUp.empty());
    repo.dispatch(0, 2);
    worker.loadMeshLOD(id, params, 3, repo.demand(id, 3));
    auto replacement = takeHeader();
    assert(replacement.mDemand != original.mDemand && !replacement.getRetries());
    assert(worker.retainHeader(params, replacement.mDemand, false));

    // Neither an old permanent error nor an exhausted retry can install a
    // stub, change the give-up record, steal a skin or release this header.
    worker.headerFailed(params, true, original, false);
    worker.headerFailed(params, false, exhaust(reask), false);
    assert(worker.mPendingLOD.at(id).owner == replacement.mDemand && !worker.mMeshHeader.count(id));
    assert(worker.mGaveUp.empty() && worker.mUnavailableQ.empty() && worker.mSkinUnavailableQ.empty());
    assert(repo.mSkinInFlight.empty() && worker.mHeaderReqQ.empty());
    worker.headerFailed(params, false, physics, true);
    auto physicsRetry = takeHeader();
    assert(physicsRetry.mPhysicsOnly && physicsRetry.getRetries() == 1 && worker.mPendingLOD.count(id));
    worker.header = true; // a physics request answered first
    worker.mPhysicsHeaderWait.erase(id);
    assert(!worker.retainHeader(params, physicsRetry.mDemand, true) && worker.mPendingLOD.count(id));
    worker.headerFailed(params, false, original, false);
    assert(worker.mLODReqQ.empty());
    worker.headerFailed(params, false, replacement, false);
    assert(worker.mPendingLOD.empty());
    auto lod = takeLOD();
    assert(lod.mDemand == replacement.mDemand && worker.retainLOD(lod));
    {
        ++worker.levels;
        LLMeshLODHandler canceled{params, lod, 3};
    }
    auto delayed = takeLOD();
    assert(!worker.levels && delayed.mDemand == lod.mDemand && delayed.getRetries() == 1);
    worker.retryLOD(params, 3, delayed); // invalid cached bytes
    auto fallback = takeLOD();
    assert(fallback.getRetries() == delayed.getRetries() && fallback.mDemand == lod.mDemand);
    repo.remove(fresh, 3);
    assert(repo.add(high, 3) && !worker.retainLOD(fallback));
    worker.notifyLoadedMeshes();
    assert(repo.sLODPending == 1 && !high.missing);
    repo.dispatch(0, 1);
    auto current = RequestStats(repo.demand(id, 3));
    assert(current.mDemand != fallback.mDemand);
    worker.failLOD(params, 3, fallback, true);
    worker.notifyLoadedMeshes();
    assert(!high.missing && repo.isAskedFor(high) && worker.mGaveUp.empty());

    // A buffered success from a different owner cannot consume or delay the
    // current request. A buffered success of this owner wins over its failure.
    LLVolume stale{params, 3}, ready{params, 3};
    LLFrameTimer::held = true;
    worker.mStreamFrame = LLFrameTimer::count;
    worker.mLoadedQ.emplace_back(&stale, params, 3, fallback.mDemand);
    worker.failLOD(params, 3, current, true);
    worker.notifyLoadedMeshes();
    assert(high.missing == 1 && !high.loaded && worker.mHeldUnavailable.empty());
    assert(worker.mGaveUp.at(id) == LLMeshRetry::gaveUpLod(3));
    assert(repo.add(high, 3));
    repo.dispatch(0, 1);
    current = RequestStats(repo.demand(id, 3));
    worker.mLoadedQ.emplace_back(&ready, params, 3, current.mDemand);
    worker.failLOD(params, 3, current, false);
    worker.notifyLoadedMeshes();
    assert(!high.loaded && worker.mHeldUnavailable.size() == 1);
    LLFrameTimer::held = false;
    worker.notifyLoadedMeshes();
    assert(high.loaded == 1 && high.missing == 1 && worker.mHeldUnavailable.empty());
    assert(!worker.mStream.size() && high.getVolume()->sharesMeshFaces(&ready));
    assert(worker.mGaveUp.at(id) == LLMeshRetry::gaveUpLod(3)); // the superseded final error did not clear it

    // A canceled skin request must relinquish the slot. A late successful
    // decode or terminal failure must not dislodge the next owner.
    auto first = worker.mSkinRequests.front();
    worker.mSkinRequests.pop_front();
    assert(!worker.serviceSkin(first, wake));
    {
        ++worker.skins;
        LLMeshSkinInfoHandler canceled{id, first};
    }
    assert(!worker.skins && worker.mSkinRequests.size() == 1 && repo.mSkinInFlight.empty());
    auto retry = worker.mSkinRequests.front();
    worker.mSkinRequests.pop_front();
    assert(retry.getRetries() == 1 && retry.mDemand == first.mDemand);
    repo.remove(fresh, -1);
    assert(repo.add(high, -1));
    repo.dispatch(0, 1);
    assert(!worker.serviceSkin(retry, wake));
    auto last = worker.mSkinRequests.front();
    worker.mSkinRequests.pop_front();
    assert(!worker.serviceSkin(last, wake) && last.mDemand != retry.mDemand);
    LLMeshSkinInfo oldSkin{id};
    worker.mSkinInfoQ.push_back({&oldSkin, retry.mDemand});
    worker.failSkin(id, retry, true);
    worker.notifyLoadedMeshes();
    assert(!high.skins && !repo.mSkinMap.count(id) && repo.mSkinInFlight.at(id) == last.mDemand);
    assert(worker.mGaveUp.at(id) == LLMeshRetry::gaveUpLod(3));
    {
        ++worker.skins;
        LLMeshSkinInfoHandler terminal{id, exhaust(last)};
    }
    worker.notifyLoadedMeshes();
    assert(!worker.skins && worker.mSkinRequests.empty() && repo.mSkinInFlight.empty());
    assert(high.missing == 2 && !repo.isAskedFor(high));
    assert(worker.mGaveUp.at(id) == (LLMeshRetry::GAVE_UP_SKIN | LLMeshRetry::gaveUpLod(3)));
    assert(repo.sLODProcessing == processing && !repo.sLODPending);

    worker.mWake.stop();
    {
        ++worker.headers;
        ++worker.levels;
        ++worker.skins;
        LLMeshHeaderHandler header{params, replacement};
        LLMeshLODHandler level{params, current, 3};
        LLMeshSkinInfoHandler binding{id, last};
    }
    assert(!worker.headers && !worker.levels && !worker.skins);
    assert(worker.mHeaderReqQ.empty() && worker.mLODReqQ.empty() && worker.mSkinRequests.empty());
    assert(worker.mUnavailableQ.empty() && worker.mSkinUnavailableQ.empty());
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

static void deliveryLog()
{
    llmeshstream::DeliveryLog log;
    unsigned reports = 0;
    auto report = [&](unsigned second, const llmeshstream::DeliveryWindow& window)
    {
        assert(second == ++reports && window.passes == 1);
        std::ostringstream line;
        line << window;
        assert(line.str().find(" pass_bytes=33554432 ") != std::string::npos);
        assert(line.str().size() < 1024);
    };
    log.begin(0., false, report);
    assert(!log.recording && !log.second);
    for (unsigned i = 0; i < 181; ++i)
    {
        log.begin(17. + i, true, report);
        if (i == 180) break;
        assert(log.recording);
        log.pass.before = 1;
        log.pass.before_bytes = log.pass.results.bytes = 32 * 1024 * 1024;
        log.pass.results.served = 1;
        log.finish();
    }
    assert(reports == 180 && !log.recording);
    log.begin(1024., true, report);
    assert(reports == 180 && !log.recording);
    log = {};
    log.begin(4., true, report);
    log.finish();
    log.begin(26., false, [&](unsigned second, const auto&) { assert(second == 1); ++reports; });
    assert(reports == 181 && !log.recording && log.second == 23);
    std::puts("PASS mesh delivery diagnostic, queue balance, callback cancellation, skin fan-out, stalls and 180-second bound");
}

int main()
{
    cachedAdmission();
    cachedPressure();
    cachePassFairness(false);
    cachePassFairness(true);
    concurrentCacheReads();
    for (int groups : {1, 2, 4})
        for (bool reverse : {false, true})
            for (bool failed : {false, true})
                sharedDestinations(groups, failed, reverse);
    textureExtentReuse();
    partialReload();
    replacements();
    geometryOwnership();
    liveDestinations();
    destinationBudget();
    authoredLevels();
    departurePriority();
    headerSubscribers();
    freshHeaderOwner();
    deferredReplacement();
    std::puts("PASS pending mesh/skin priority, inline and indexed LOD ownership, fresh vacancies and retry isolation");
    queuedOrientations();
    for (bool reverse : {false, true})
    {
        mixedTargets(reverse);
        sculptModifiers(reverse);
    }
    for (bool dispatched : {true, false}) staleOrientation(dispatched);
    manySubscribers();
    geometryShutdown();
    std::puts("PASS shared geometry, sculpt modifiers, reload and last release, current groups, stale ownership, authored LODs, exact queries, byte budget and shutdown");
    stream();
    intake();
    askAgain();
    lodAndSkin();
    failureGenerations();
    asked();
    leaving();
    dispatch();
    skinJobs();
    requestOwners();
    std::puts("PASS shared header, retry ownership, stale skin and geometry, deferred failures, cancellation and shutdown");
    workerWake();
    deliveryLog();
    std::puts("PASS skin ownership, cancellation, retry, delivery, wake and shutdown");
    std::puts("PASS mesh delivery: a share per frame, the nearest first, asking again while told, failures of old requests, skin, the wearer's gate, leaving, order of dispatch");
}
