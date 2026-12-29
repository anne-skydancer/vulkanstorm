/**
 * @file llmeshrepository.h
 * @brief Client-side repository of mesh assets.
 *
 * $LicenseInfo:firstyear=2001&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010-2013, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#ifndef LL_MESH_REPOSITORY_H
#define LL_MESH_REPOSITORY_H

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <boost/unordered/unordered_flat_set.hpp>
#include "llassettype.h"
#include "llmeshstream.h"
#include "llmeshdeliverylog.h"
#include "llmodel.h"
#include "lluuid.h"
#include "llviewertexture.h"
#include "llvolume.h"
#include "lldeadmantimer.h"
#include "httpcommon.h"
#include "httprequest.h"
#include "httpoptions.h"
#include "httpheaders.h"
#include "httphandler.h"
#include "llthread.h"

#define LLCONVEXDECOMPINTER_STATIC 1

#include "llconvexdecomposition.h"
#include "lluploadfloaterobservers.h"

class LLVOVolume;
class LLMutex;
class LLCondition;
class LLMeshRepository;

typedef enum e_mesh_processing_result_enum
{
    MESH_OK = 0,
    MESH_NO_DATA = 1,
    MESH_OUT_OF_MEMORY,
    MESH_HTTP_REQUEST_FAILED,
    MESH_PARSE_FAILURE,
    MESH_INVALID,
    MESH_UNKNOWN
} EMeshProcessingResult;

typedef enum e_mesh_request_type_enum
{
    MESH_REQUEST_HEADER,
    MESH_REQUEST_LOD,
    MESH_REQUEST_SKIN,
    MESH_REQUEST_DECOMPOSITION,
    MESH_REQUEST_PHYSICS,
    MESH_REQUEST_UKNOWN
} EMeshRequestType;

class LLMeshUploadData
{
public:
    LLPointer<LLModel> mBaseModel;
    LLPointer<LLModel> mModel[5];
    LLUUID mUUID;
    U32 mRetries;
    std::string mRSVP;
    std::string mAssetData;
    LLSD mPostData;

    LLMeshUploadData()
    {
        mRetries = 0;
    }
};

class LLTextureUploadData
{
public:
    LLViewerFetchedTexture* mTexture;
    LLUUID mUUID;
    std::string mRSVP;
    std::string mLabel;
    U32 mRetries;
    std::string mAssetData;
    LLSD mPostData;

    LLTextureUploadData()
    {
        mRetries = 0;
    }

    LLTextureUploadData(LLViewerFetchedTexture* texture, std::string& label)
        : mTexture(texture), mLabel(label)
    {
        mRetries = 0;
    }
};

class LLPhysicsDecomp : public LLThread
{
public:

    typedef std::map<std::string, LLSD> decomp_params;

    class Request : public LLRefCount
    {
    public:
        //input params
        S32* mDecompID;
        std::string mStage;
        std::vector<LLVector3> mPositions;
        std::vector<U16> mIndices;
        decomp_params mParams;

        //output state
        std::string mStatusMessage;
        std::vector<LLModel::PhysicsMesh> mHullMesh;
        LLModel::convex_hull_decomposition mHull;

        //status message callback, called from decomposition thread
        virtual S32 statusCallback(const char* status, S32 p1, S32 p2) = 0;

        //completed callback, called from the main thread
        virtual void completed() = 0;

        virtual void setStatusMessage(const std::string& msg);

        bool isValid() const {return mPositions.size() > 2 && mIndices.size() > 2 ;}

    protected:
        //internal use
        LLVector3 mBBox[2] ;
        F32 mTriangleAreaThreshold ;

        void assignData(LLModel* mdl) ;
        void updateTriangleAreaThreshold() ;
        bool isValidTriangle(U16 idx1, U16 idx2, U16 idx3) ;
    };

    LLCondition* mSignal;
    LLMutex* mMutex;

    bool mInited;
    bool mQuitting;
    bool mDone;

    LLPhysicsDecomp();
    ~LLPhysicsDecomp();

    void shutdown();

    void submitRequest(Request* request);
    static S32 llcdCallback(const char*, S32, S32);

    void setMeshData(LLCDMeshData& mesh, bool vertex_based);
    void doDecomposition();
    void doDecompositionSingleHull();

    virtual void run();

    void completeCurrent();
    void notifyCompleted();

    std::map<std::string, S32> mStageID;

    typedef std::queue<LLPointer<Request> > request_queue;
    request_queue mRequestQ;

    LLPointer<Request> mCurRequest;

    std::queue<LLPointer<Request> > mCompletedQ;

};

// The number of one request for a mesh or its skin, from when it is asked for to its answer; 0 is none. A failure only
// ends the request it belongs to, never a later one for the same mesh.
typedef U64 MeshDemand;

class RequestStats
{
public:

    explicit RequestStats(MeshDemand demand = 0) : mDemand(demand), mRetries(0) {}

    // which request this is, kept through the cache, the header and the retries
    MeshDemand mDemand;

    // Apply retry bookkeeping only when this failure wins delivery. A
    // canceled demand, a missing authored level and a success need no entry.
    enum class Failure : U8 { Unrecorded, Transient, Final };
    Failure mFailure = Failure::Unrecorded;
    bool mRequeued = false; // includes a cache fallback without a timed retry

    // one more failure: waits by the rule of llmeshretry.h
    void updateTime();
    // not before this many seconds from now (isDelayed is true until then), without counting a retry
    void delayFor(F32 seconds);
    bool canRetry() const;
    using Clock = std::chrono::steady_clock;
    bool isDelayed(Clock::time_point& next_wake) const;
    bool firstAttempt() const
    {
        return !mRequeued && !mRetries && mReadyAt == Clock::time_point{} && mFailure == Failure::Unrecorded;
    }
    U32 getRetries() { return mRetries; }

private:
    U32 mRetries;
    F64 mFirstFailureAt = 0.0; // LLTimer::getTotalSeconds of the first updateTime()
    Clock::time_point mReadyAt{};
};

// One consumer. A request posted during a pass must survive until the next wait,
// even when the producer returns before the consumer reaches the condition.
class MeshRepoWake
{
public:
    void signal()
    {
        {
            std::lock_guard lock(mMutex);
            mPending = true;
        }
        mCondition.notify_one();
    }

    void stop()
    {
        {
            std::lock_guard lock(mMutex);
            mStopped = true;
        }
        mCondition.notify_one();
    }

    bool stopped() const { return mStopped.load(); }

    bool wait(RequestStats::Clock::time_point deadline, bool http_pending = false)
    {
        // llcorehttp only dispatches replies when update() is called. A frame
        // normally wakes us sooner, but stalled frames must not stall transfers.
        if (http_pending)
        {
            deadline = std::min(deadline, RequestStats::Clock::now() + std::chrono::milliseconds(50));
        }
        std::unique_lock lock(mMutex);
        auto ready = [this] { return mPending || stopped(); };
        if (deadline == RequestStats::Clock::time_point::max())
        {
            mCondition.wait(lock, ready);
        }
        else
        {
            mCondition.wait_until(lock, deadline, ready);
        }
        mPending = false;
        return !stopped();
    }

private:
    std::mutex mMutex;
    std::condition_variable mCondition;
    bool mPending = false;
    std::atomic<bool> mStopped{false};
};

class MeshLoadData;
class PendingRequestBase
{
public:
    struct CompareScoreGreater
    {
        bool operator()(const std::shared_ptr<PendingRequestBase>& lhs, const std::shared_ptr<PendingRequestBase>& rhs)
        {
            return lhs->mScore > rhs->mScore; // greatest = first
        }
    };

    PendingRequestBase() : mScore(0.f), mTrackedData(nullptr), mScoreDirty(true) {};
    virtual ~PendingRequestBase() {}

    bool operator<(const PendingRequestBase& rhs) const
    {
        return mId < rhs.mId;
    }

    F32 getScore() const { return mScore; }
    void checkScore()
    {
        constexpr F32 EXPIRE_TIME_SECS = 8.f;
        if (mScoreTimer.getElapsedTimeF32() > EXPIRE_TIME_SECS || mScoreDirty)
        {
            updateScore();
            // nothing to go by yet (an object that is not placed, or not linked to its wearer): look again next time
            mScoreDirty = mScore <= 0.f;
            mScoreTimer.reset();
        }
    };

    LLUUID getId() const { return mId; }
    virtual EMeshRequestType getRequestType() const = 0;

    void trackData(MeshLoadData* data) { mTrackedData = data; mScoreDirty = true; }
    void untrackData() { mTrackedData = nullptr; }
    bool hasTrackedData() { return mTrackedData != nullptr; }
    MeshDemand demand() const;
    void setScoreDirty() { mScoreDirty = true; }

protected:
    void updateScore();

    LLUUID mId;
    F32 mScore;
    bool mScoreDirty;
    LLTimer mScoreTimer;
    MeshLoadData* mTrackedData;
};

class PendingRequestLOD : public PendingRequestBase
{
public:
    LLVolumeParams  mMeshParams;
    S32 mLOD;

    PendingRequestLOD(const LLVolumeParams& mesh_params, S32 lod)
        : PendingRequestBase(), mMeshParams(mesh_params), mLOD(lod)
    {
        mId = mMeshParams.getSculptID();
    }

    EMeshRequestType getRequestType() const override { return MESH_REQUEST_LOD; }
    MeshDemand markIssued();
};

class PendingRequestUUID : public PendingRequestBase
{
public:

    PendingRequestUUID(const LLUUID& id, EMeshRequestType type)
        : PendingRequestBase(), mRequestType(type)
    {
        mId = id;
    }

    EMeshRequestType getRequestType() const override { return mRequestType; }

private:
    EMeshRequestType mRequestType;
};


class MeshLoadData
{
public:
    MeshLoadData() = default;
    ~MeshLoadData()
    {
        if (std::shared_ptr<PendingRequestBase> request = mRequest.lock())
        {
            request->untrackData();
        }
    }
    void initData(LLVOVolume* vol, std::shared_ptr<PendingRequestBase>& request, MeshDemand demand)
    {
        mVolumes.insert(vol);
        mDemand = demand;
        track(request);
    }
    void track(const std::shared_ptr<PendingRequestBase>& request)
    {
        request->trackData(this);
        mRequest = request;
    }
    void addVolume(LLVOVolume* vol)
    {
        mVolumes.insert(vol);
        invalidateScore();
    }
    bool removeVolume(LLVOVolume* vol)
    {
        if (!mVolumes.erase(vol)) return false;
        if (!mVolumes.empty() && !mIssued) invalidateScore();
        return true;
    }
    void invalidateScore()
    {
        if (std::shared_ptr<PendingRequestBase> request = mRequest.lock())
        {
            request->setScoreDirty();
        }
    }
    // Keep short subscriber lists in the request. A larger crowd needs
    // constant-time membership without one allocation per subscriber.
    class Subscribers
    {
    public:
        bool empty() const { return size() == 0; }
        size_t size() const { return mCount + mOverflow.size(); }
        bool contains(LLVOVolume* object) const
        {
            return std::find(mInline.begin(), mInline.begin() + mCount, object) != mInline.begin() + mCount ||
                   mOverflow.contains(object);
        }
        void insert(LLVOVolume* object)
        {
            // The caller has already checked membership.
            llassert(!contains(object));
            if (mCount < mInline.size()) mInline[mCount++] = object;
            else mOverflow.insert(object);
        }
        bool erase(LLVOVolume* object)
        {
            auto end = mInline.begin() + mCount;
            auto pos = std::find(mInline.begin(), end, object);
            if (pos == end) return mOverflow.erase(object) != 0;
            *pos = mInline[--mCount];
            return true;
        }
        void clear()
        {
            mCount = 0;
            mOverflow.clear();
        }
        template<class Visit> void each(Visit visit) const
        {
            for (size_t i = 0; i < mCount; ++i) visit(mInline[i]);
            for (auto* object : mOverflow) visit(object);
        }
        template<class Accept> LLVOVolume* first(Accept accept) const
        {
            for (size_t i = 0; i < mCount; ++i) if (accept(mInline[i])) return mInline[i];
            for (auto* object : mOverflow) if (accept(object)) return object;
            return nullptr;
        }
    private:
        std::array<LLVOVolume*, 6> mInline{};
        size_t mCount = 0;
        boost::unordered_flat_set<LLVOVolume*> mOverflow;
    };
    Subscribers mVolumes;
    MeshDemand mDemand = 0;
    // Geometry only, written by the main thread. A decode can outlive its last
    // subscriber. Keep its generation until delivery, even across a vacancy.
    MeshDemand mIssued = 0;
    U8 mOrientation = 0; // mirror and invert baked into this request
    // Geometry only. Workers check this count without reading scene objects.
    U32 mMatching = 0;
    bool matchesOrientation(const LLVolumeParams& params) const
    {
        return (params.getSculptType() & LL_SCULPT_FLAG_MASK) == mOrientation;
    }
    void selectOrientation(const LLVolumeParams& params);
private:
    std::weak_ptr<PendingRequestBase> mRequest;
};

class LLMeshHeader
{
public:

    LLMeshHeader() {}

    explicit LLMeshHeader(const LLSD& header)
    {
        fromLLSD(header);
    }

    void fromLLSD(const LLSD& header)
    {
        const char* lod[] =
        {
            "lowest_lod",
            "low_lod",
            "medium_lod",
            "high_lod"
        };

        mVersion = header["version"].asInteger();

        for (U32 i = 0; i < 4; ++i)
        {
            mLodOffset[i] = header[lod[i]]["offset"].asInteger();
            mLodSize[i] = header[lod[i]]["size"].asInteger();
        }

        mSkinOffset = header["skin"]["offset"].asInteger();
        mSkinSize = header["skin"]["size"].asInteger();

        mPhysicsConvexOffset = header["physics_convex"]["offset"].asInteger();
        mPhysicsConvexSize = header["physics_convex"]["size"].asInteger();

        mPhysicsMeshOffset = header["physics_mesh"]["offset"].asInteger();
        mPhysicsMeshSize = header["physics_mesh"]["size"].asInteger();

        m404 = header.has("404");

        // <FS:Ansariel> DAE export
        if (header.has("creator") && header["creator"].isUUID())
        {
            mCreatorId = header["creator"].asUUID();
        }
        // </FS:Ansariel>
    }
private:

    enum EDiskCacheFlags {
        FLAG_SKIN = 1 << LLModel::NUM_LODS,
        FLAG_PHYSCONVEX = 1 << (LLModel::NUM_LODS + 1),
        FLAG_PHYSMESH = 1 << (LLModel::NUM_LODS + 2),
    };
public:
    U32 getFlags() const
    {
        U32 flags = 0;
        for (U32 i = 0; i < LLModel::NUM_LODS; i++)
        {
            if (mLodInCache[i])
            {
                flags |= 1 << i;
            }
        }
        if (mSkinInCache)
        {
            flags |= FLAG_SKIN;
        }
        if (mPhysicsConvexInCache)
        {
            flags |= FLAG_PHYSCONVEX;
        }
        if (mPhysicsMeshInCache)
        {
            flags |= FLAG_PHYSMESH;
        }
        return flags;
    }

    void setFromFlags(U32 flags)
    {
        for (U32 i = 0; i < LLModel::NUM_LODS; i++)
        {
            mLodInCache[i] = (flags & (1 << i)) != 0;
        }
        mSkinInCache          = (flags & FLAG_SKIN) != 0;
        mPhysicsConvexInCache = (flags & FLAG_PHYSCONVEX) != 0;
        mPhysicsMeshInCache   = (flags & FLAG_PHYSMESH) != 0;
    }

    S32 mVersion = -1;
    S32 mSkinOffset = -1;
    S32 mSkinSize = -1;
    bool mSkinInCache = false;

    S32 mPhysicsConvexOffset = -1;
    S32 mPhysicsConvexSize = -1;
    bool mPhysicsConvexInCache = false;

    S32 mPhysicsMeshOffset = -1;
    S32 mPhysicsMeshSize = -1;
    bool mPhysicsMeshInCache = false;

    S32 mLodOffset[LLModel::NUM_LODS] = { -1 };
    S32 mLodSize[LLModel::NUM_LODS] = { -1 };
    bool mLodInCache[LLModel::NUM_LODS] = { false };
    S32 mHeaderSize = -1;

    // Changes when a previously readable block is withdrawn. A decode on
    // another worker can fail after that block has already been repaired.
    U32 mCacheRevision[LLModel::NUM_LODS + 3] = {};
    bool m404 = false;

    // <FS:Ansariel> DAE export
    LLUUID mCreatorId{ LLUUID::null };
};

class LLMeshRepoThread : public LLThread
{
public:

    static std::atomic<S32> sActiveHeaderRequests;
    static std::atomic<S32> sActiveLODRequests;
    static std::atomic<S32> sActiveSkinRequests;
    static std::atomic<S32> sRequestLowWater;
    static std::atomic<S32> sRequestHighWater;
    static std::atomic<S32> sRequestWaterLevel; // Stats-use only: written by the repo thread, read by the stats view

    LLMutex*    mMutex;
    LLMutex*    mHeaderMutex;
    LLMutex*    mLoadedMutex;
    LLMutex*    mPendingMutex;
    LLMutex*    mSkinMapMutex;
    MeshRepoWake mWake;

    //map of known mesh headers
    typedef std::unordered_map<LLUUID, LLMeshHeader> mesh_header_map; // pair is header_size and data
    mesh_header_map mMeshHeader;

    // Mesh cache operations
    // Take the asset stripe before snapshotting mMeshHeader. Never hold
    // mHeaderMutex during I/O or a stripe during a decode or queue operation.
    std::array<std::mutex, 64> mCacheLocks;
    std::mutex& cacheLock(const LLUUID& id);
    bool installMeshHeader(const LLUUID& id, LLMeshHeader& header, const U8* data, S32 data_size, bool from_cache);
    bool readMeshHeader(const LLUUID& id, U8* data, S32 capacity, S32& bytes, S32& header_size, U32& flags);
    bool readMeshPart(const LLUUID& id, S32 part, S32 offset, S32 size, U8* data, U32& revision);
    bool cacheMeshPart(const LLUUID& id, S32 part, S32 offset, S32 size, const U8* data, S32 available);
    void invalidateMeshPart(const LLUUID& id, S32 part, U32 revision);
    // End mesh cache operations

    class HeaderRequest : public RequestStats
    {
    public:
        const LLVolumeParams mMeshParams;
        // true for the header a physics shape or decomposition waits for (see requestPhysicsHeader): mMeshParams
        // then only carries the mesh id, no LOD wish belongs to the request
        const bool mPhysicsOnly;

        HeaderRequest(const LLVolumeParams&  mesh_params, bool physics_only = false)
            : RequestStats(), mMeshParams(mesh_params), mPhysicsOnly(physics_only)
        {
        }

        // a retry of a request that failed: carries the retry count and back-off of the failed one
        HeaderRequest(const LLVolumeParams&  mesh_params, const RequestStats& stats, bool physics_only = false)
            : RequestStats(stats), mMeshParams(mesh_params), mPhysicsOnly(physics_only)
        {
        }

        bool operator<(const HeaderRequest& rhs) const
        {
            return mMeshParams < rhs.mMeshParams;
        }
    };

    class LODRequest : public RequestStats
    {
    public:
        LLVolumeParams  mMeshParams;
        S32 mLOD;

        LODRequest(const LLVolumeParams& mesh_params, S32 lod, MeshDemand demand)
            : RequestStats(demand), mMeshParams(mesh_params), mLOD(lod)
        {
        }

        // a retry of a request that failed: carries the retry count and back-off of the failed one
        LODRequest(const LLVolumeParams&  mesh_params, S32 lod, const RequestStats& stats)
            : RequestStats(stats), mMeshParams(mesh_params), mLOD(lod)
        {
            mRequeued = true;
        }
    };

    // The repo thread alone owns the FIFO. Waiting reads cost one request
    // descriptor each, no compressed buffer, HTTP slot or retry.
    struct CachedLOD : LODRequest
    {
        CachedLOD(const LODRequest& request, S32 offset, S32 size)
            : LODRequest(request), mOffset(offset), mSize(size) {}
        S32 mOffset, mSize;
    };
    std::deque<CachedLOD> mCachedLODs;

    // One producer reserves before allocation. The decoder that drops the
    // last buffer reference returns both credits, including on shutdown.
    class CacheReads
    {
    public:
        static constexpr S32 max_jobs = 64;
        static constexpr S32 max_bytes = 8 * 1024 * 1024;
        bool reserve(S32 size)
        {
            std::lock_guard lock(mMutex);
            if (!ready(size)) return false;
            ++mJobs;
            mBytes += size;
            return true;
        }
        bool resumeOrWait(S32 size)
        {
            std::lock_guard lock(mMutex);
            return ready(size);
        }
        void release(S32 size, MeshRepoWake& wake)
        {
            {
                std::lock_guard lock(mMutex);
                llassert(mJobs > 0 && mBytes >= size);
                --mJobs;
                mBytes -= size;
                if (!mWaiting || !fits(mWaiting)) return;
                mWaiting = 0;
            }
            wake.signal();
        }
    private:
        // A single oversized block can run alone. Subtract first so even
        // the largest valid range cannot overflow the comparison.
        bool fits(S32 size) const { return !mJobs || (mJobs < max_jobs && size <= max_bytes - mBytes); }
        // Arm the wake under the same lock as release, including when
        // both the per-pass allowance and memory run out together.
        bool ready(S32 size)
        {
            mWaiting = fits(size) ? 0 : size;
            return !mWaiting;
        }
        std::mutex mMutex;
        S32 mJobs = 0, mBytes = 0, mWaiting = 0;
    } mCacheReads;

    class UUIDBasedRequest : public RequestStats
    {
    public:
        LLUUID mId;
        // A skin may win the last admission slot before its LOD can request
        // the header. Waiting for that handoff is not a failed skin fetch.
        Clock::time_point mHeaderDeadline{};

        UUIDBasedRequest(const LLUUID& id, MeshDemand demand = 0)
            : RequestStats(demand), mId(id)
        {
        }

        // a retry of a request that failed: carries the retry count and back-off of the failed one
        UUIDBasedRequest(const LLUUID& id, const RequestStats& stats)
            : RequestStats(stats), mId(id)
        {
        }

        bool operator<(const UUIDBasedRequest& rhs) const
        {
            return mId < rhs.mId;
        }
    };

    class LoadedMesh
    {
    public:
        LLPointer<LLVolume> mVolume;
        LLVolumeParams mMeshParams;
        S32 mLOD;
        MeshDemand mDemand;

        LoadedMesh(LLVolume* volume, const LLVolumeParams& mesh_params, S32 lod, MeshDemand demand)
            : mVolume(volume), mMeshParams(mesh_params), mLOD(lod), mDemand(demand)
        {
        }

    };

    struct LoadedSkin
    {
        LLPointer<LLMeshSkinInfo> mInfo;
        MeshDemand mDemand;
    };

    //set of requested skin info
    std::deque<UUIDBasedRequest> mSkinRequests;

    // list of completed skin info requests
    std::deque<LoadedSkin> mSkinInfoQ;

    // list of skin info requests that have failed or are unavailaibe
    std::deque<UUIDBasedRequest> mSkinUnavailableQ;

    //set of requested decompositions
    std::set<UUIDBasedRequest> mDecompositionRequests;

    //set of requested physics shapes
    std::set<UUIDBasedRequest> mPhysicsShapeRequests;

    // list of completed Decomposition info requests
    std::list<LLModel::Decomposition*> mDecompositionQ;

    // list of completed Physics Mesh info requests
    std::list<LLModel::Decomposition*> mPhysicsQ;

    //queue of requested headers
    std::queue<HeaderRequest> mHeaderReqQ;

    //queue of requested LODs
    std::queue<LODRequest> mLODReqQ;

    //queue of unavailable LODs (either asset doesn't exist or asset doesn't have desired LOD)
    std::deque<LODRequest> mUnavailableQ;

    //queue of successfully loaded meshes
    std::deque<LoadedMesh> mLoadedQ;

    // Taken over from the two queues above, main thread only: the meshes on their way into the viewer at a steady pace,
    // and the failures of a mesh that is still among them.
    llmeshstream::Buffer<LoadedMesh> mStream;
    std::deque<LODRequest> mHeldUnavailable;
    U32 mStreamFrame = 0; // last application tick that consumed its geometry allowance

    // The header is common to the asset. Each parked level must still decode
    // with its own mirror/invert bits, including after a cancelled retry.
    struct PendingLODs
    {
        MeshDemand owner = 0; // the first dispatch owns this shared header through retries
        MeshDemand skin = 0;  // the skin that parked on this request, if any
        std::array<MeshDemand, LLModel::NUM_LODS> demands{};
        std::array<U8, LLModel::NUM_LODS> types{};
        void add(S32 level, MeshDemand demand, const LLVolumeParams& params)
        {
            if (demand <= demands[level]) return;
            if (!owner) owner = demand;
            demands[level] = demand;
            types[level] = params.getSculptType();
        }
        LLVolumeParams paramsFor(S32 level, const LLVolumeParams& header) const
        {
            LLVolumeParams params = header;
            params.setSculptID(header.getSculptID(), types[level]);
            return params;
        }
    };
    using pending_lod_map = std::unordered_map<LLUUID, PendingLODs>;
    pending_lod_map mPendingLOD;

    // What of a mesh was given up after transient failures (the LLMeshRetry::GAVE_UP_* bits), so that a trigger
    // may ask again (LLMeshRepository::retryGivenUp).  Final failures are not in it.  The header bits are cleared
    // when the header arrives.  Guarded by mPendingMutex.
    std::unordered_map<LLUUID, U8> mGaveUp;

    // Requests in mSkinRequests, mLODReqQ and mHeaderReqQ that wait out a back-off (or for a header): not counted
    // against the high water.  Written by the repo thread, read by the main thread.
    std::atomic<S32> mWaitingSkins{0};
    std::atomic<S32> mWaitingLODs{0};
    std::atomic<S32> mWaitingHeaders{0};

    // Meshes whose header a physics shape or decomposition request waits for, with a header request of its own on
    // its way (no LOD wish is attached to it).  Guarded by mPendingMutex.
    std::unordered_set<LLUUID> mPhysicsHeaderWait;

    // Physics shape and decomposition requests that ended without their data and may be asked again, with the time
    // (LLTimer::getTotalSeconds) from which the main thread forgets the loading mark.  Not in time order (the
    // wait has jitter).  Guarded by mLoadedMutex.
    struct FailedAsk
    {
        LLUUID mId;
        bool mPhysics;
        F64 mAskAgainAt;
    };
    std::deque<FailedAsk> mFailedAskQ;

    // Consecutive failed asks per mesh and the time of the first of them, [0] decompositions and [1] physics shapes;
    // erased on success.  Guarded by mLoadedMutex.
    struct AskFailures
    {
        U32 mCount = 0;
        F64 mFirstAt = 0.0;
    };
    std::unordered_map<LLUUID, AskFailures> mAskFailures[2];

    // map of mesh ID to skin info (mirrors LLMeshRepository::mSkinMap)
    /// NOTE: LLMeshRepository::mSkinMap is accessed very frequently, so maintain a copy here to avoid mutex overhead
    typedef std::unordered_map<LLUUID, LLPointer<LLMeshSkinInfo>> skin_map;
    skin_map mSkinMap;

    // workqueue for processing generic requests
    LL::WorkQueue mWorkQueue;
    // lods have their own thread due to costly cacheOptimize() calls
    std::unique_ptr<LL::ThreadPool> mMeshThreadPool;

    // llcorehttp library interface objects.
    LLCore::HttpStatus                  mHttpStatus;
    LLCore::HttpRequest *               mHttpRequest;
    LLCore::HttpOptions::ptr_t          mHttpOptions;
    LLCore::HttpOptions::ptr_t          mHttpLargeOptions;
    LLCore::HttpHeaders::ptr_t          mHttpHeaders;
    LLCore::HttpRequest::policy_t       mHttpPolicyClass;
    LLCore::HttpRequest::policy_t       mHttpLegacyPolicyClass; // <FS:Ansariel> [UDP Assets]
    LLCore::HttpRequest::policy_t       mHttpLargePolicyClass;

    typedef std::unordered_set<LLCore::HttpHandler::ptr_t> http_request_set;
    http_request_set                    mHttpRequestSet;            // Outstanding HTTP requests

    // <FS:Ansariel> [UDP Assets]
    std::string mLegacyGetMeshCapability;
    std::string mLegacyGetMesh2Capability;
    int mLegacyGetMeshVersion;
    // </FS:Ansariel> [UDP Assets]
    std::string mGetMeshCapability;

    LLMeshRepoThread();
    ~LLMeshRepoThread();

    virtual void run();
    void cleanup();
    bool isShuttingDown() const { return mWake.stopped(); }

    bool retainLOD(const LODRequest& req);
    bool retainHeader(const LLVolumeParams& params, MeshDemand demand, bool physics_only, bool first_attempt = false);
    void retryLOD(const LLVolumeParams& params, S32 lod, const RequestStats& stats);
    void failLOD(const LLVolumeParams& params, S32 lod, const RequestStats& stats, bool transient);
    void failSkin(const LLUUID& id, const RequestStats& stats, bool transient);
    void loadMeshLOD(const LLVolumeParams& mesh_params, S32 lod, MeshDemand demand);

    // stats: the retry state of the request being served, kept by the HTTP handler for a retry on failure
    bool fetchMeshHeader(const LLVolumeParams& mesh_params, const RequestStats& stats, bool physics_only = false);
    bool fetchMeshLOD(const LODRequest& req, S32& reads_left);
    bool readCachedLOD(const LODRequest& req, S32 offset, S32 size);
    S32 refillCachedLODs();
    // physics_only: the header was asked for by requestPhysicsHeader; mesh_params is then no LOD request and the
    // LOD wishes parked in mPendingLOD stay for the header request that belongs to them
    EMeshProcessingResult headerReceived(const LLVolumeParams& mesh_params, U8* data, S32 data_size, U32 flags,
                                         bool physics_only, S32 disk_header_size, MeshDemand request_demand);
    EMeshProcessingResult lodReceived(const LLVolumeParams& mesh_params, S32 lod, U8* data, S32 data_size,
                                      MeshDemand demand);
    bool skinInfoReceived(const LLUUID& mesh_id, U8* data, S32 data_size, MeshDemand demand);
    bool decompositionReceived(const LLUUID& mesh_id, U8* data, S32 data_size);
    EMeshProcessingResult physicsShapeReceived(const LLUUID& mesh_id, U8* data, S32 data_size);
    bool hasPhysicsShapeInHeader(const LLUUID& mesh_id) const;
    bool hasSkinInfoInHeader(const LLUUID& mesh_id) const;
    bool hasHeader(const LLUUID& mesh_id) const;
    // Park the current skin on the shared header if it is still pending.
    bool headerPending(const LLUUID& mesh_id, MeshDemand skin);
    // true once the main thread has stored at least one capability address (see constructUrl)
    bool hasCapabilities() const;
    // Thread: repo.  A header request failed.  permanent: the sim said there is no (usable) header; it is
    // remembered as a 404 header so nothing asks again, and everything waiting for the mesh (LODs and skin) is
    // released as unavailable.  Otherwise the header is asked again by the rule of llmeshretry.h (owner,
    // 2026-12-25; stats are the retry state of the failed request), with the waiting LODs parked; after that it
    // gives up with one warning and releases them.
    // physics_only: the request was a requestPhysicsHeader one; nothing but its own wait is touched.
    void headerFailed(const LLVolumeParams& mesh_params, bool permanent, const RequestStats& stats,
                      bool physics_only = false);
    // Thread: main.  A LOD or skin request ended for good (what: an LLMeshRetry::GAVE_UP_* bit).  transient:
    // recorded, so that a trigger may ask again; otherwise the record is dropped.
    void noteLoadFailure(const LLUUID& mesh_id, U8 what, bool transient);
    // Thread: main.  The record of the mesh (0: nothing was given up); its header bit is cleared, so that a new
    // header ask is not taken for given up.
    U8 restartGivenUp(const LLUUID& mesh_id);
    // Thread: repo.  Make sure a header request is on its way for a physics shape or decomposition request, without
    // any LOD wish (a LOD request makes its own, with its own parameters; at most one 4 KB GET is asked twice).
    // true: the header is on its way (wait); false: the ask was given up (see headerFailed).
    bool requestPhysicsHeader(const LLUUID& mesh_id);
    // Thread: any.  true once the header ask of a LOD wish was given up for the mesh (until a new demand).
    bool headerGaveUp(const LLUUID& mesh_id) const;
    // Thread: any.  A physics shape (physics = true) or decomposition request ended without its data.  Unless
    // final, a transient failure: the loading mark is cleared by the main thread (notifyLoadedMeshes) after the wait
    // of llmeshretry.h (owner, 2026-12-25), so the next ask starts over.  After its last re-ask, and at once for a final
    // failure (an answer that will not change, a parse failure), it gives up for the session with one warning:
    // the mark stays, so nothing asks again.
    void askFailed(const LLUUID& mesh_id, bool physics, bool final = false);

    void notifyLoadedMeshes();
    S32 getActualMeshLOD(const LLVolumeParams& mesh_params, S32 lod);

    void loadMeshSkinInfo(const LLUUID& mesh_id, MeshDemand demand);
    void skinFromHeader(const LLUUID& mesh_id, U8* data, S32 data_size, S64 offset, S32 size);
    bool serviceSkin(UUIDBasedRequest& req, RequestStats::Clock::time_point& next_wake);
    bool releaseSkinForRetry(const LLUUID& mesh_id, MeshDemand demand);
    void retrySkin(const LLUUID& mesh_id, const RequestStats& stats);
    void loadMeshDecomposition(const LLUUID& mesh_id);
    void loadMeshPhysicsShape(const LLUUID& mesh_id);

    //send request for skin info, returns true if header info exists
    //  (should hold onto mesh_id and try again later if header info does not exist)
    bool fetchMeshSkinInfo(const LLUUID& mesh_id, const RequestStats& stats);

    //send request for decomposition, returns true if header info exists
    //  (should hold onto mesh_id and try again later if header info does not exist)
    bool fetchMeshDecomposition(const LLUUID& mesh_id);

    //send request for PhysicsShape, returns true if header info exists
    //  (should hold onto mesh_id and try again later if header info does not exist)
    bool fetchMeshPhysicsShape(const LLUUID& mesh_id);

    static void incActiveLODRequests();
    static void decActiveLODRequests();
    static void incActiveHeaderRequests();
    static void decActiveHeaderRequests();
    static void incActiveSkinRequests();
    static void decActiveSkinRequests();

    // Set the caps strings and preferred version for constructing
    // mesh fetch URLs.
    //
    // Mutex:  must be holding mMutex when called
    // <FS:Ansariel> [UDP Assets]
    //void setGetMeshCap(const std::string & get_mesh);
    void setGetMeshCap(const std::string & get_mesh, const std::string & legacy_get_mesh1, const std::string & legacy_get_mesh2, int legacy_pref_version);
    // </FS:Ansariel> [UDP Assets]

    // Mutex:  acquires mMutex
    // <FS:Ansariel> [UDP Assets]
    //void constructUrl(LLUUID mesh_id, std::string * url);
    void constructUrl(LLUUID mesh_id, std::string * url, int * legacy_version);
    // </FS:Ansariel> [UDP Assets]

    // <FS:Ansariel> DAE export
    LLUUID getCreatorFromHeader(const LLUUID& mesh_id);

private:
    // Issue a GET request to a URL with 'Range' header using
    // the correct policy class and other attributes.  If an invalid
    // handle is returned, the request failed and caller must retry
    // or dispose of handler.
    //
    // Threads:  Repo thread only
    // <FS:Ansariel> [UDP Assets]
    //LLCore::HttpHandle getByteRange(const std::string & url,
    LLCore::HttpHandle getByteRange(const std::string & url, int legacy_cap_version,
    // </FS:Ansariel> [UDP Assets]
                                    size_t offset, size_t len,
                                    const LLCore::HttpHandler::ptr_t &handler);

    // Mutex: acquires mPendingMutex, mMutex and mHeaderMutex as needed
    void loadMeshLOD(const LLUUID &mesh_id, const LLVolumeParams& mesh_params, S32 lod, MeshDemand demand);

    // Threads:  Repo thread only
    U8* getDiskCacheBuffer(S32 size);
    S32 mDiskCacheBufferSize = 0;
    U8* mDiskCacheBuffer = nullptr;
};


// Class whose instances represent a single upload-type request for
// meshes:  one fee query or one actual upload attempt.  Yes, it creates
// a unique thread for that single request.  As it is 1:1, it can also
// trivially serve as the HttpHandler object for request completion
// notifications.

class LLMeshUploadThread : public LLThread, public LLCore::HttpHandler
{
private:
    S32 mMeshUploadTimeOut ; //maximum time in seconds to execute an uploading request.

public:
    class DecompRequest : public LLPhysicsDecomp::Request
    {
    public:
        LLPointer<LLModel> mModel;
        LLPointer<LLModel> mBaseModel;

        LLMeshUploadThread* mThread;

        DecompRequest(LLModel* mdl, LLModel* base_model, LLMeshUploadThread* thread);

        S32 statusCallback(const char* status, S32 p1, S32 p2) { return 1; }
        void completed();
    };

    LLPointer<DecompRequest> mFinalDecomp;
    volatile bool   mPhysicsComplete;

    typedef std::map<LLPointer<LLModel>, std::vector<LLVector3> > hull_map_t;
    hull_map_t      mHullMap;

    typedef std::vector<LLModelInstance> instance_list_t;
    instance_list_t mInstanceList;

    // Upload should happen in deterministic order, so sort instances by model name.
    struct LLUploadModelInstanceLess
    {
        inline bool operator()(const LLPointer<LLModel>& a, const LLPointer<LLModel>& b) const
        {
            if (a.isNull() || b.isNull())
            {
                llassert(false); // We are uploading these models, they shouldn't be null.
                return true;
            }
            // Note: probably can sort by mBaseModel->mSubmodelID here as well to avoid
            // running over the list twice in wholeModelToLLSD.
            return a->mLabel > b->mLabel;
        }
    };
    typedef std::map<LLPointer<LLModel>, instance_list_t, LLUploadModelInstanceLess> instance_map_t;
    instance_map_t    mInstance;
    typedef std::map<std::string, std::string> lod_sources_map_t;
    lod_sources_map_t mLodSources;

    LLMutex*        mMutex;
    S32             mPendingUploads;
    LLVector3       mOrigin;
    bool            mFinished;
    bool            mUploadTextures;
    bool            mUploadSkin;
    bool            mUploadJoints;
    bool            mLockScaleIfJointPosition;
    volatile bool   mDiscarded;

    LLHost          mHost;
    std::string     mWholeModelFeeCapability;
    std::string     mWholeModelUploadURL;
    LLUUID          mDestinationFolderId;

    LLMeshUploadThread(instance_list_t& data, const lod_sources_map_t& sources_list,
                       LLVector3& scale, bool upload_textures,
                       bool upload_skin, bool upload_joints, bool lock_scale_if_joint_position,
                       const std::string & upload_url,
                       const LLUUID destination_folder_id = LLUUID::null,
                       bool do_upload = true,
                       LLHandle<LLWholeModelFeeObserver> fee_observer = (LLHandle<LLWholeModelFeeObserver>()),
                       LLHandle<LLWholeModelUploadObserver> upload_observer = (LLHandle<LLWholeModelUploadObserver>()));
    ~LLMeshUploadThread();

    bool finished() const { return mFinished; }
    virtual void run();
    void preStart();
    void discard() ;
    bool isDiscarded() const;

    void generateHulls();

    void doWholeModelUpload();
    void requestWholeModelFee();

    void wholeModelToLLSD(LLSD& dest, std::vector<std::string>& texture_list_dest, bool include_textures);

    void decomposeMeshMatrix(LLMatrix4& transformation,
                             LLVector3& result_pos,
                             LLQuaternion& result_rot,
                             LLVector3& result_scale);

    void setFeeObserverHandle(LLHandle<LLWholeModelFeeObserver> observer_handle) { mFeeObserverHandle = observer_handle; }
    void setUploadObserverHandle(LLHandle<LLWholeModelUploadObserver> observer_handle) { mUploadObserverHandle = observer_handle; }

    // Inherited from LLCore::HttpHandler
    virtual void onCompleted(LLCore::HttpHandle handle, LLCore::HttpResponse * response);

    static LLViewerFetchedTexture* FindViewerTexture(const LLImportMaterial& material);

protected:
    void packModelIntance(
        LLModel* model,
        LLMeshUploadThread::instance_list_t& instance_list,
        std::string& model_name,
        LLSD& res,
        S32& mesh_num,
        S32& texture_num,
        S32& instance_num,
        std::unordered_set<LLViewerTexture* > &textures,
        std::unordered_map<LLViewerTexture*, S32> texture_index,
        std::unordered_map<LLModel*, S32>& mesh_index,
        std::vector<std::string>& texture_list_dest,
        bool include_textures
        );

private:
    LLHandle<LLWholeModelFeeObserver> mFeeObserverHandle;
    LLHandle<LLWholeModelUploadObserver> mUploadObserverHandle;

    bool mDoUpload; // if false only model data will be requested, otherwise the model will be uploaded
    LLSD mModelData;
    std::vector<std::string> mTextureFiles;

    // llcorehttp library interface objects.
    LLCore::HttpStatus                  mHttpStatus;
    LLCore::HttpRequest *               mHttpRequest;
    LLCore::HttpOptions::ptr_t          mHttpOptions;
    LLCore::HttpHeaders::ptr_t          mHttpHeaders;
    LLCore::HttpRequest::policy_t       mHttpPolicyClass;
};

// Params related to streaming cost, render cost, and scene complexity tracking.
class LLMeshCostData
{
public:
    LLMeshCostData();

    bool init(const LLMeshHeader& header);

    // Size for given LOD
    S32 getSizeByLOD(S32 lod) const;

    // Sum of all LOD sizes.
    S32 getSizeTotal() const;

    // Estimated triangle counts for the given LOD.
    F32 getEstTrisByLOD(S32 lod) const;

    // Estimated triangle counts for the largest LOD. Typically this
    // is also the "high" LOD, but not necessarily.
    F32 getEstTrisMax() const;

    // Triangle count as computed by original streaming cost
    // formula. Triangles in each LOD are weighted based on how
    // frequently they will be seen.
    // This was called "unscaled_value" in the original getStreamingCost() functions.
    F32 getRadiusWeightedTris(F32 radius) const;

    // Triangle count used by triangle-based cost formula. Based on
    // triangles in highest LOD plus potentially partial charges for
    // lower LODs depending on complexity.
    F32 getEstTrisForStreamingCost() const;

    // Streaming cost. This should match the server-side calculation
    // for the corresponding volume.
    F32 getRadiusBasedStreamingCost(F32 radius) const;

    // New streaming cost formula, currently only used for animated objects.
    F32 getTriangleBasedStreamingCost() const;

private:
    // From the "size" field of the mesh header. LOD 0=lowest, 3=highest.
    std::array<S32,4> mSizeByLOD;

    // Estimated triangle counts derived from the LOD sizes. LOD 0=lowest, 3=highest.
    std::array<F32,4> mEstTrisByLOD;
};

class LLMeshRepository
{
public:

    //metrics
    static U32 sBytesReceived;
    static U32 sMeshRequestCount;               // Total request count, http or cached, all component types
    static U32 sHTTPRequestCount;               // Http GETs issued (not large)
    static U32 sHTTPLargeRequestCount;          // Http GETs issued for large requests
    static U32 sHTTPRetryCount;                 // Total request retries whether successful or failed
    static U32 sHTTPErrorCount;                 // Requests ending in error
    static U32 sLODPending;
    static U32 sLODProcessing;
    static U32 sCacheBytesRead;
    static std::atomic<U32> sCacheBytesWritten;
    static U32 sCacheBytesHeaders;
    static U32 sCacheBytesSkins;
    static U32 sCacheBytesDecomps;
    static U32 sCacheReads;
    static std::atomic<U32> sCacheWrites;
    static U32 sMaxLockHoldoffs;                // Maximum sequential locking failures

    static LLDeadmanTimer sQuiescentTimer;      // Time-to-complete-mesh-downloads after significant events

    // Estimated triangle count of the largest LOD
    F32 getEstTrianglesMax(LLUUID mesh_id);
    F32 getEstTrianglesStreamingCost(LLUUID mesh_id);
    F32 getStreamingCostLegacy(LLUUID mesh_id, F32 radius, S32* bytes = NULL, S32* visible_bytes = NULL, S32 detail = -1, F32 *unscaled_value = NULL);
    static F32 getStreamingCostLegacy(LLMeshHeader& header, F32 radius, S32* bytes = NULL, S32* visible_bytes = NULL, S32 detail = -1, F32 *unscaled_value = NULL);
    bool getCostData(LLUUID mesh_id, LLMeshCostData& data);
    // <FS:ND> Use a const ref, just to make sure no one modifies header and we can pass a copy.
    // bool getCostData(LLMeshHeader& header, LLMeshCostData& data);
    bool getCostData(const LLMeshHeader& header, LLMeshCostData& data);
    // </FS:ND>

    LLMeshRepository();

    void init();
    void unregisterAllMeshes();
    void shutdown();
    S32 update();

    void unregisterMesh(LLVOVolume* vobj, const LLVolumeParams& mesh_params, S32 detail);
    void unregisterSkinInfo(const LLUUID& mesh_id, LLVOVolume* vobj);
    //mesh management functions
    S32 loadMesh(LLVOVolume* volume, const LLVolumeParams& mesh_params, S32 new_lod = 0, S32 last_lod = -1);
    // a worn mesh given up after transient failures is asked for once more (see the definition for the triggers)
    void retryGivenUp(LLVOVolume* vobj);

    void notifyLoadedMeshes();
    void notifyMeshLoaded(const LLVolumeParams& mesh_params, LLVolume* volume, S32 lod,
                          struct MeshSkinBatch* batch = nullptr);
    void notifyMeshUnavailable(const LLVolumeParams& mesh_params, S32 request_lod, S32 volume_lod,
                               MeshDemand demand, RequestStats::Failure failure = RequestStats::Failure::Unrecorded);
    bool isAskedFor(const LLVOVolume& volume) const;
    void notifySkinInfoReceived(LLMeshSkinInfo* info, MeshDemand demand, MeshSkinBatch* batch = nullptr);
    void notifySkinInfoUnavailable(const LLUUID& info, MeshDemand demand,
                                   RequestStats::Failure failure = RequestStats::Failure::Unrecorded);
    void notifyDecompositionReceived(LLModel::Decomposition* info, bool physics_mesh);

    S32 getActualMeshLOD(const LLVolumeParams& mesh_params, S32 lod);
    static S32 getActualMeshLOD(LLMeshHeader& header, S32 lod);
    const LLMeshSkinInfo* getSkinInfo(const LLUUID& mesh_id, LLVOVolume* requesting_obj = nullptr);
    LLModel::Decomposition* getDecomposition(const LLUUID& mesh_id);
    void fetchPhysicsShape(const LLUUID& mesh_id);
    bool hasPhysicsShape(const LLUUID& mesh_id);
    bool hasSkinInfo(const LLUUID& mesh_id);
    bool hasHeader(const LLUUID& mesh_id) const;
    // the header ask of a LOD wish was given up (a new request for a LOD may start it again, polling must not)
    bool headerGaveUp(const LLUUID& mesh_id) const;

    void buildHull(const LLVolumeParams& params, S32 detail);
    void buildPhysicsMesh(LLModel::Decomposition& decomp);

    bool meshUploadEnabled();
    bool meshRezEnabled();

    void uploadModel(std::vector<LLModelInstance>& data, const std::map<std::string, std::string> &lod_sources,
                     LLVector3& scale, bool upload_textures,
                     bool upload_skin, bool upload_joints, bool lock_scale_if_joint_position,
                     std::string upload_url,
                     const LLUUID& destination_folder_id = LLUUID::null,
                     bool do_upload = true,
                     LLHandle<LLWholeModelFeeObserver> fee_observer= (LLHandle<LLWholeModelFeeObserver>()),
                     LLHandle<LLWholeModelUploadObserver> upload_observer = (LLHandle<LLWholeModelUploadObserver>()));

    S32 getMeshSize(const LLUUID& mesh_id, S32 lod) const;

    // Quiescent timer management, main thread only.
    static void metricsStart();
    static void metricsStop();
    static void metricsProgress(unsigned int count);
    static void metricsUpdate();

    typedef std::unordered_map<LLUUID, MeshLoadData> mesh_load_map;
    mesh_load_map mLoadingMeshes[4];
    llmeshstream::DeliveryLog mDeliveryLog; // development only, main thread

    // <FS:Ansariel> DAE export
    LLUUID getCreatorFromHeader(const LLUUID& mesh_id);

    typedef std::unordered_map<LLUUID, LLPointer<LLMeshSkinInfo>> skin_map;
    skin_map mSkinMap;

    typedef std::map<LLUUID, LLModel::Decomposition*> decomposition_map;
    decomposition_map mDecompositionMap;

    LLMutex*                    mMeshMutex;

    typedef std::vector <std::shared_ptr<PendingRequestBase> > pending_requests_vec;
    pending_requests_vec mPendingRequests;

    MeshDemand mLastDemand = 0; // mMeshMutex: the repo thread starts skin requests too (headerReceived)

    //list of mesh ids awaiting skin info
    typedef std::unordered_map<LLUUID, MeshLoadData > skin_load_map;
    skin_load_map mLoadingSkins;
    // mMeshMutex also guards the job currently decoding or awaiting delivery.
    // It may outlive its last subscriber. Never start a second fetch while
    // the first can still supply the validated skin for this asset.
    std::unordered_map<LLUUID, MeshDemand> mSkinInFlight;

    //list of mesh ids awaiting decompositions
    std::unordered_set<LLUUID> mLoadingDecompositions;

    //list of mesh ids that need to send decomposition fetch requests
    std::queue<LLUUID> mPendingDecompositionRequests;

    //list of mesh ids awaiting physics shapes
    std::unordered_set<LLUUID> mLoadingPhysicsShapes;

    //list of mesh ids that need to send physics shape fetch requests
    std::queue<LLUUID> mPendingPhysicsShapeRequests;

    U32 mMeshThreadCount;

    LLMeshRepoThread* mThread;
    std::vector<LLMeshUploadThread*> mUploads;
    std::vector<LLMeshUploadThread*> mUploadWaitList;

    LLPhysicsDecomp* mDecompThread;

    LLFrameTimer     mSkinInfoCullTimer;

    class inventory_data
    {
    public:
        LLSD mPostData;
        LLSD mResponse;

        inventory_data(const LLSD& data, const LLSD& content)
            : mPostData(data), mResponse(content)
        {
        }
    };

    std::queue<inventory_data> mInventoryQ;

    std::queue<LLSD> mUploadErrorQ;

    void uploadError(LLSD& args);
    void updateInventory(inventory_data data);

    // <FS:Ansariel> [UDP Assets]
    int mLegacyGetMeshVersion;      // Shadows value in LLMeshRepoThread
};

extern LLMeshRepository gMeshRepo;

const F32 ANIMATED_OBJECT_BASE_COST = 15.0f;
const F32 ANIMATED_OBJECT_COST_PER_KTRI = 1.5f;

#endif

