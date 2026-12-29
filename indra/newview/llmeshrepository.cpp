/**
 * @file llmeshrepository.cpp
 * @brief Mesh repository implementation.
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010-2014, Linden Research, Inc.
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

#include "llviewerprecompiledheaders.h"

#include "llapr.h"
#include "apr_portable.h"
#include "apr_pools.h"
#include "apr_dso.h"
#include "llhttpconstants.h"
#include "llmeshrepository.h"
#include "llframetimer.h"
#include "llmeshretry.h"

#include "llagent.h"
#include "llappviewer.h"
#include "llbufferstream.h"
#include "llcallbacklist.h"
#include "lldatapacker.h"
#include "lldeadmantimer.h"
#include "llfloatermodelpreview.h"
#include "llfloaterperms.h"
#include "llimagej2c.h"
#include "llhost.h"
#include "llmath.h"
#include "llnotificationsutil.h"
#include "llsd.h"
#include "llsdutil_math.h"
#include "llsdserialize.h"
#include "llthread.h"
#include "llfilesystem.h"
#include "llfile.h"
#include "lldiskcache.h"
#include "llviewercontrol.h"
#include "llviewerinventory.h"
#include "llviewermenufile.h"
#include "llviewermessage.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llviewerstatsrecorder.h"
#include "llviewertexturelist.h"
#include "llvolume.h"
#include "llvolumemgr.h"
#include "llvovolume.h"
#include "llworld.h"
#include "material_codes.h"
#include "pipeline.h"
#include "llinventorymodel.h"
#include "llfoldertype.h"
#include "llviewerparcelmgr.h"
#include "lluploadfloaterobservers.h"
#include "bufferarray.h"
#include "bufferstream.h"
#include "llfasttimer.h"
#include "llcorehttputil.h"
#include "lltrans.h"
#include "llstatusbar.h"
#include "llinventorypanel.h"
#include "lluploaddialog.h"
#include "llfloaterreg.h"
#include "llvoavatarself.h"
#include "llskinningutil.h"
#include "lljointnumtable.h"

#include "boost/iostreams/device/array.hpp"
#include "boost/iostreams/stream.hpp"
#include "boost/lexical_cast.hpp"
// <FS:Beq pp Rye> Reduce temporaries and copes in decoding mesh headers
#include <boost/iostreams/device/array.hpp>
#include <boost/iostreams/stream.hpp>

#include <boost/container/small_vector.hpp>
#include <boost/unordered/unordered_flat_map.hpp>
#include <map>
#include <optional>
#include <random>
#include <set>
// </FS:Beq pp Rye>

#ifndef LL_WINDOWS
#include "netdb.h"
#endif

#include "llviewernetwork.h"

// Purpose
//
//   The purpose of this module is to provide access between the viewer
//   and the asset system as regards to mesh objects.
//
//   * High-throughput download of mesh assets from servers while
//     following best industry practices for network profile.
//   * Reliable expensing and upload of new mesh assets.
//   * Recovery and retry from errors when appropriate.
//   * Decomposition of mesh assets for preview and uploads.
//   * And most important:  all of the above without exposing the
//     main thread to stalls due to deep processing or thread
//     locking actions.  In particular, the following operations
//     on LLMeshRepository are very averse to any stalls:
//     * loadMesh
//     * search in mMeshHeader (For structural details, see:
//       http://wiki.secondlife.com/wiki/Mesh/Mesh_Asset_Format)
//     * notifyLoadedMeshes
//     * getSkinInfo
//
// Threads
//
//   main     Main rendering thread, very sensitive to locking and other stalls
//   repo     Overseeing worker thread associated with the LLMeshRepoThread class
//   decom    Worker thread for mesh decomposition requests
//   core     HTTP worker thread:  does the work but doesn't intrude here
//   uploadN  0-N temporary mesh upload threads (0-1 in practice)
//
// Sequence of Operations
//
//   What follows is a description of the retrieval of one LOD for
//   a new mesh object.  Work is performed by a series of short, quick
//   actions distributed over a number of threads.  Each is meant
//   to proceed without stalling and the whole forms a deep request
//   pipeline to achieve throughput.  Ellipsis indicates a return
//   or break in processing which is resumed elsewhere.
//
//         main thread         repo thread (run() method)
//
//         loadMesh() invoked to request LOD
//           append LODRequest to mPendingRequests
//         ...
//         other mesh requests may be made
//         ...
//         notifyLoadedMeshes() invoked to stage work
//           append HeaderRequest to mHeaderReqQ
//         ...
//                             scan mHeaderReqQ
//                             issue 4096-byte GET for header
//                             ...
//                             onCompleted() invoked for GET
//                               data copied
//                               headerReceived() invoked
//                                 LLSD parsed
//                                 mMeshHeader updated
//                                 scan mPendingLOD for LOD request
//                                 push LODRequest to mLODReqQ
//                             ...
//                             scan mLODReqQ
//                             fetchMeshLOD() invoked
//                               issue Byte-Range GET for LOD
//                             ...
//                             onCompleted() invoked for GET
//                               data copied
//                               lodReceived() invoked
//                                 unpack data into LLVolume
//                                 append LoadedMesh to mLoadedQ
//                             ...
//         notifyLoadedMeshes() invoked again
//           scan mLoadedQ
//           notifyMeshLoaded() for LOD
//             setMeshAssetLoaded() invoked for system volume
//             notifyMeshLoaded() invoked for each interested object
//         ...
//
// Mutexes
//
//   LLMeshRepository::mMeshMutex
//   LLMeshRepoThread::mMutex
//   LLMeshRepoThread::mHeaderMutex
//   LLMeshRepoThread::mWake (MeshRepoWake)
//   LLPhysicsDecomp::mSignal (LLCondition)
//   LLPhysicsDecomp::mMutex
//   LLMeshUploadThread::mMutex
//
// Mutex Order Rules
//
//   1.  LLMeshRepoThread::mMutex before LLMeshRepoThread::mHeaderMutex
//   2.  LLMeshRepository::mMeshMutex before LLMeshRepoThread::mMutex
//   (There are more rules, haven't been extracted.)
//
// Data Member Access/Locking
//
//   Description of how shared access to static and instance data
//   members is performed.  Each member is followed by the name of
//   the mutex, if any, covering the data and then a list of data
//   access models each of which is a triplet of the following form:
//
//     {ro, wo, rw}.{main, repo, any}.{mutex, none}
//     Type of access:  read-only, write-only, read-write.
//     Accessing thread or 'any'
//     Relevant mutex held during access (several may be held) or 'none'
//
//   A careful eye will notice some unsafe operations.  Many of these
//   have an alibi of some form.  Several types of alibi are identified
//   and listed here:
//
//     [0]  No alibi.  Probably unsafe.
//     [1]  Single-writer, self-consistent readers.  Old data must
//          be tolerated by any reader but data will come true eventually.
//     [2]  Like [1] but provides a hint about thread state.  These
//          may be unsafe.
//     [3]  empty() check outside of lock.  Can me made safish when
//          done in double-check lock style.  But this depends on
//          std:: implementation and memory model.
//     [4]  Appears to be covered by a mutex but doesn't need one.
//     [5]  Read of a double-checked lock.
//     [6]  mPendingMutex, then mMutex when both are held (never the other way round); never together with
//          mLoadedMutex or mHeaderMutex.
//     [7]  mLoadedMutex is held alone for these (never together with mPendingMutex or mMutex).  The main thread
//          only try-locks it for mFailedAskQ.
//
//   So, in addition to documentation, take this as a to-do/review
//   list and see if you can improve things.  For porters to non-x86
//   architectures, the weaker memory models will make these platforms
//   probabilistically more susceptible to hitting race conditions.
//   True here and in other multi-thread code such as texture fetching.
//   (Strong memory models make weak programmers.  Weak memory models
//   make strong programmers.  Ref:  arm, ppc, mips, alpha)
//
//   LLMeshRepository:
//
//     sBytesReceived                  none            rw.repo.none, ro.main.none [1]
//     sMeshRequestCount               "
//     sHTTPRequestCount               "
//     sHTTPLargeRequestCount          "
//     sHTTPRetryCount                 "
//     sHTTPErrorCount                 "
//     sLODPending                     mMeshMutex [4]  rw.main.mMeshMutex
//     sLODProcessing                  Repo::mMutex    rw.any.Repo::mMutex
//     sCacheBytesRead                 none            rw.repo.none, ro.main.none [1]
//     sCacheBytesWritten              "
//     sCacheReads                     "
//     sCacheWrites                    "
//     mLoadingMeshes                  mMeshMutex      rw.main, ro.repo under mMeshMutex (tokens/counts only)
//     mSkinMap                        none            rw.main.none
//     mDecompositionMap               none            rw.main.none
//     mPendingRequests                mMeshMutex [4]  rw.main.mMeshMutex
//     mLoadingSkins                   mMeshMutex      rw.main.mMeshMutex, rw.repo.mMeshMutex (header prefetch)
//     mSkinInFlight                   mMeshMutex      rw.any.mMeshMutex
//     mLoadingDecompositions          mMeshMutex [4]  rw.main.mMeshMutex
//     mPendingDecompositionRequests   mMeshMutex [4]  rw.main.mMeshMutex
//     mLoadingPhysicsShapes           mMeshMutex [4]  rw.main.mMeshMutex
//     mPendingPhysicsShapeRequests    mMeshMutex [4]  rw.main.mMeshMutex
//     mUploads                        none            rw.main.none (upload thread accessing objects)
//     mUploadWaitList                 none            rw.main.none (upload thread accessing objects)
//     mInventoryQ                     mMeshMutex [4]  rw.main.mMeshMutex, ro.main.none [5]
//     mUploadErrorQ                   mMeshMutex      rw.main.mMeshMutex, rw.any.mMeshMutex
//     mGetMeshVersion                 none            rw.main.none
//
//   LLMeshRepoThread:
//
//     sActiveHeaderRequests    mMutex        rw.any.mMutex, ro.repo.none [1]
//     sActiveLODRequests       mMutex        rw.any.mMutex, ro.repo.none [1]
//     sRequestHighWater        atomic        wo.main, ro.repo (relaxed; also sRequestLowWater, ro.any)
//     sRequestWaterLevel       atomic        wo.repo, ro.any (relaxed; statistics only)
//     mMeshHeader              mHeaderMutex  rw.repo.mHeaderMutex, ro.main.mHeaderMutex, ro.main.none [0]
//     mSkinRequests            mMutex        rw.any.mMutex
//     mSkinInfoQ, mSkinUnavailableQ mLoadedMutex rw.any.mLoadedMutex
//     mDecompositionRequests   mMutex        rw.any.mMutex
//     mPhysicsShapeRequests    mMutex        rw.any.mMutex
//     mDecompositionQ          mLoadedMutex  rw.any.mLoadedMutex
//     mPhysicsQ                mLoadedMutex  rw.any.mLoadedMutex
//     mHeaderReqQ              mMutex        rw.any.mMutex
//     mLODReqQ                 mMutex        rw.any.mMutex
//     mCachedLODs              none          rw.repo.none
//     mCacheReads              own mutex     rw.repo, rw.pool (held alone)
//     mUnavailableQ            mLoadedMutex  rw.any.mLoadedMutex
//     mLoadedQ                 mLoadedMutex  rw.any.mLoadedMutex
//     mPendingLOD              mMutex        rw.repo.mPendingMutex, rw.any.mPendingMutex
//     mGaveUp                  mPendingMutex rw.repo.mPendingMutex, rw.any.mPendingMutex [6]
//     mPhysicsHeaderWait       mPendingMutex rw.repo.mPendingMutex [6]
//     mFailedAskQ              mLoadedMutex  rw.repo.mLoadedMutex, rw.main.mLoadedMutex (try-lock only, a busy
//                                            mutex skips the pass) [7]
//     mAskFailures             mLoadedMutex  rw.repo.mLoadedMutex, rw.any.mLoadedMutex [7]
//     mGetMeshCapability       mMutex        rw.main.mMutex, ro.repo.mMutex (was:  [0])
//     mGetMesh2Capability      mMutex        rw.main.mMutex, ro.repo.mMutex (was:  [0])
//     mGetMeshVersion          mMutex        rw.main.mMutex, ro.repo.mMutex
//     mHttp*                   none          rw.repo.none
//
//   LLMeshUploadThread:
//
//     mDiscarded               mMutex        rw.main.mMutex, ro.uploadN.none [1]
//     ... more ...
//
// QA/Development Testing
//
//   Debug variable 'MeshUploadFakeErrors' takes a mask of bits that will
//   simulate an error on fee query or upload.  Defined bits are:
//
//   0x01            Simulate application error on fee check reading
//                   response body from file "fake_upload_error.xml"
//   0x02            Same as 0x01 but for actual upload attempt.
//   0x04            Simulate a transport problem on fee check with a
//                   locally-generated 500 status.
//   0x08            As with 0x04 but for the upload operation.
//
//   For major changes, see the LL_MESH_FASTTIMER_ENABLE below and
//   instructions for looking for frame stalls using fast timers.
//
// *TODO:  Work list for followup actions:
//   * Review anything marked as unsafe above, verify if there are real issues.
//   * On upload failures, make more information available to the alerting
//     dialog.  Get the structured information going into the log into a
//     tree there.
//   * Header parse failures come without much explanation.  Elaborate.
//   * Work queue for uploads?  Any need for this or is the current scheme good
//     enough?
//   * Move data structures holding mesh data used by main thread into main-
//     thread-only access so that no locking is needed.  May require duplication
//     of some data so that worker thread has a minimal data set to guide
//     operations.
//
// --------------------------------------------------------------------------
//                    Development/Debug/QA Tools
//
// Enable here or in build environment to get fasttimer data on mesh fetches.
//
// Typically, this is used to perform A/B testing using the
// fasttimer console (shift-ctrl-9).  This is done by looking
// for stalls due to lock contention between the main thread
// and the repository and HTTP code.  In a release viewer,
// these appear as ping-time or worse spikes in frame time.
// With this instrumentation enabled, a stall will appear
// under the 'Mesh Fetch' timer which will be either top-level
// or under 'Render' time.

static LLFastTimer::DeclareTimer FTM_MESH_FETCH("Mesh Fetch");

// Random failure testing for development/QA.
//
// Set the MESH_*_FAILED macros to either 'false' or to
// an invocation of MESH_RANDOM_NTH_TRUE() with some
// suitable number.  In production, all must be false.
//
// Example:
// #define  MESH_HTTP_RESPONSE_FAILED               MESH_RANDOM_NTH_TRUE(9)

// 1-in-N calls will test true
#define MESH_RANDOM_NTH_TRUE(_N)                ( ll_rand(S32(_N)) == 0 )

#define MESH_HTTP_RESPONSE_FAILED               false
#define MESH_HEADER_PROCESS_FAILED              false
#define MESH_LOD_PROCESS_FAILED                 false
#define MESH_SKIN_INFO_PROCESS_FAILED           false
#define MESH_DECOMP_PROCESS_FAILED              false
#define MESH_PHYS_SHAPE_PROCESS_FAILED          false

// --------------------------------------------------------------------------


LLMeshRepository gMeshRepo;

constexpr U32 CACHE_PREAMBLE_VERSION = 1;
constexpr S32 CACHE_PREAMBLE_SIZE = sizeof(U32) * 3; //version, header_size, flags
constexpr S32 MESH_HEADER_SIZE = 4096;                      // Important:  assumption is that headers fit in this space

// <FS:Ansariel> [UDP Assets]
const S32 REQUEST_HIGH_WATER_MIN = 32;                  // Limits for GetMesh regions
const S32 REQUEST_HIGH_WATER_MAX = 150;                 // Should remain under 2X throttle
const S32 REQUEST_LOW_WATER_MIN = 16;
const S32 REQUEST_LOW_WATER_MAX = 75;
// </FS:Ansariel> [UDP Assets]

constexpr S32 REQUEST2_HIGH_WATER_MIN = 32;                 // Limits for GetMesh2 regions
constexpr S32 REQUEST2_HIGH_WATER_MAX = 100;
constexpr S32 REQUEST2_LOW_WATER_MIN = 16;
constexpr S32 REQUEST2_LOW_WATER_MAX = 50;

constexpr U32 LARGE_MESH_FETCH_THRESHOLD = 1U << 21;        // Size at which requests goes to narrow/slow queue
constexpr long SMALL_MESH_XFER_TIMEOUT = 120L;              // Seconds to complete xfer, small mesh downloads
constexpr long LARGE_MESH_XFER_TIMEOUT = 600L;              // Seconds to complete xfer, large downloads

// Every mesh request (header, LOD, skin, physics shape and decomposition) is retried by the one rule in
// llmeshretry.h (owner, 2026-12-25): after a transient failure up to 9 more times, the wait doubling from 0.5 s to
// 64 s, none planned once 180 s have passed since the first failure, then given up.  It is the only retry: the mesh GETs
// tell llcorehttp not to retry (see LLMeshRepoThread's HTTP options), so a round is one attempt.
// A random number in [0, 1] for the wait jitter, from any thread
static double mesh_retry_jitter_unit()
{
    thread_local std::mt19937 generator{ std::random_device{}() };
    return std::uniform_real_distribution<double>(0.0, 1.0)(generator);
}

// Would normally like to retry on uploads as some
// retryable failures would be recoverable.  Unfortunately,
// the mesh service is using 500 (retryable) rather than
// 400/bad request (permanent) for a bad payload and
// retrying that just leads to revocation of the one-shot
// cap which then produces a 404 on retry destroying some
// (occasionally) useful error information.  We'll leave
// upload retries to the user as in the past.  SH-4667.
constexpr long UPLOAD_RETRY_LIMIT = 0L;

// Maximum mesh version to support.  Three least significant digits are reserved for the minor version,
// with major version changes indicating a format change that is not backwards compatible and should not
// be parsed by viewers that don't specifically support that version. For example, if the integer "1" is
// present, the version is 0.001. A viewer that can parse version 0.001 can also parse versions up to 0.999,
// but not 1.0 (integer 1000).
// See wiki at https://wiki.secondlife.com/wiki/Mesh/Mesh_Asset_Format
constexpr S32 MAX_MESH_VERSION = 999;

//<FS:TS> FIRE-11451: Cap concurrent mesh requests at a sane value
const U32 MESH_CONCURRENT_REQUEST_LIMIT = 64;  // upper limit
const U32 MESH2_CONCURRENT_REQUEST_LIMIT = 32;  // upper limit
//</FS:TS> FIRE-11451

U32 LLMeshRepository::sBytesReceived = 0;
U32 LLMeshRepository::sMeshRequestCount = 0;
U32 LLMeshRepository::sHTTPRequestCount = 0;
U32 LLMeshRepository::sHTTPLargeRequestCount = 0;
U32 LLMeshRepository::sHTTPRetryCount = 0;
U32 LLMeshRepository::sHTTPErrorCount = 0;
U32 LLMeshRepository::sLODProcessing = 0;
U32 LLMeshRepository::sLODPending = 0;

U32 LLMeshRepository::sCacheBytesRead = 0;
std::atomic<U32> LLMeshRepository::sCacheBytesWritten = 0;
U32 LLMeshRepository::sCacheBytesHeaders = 0;
U32 LLMeshRepository::sCacheBytesSkins = 0;
U32 LLMeshRepository::sCacheBytesDecomps = 0;
U32 LLMeshRepository::sCacheReads = 0;
std::atomic<U32> LLMeshRepository::sCacheWrites = 0;
U32 LLMeshRepository::sMaxLockHoldoffs = 0;

LLDeadmanTimer LLMeshRepository::sQuiescentTimer(15.0, false);  // true -> gather cpu metrics

namespace {
    // The NoOpDeletor is used when passing certain objects (generally the LLMeshUploadThread)
    // in a smart pointer below for passage into the LLCore::Http libararies.
    // When the smart pointer is destroyed,  no action will be taken since we
    // do not in these cases want the object to be destroyed at the end of the call.
    //
    // *NOTE$: Yes! It is "Deletor"
    // http://english.stackexchange.com/questions/4733/what-s-the-rule-for-adding-er-vs-or-when-nouning-a-verb
    // "delete" derives from Latin "deletus"

    void NoOpDeletor(LLCore::HttpHandler *)
    { /*NoOp*/ }
}

static S32 dump_num = 0;
std::string make_dump_name(std::string prefix, S32 num)
{
    return prefix + std::to_string(num) + std::string(".xml");
}
void dump_llsd_to_file(const LLSD& content, std::string filename);
LLSD llsd_from_file(std::string filename);

const std::string header_lod[] =
{
    "lowest_lod",
    "low_lod",
    "medium_lod",
    "high_lod"
};
const char * const LOG_MESH = "Mesh";

// Static data and functions to measure mesh load
// time metrics for a new region scene.
static unsigned int metrics_teleport_start_count = 0;
boost::signals2::connection metrics_teleport_started_signal;
static void teleport_started();

void on_new_single_inventory_upload_complete(
    LLAssetType::EType asset_type,
    LLInventoryType::EType inventory_type,
    const std::string inventory_type_string,
    const LLUUID& item_folder_id,
    const std::string& item_name,
    const std::string& item_description,
    const LLSD& server_response,
    S32 upload_price);


//get the number of bytes resident in memory for given volume
U32 get_volume_memory_size(const LLVolume* volume)
{
    U32 indices = 0;
    U32 vertices = 0;

    for (S32 i = 0; i < volume->getNumVolumeFaces(); ++i)
    {
        const LLVolumeFace& face = volume->getVolumeFace(i);
        indices += face.mNumIndices;
        vertices += face.mNumVertices;
    }


    return indices*2+vertices*11+sizeof(LLVolume)+sizeof(LLVolumeFace)*volume->getNumVolumeFaces();
}

void get_vertex_buffer_from_mesh(LLCDMeshData& mesh, LLModel::PhysicsMesh& res, F32 scale = 1.f)
{
    res.mPositions.clear();
    res.mNormals.clear();

    const F32* v = mesh.mVertexBase;

    if (mesh.mIndexType == LLCDMeshData::INT_16)
    {
        U16* idx = (U16*) mesh.mIndexBase;
        for (S32 j = 0; j < mesh.mNumTriangles; ++j)
        {
            F32* mp0 = (F32*) ((U8*)v+idx[0]*mesh.mVertexStrideBytes);
            F32* mp1 = (F32*) ((U8*)v+idx[1]*mesh.mVertexStrideBytes);
            F32* mp2 = (F32*) ((U8*)v+idx[2]*mesh.mVertexStrideBytes);

            idx = (U16*) (((U8*)idx)+mesh.mIndexStrideBytes);

            LLVector3 v0(mp0);
            LLVector3 v1(mp1);
            LLVector3 v2(mp2);

            LLVector3 n = (v1-v0)%(v2-v0);
            n.normalize();

            res.mPositions.push_back(v0*scale);
            res.mPositions.push_back(v1*scale);
            res.mPositions.push_back(v2*scale);

            res.mNormals.push_back(n);
            res.mNormals.push_back(n);
            res.mNormals.push_back(n);
        }
    }
    else
    {
        U32* idx = (U32*) mesh.mIndexBase;
        for (S32 j = 0; j < mesh.mNumTriangles; ++j)
        {
            F32* mp0 = (F32*) ((U8*)v+idx[0]*mesh.mVertexStrideBytes);
            F32* mp1 = (F32*) ((U8*)v+idx[1]*mesh.mVertexStrideBytes);
            F32* mp2 = (F32*) ((U8*)v+idx[2]*mesh.mVertexStrideBytes);

            idx = (U32*) (((U8*)idx)+mesh.mIndexStrideBytes);

            LLVector3 v0(mp0);
            LLVector3 v1(mp1);
            LLVector3 v2(mp2);

            LLVector3 n = (v1-v0)%(v2-v0);
            n.normalize();

            res.mPositions.push_back(v0*scale);
            res.mPositions.push_back(v1*scale);
            res.mPositions.push_back(v2*scale);

            res.mNormals.push_back(n);
            res.mNormals.push_back(n);
            res.mNormals.push_back(n);
        }
    }
}

void RequestStats::updateTime()
{
    if (mRetries == 0)
    {
        mFirstFailureAt = LLTimer::getTotalSeconds();
    }
    mRetries++;
    delayFor(static_cast<F32>(LLMeshRetry::reaskDelay(mRetries, mesh_retry_jitter_unit())));
}

void RequestStats::delayFor(F32 seconds)
{
    mReadyAt = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<F32>(seconds));
}

bool RequestStats::canRetry() const
{
    F64 since_first_failure = 0.0;
    if (mRetries > 0)
    {
        const F64 now = LLTimer::getTotalSeconds();
        since_first_failure = now - mFirstFailureAt;
    }
    return LLMeshRetry::mayReask(mRetries + 1, since_first_failure);
}

bool RequestStats::isDelayed(Clock::time_point& next_wake) const
{
    if (mReadyAt <= Clock::now())
    {
        return false;
    }
    next_wake = std::min(next_wake, mReadyAt);
    return true;
}

// How urgent an object's mesh and skin are, greatest first (owner, 2026-12-26): the user's own avatar, then the other
// people from the nearest to the farthest. Scenery takes its place among them by its size and distance. The distance is
// measured from the camera now: the one kept on the drawable is only renewed while it is in view.
F32 calculate_score(LLVOVolume* object)
{
    constexpr F32 OWN_AVATAR_SCORE = 1.e6f;
    constexpr F32 PERSON_SIZE = 2.5f; // the same for everyone: a pose or a wide outfit must not put a farther person first
    if (!object)
    {
        return -1.f;
    }
    LLDrawable* drawable = object->mDrawable;
    if (object->isAttachment() || (drawable && drawable->isState(LLDrawable::RIGGED)))
    {
        LLVOAvatar* avatar = object->getAvatar();
        LLVOAvatar* wearer = avatar && avatar->isControlAvatar() ? avatar->getAttachedAvatar() : avatar;
        if (wearer && wearer->isSelf())
        {
            return OWN_AVATAR_SCORE;
        }
        // a worn animated object goes with its wearer
        LLDrawable* av_drawable = wearer ? wearer->mDrawable.get() : avatar ? avatar->mDrawable.get() : nullptr;
        if (av_drawable && av_drawable->getEntry())
        {
            F32 size = PERSON_SIZE;
            if (!wearer)
            {
                // a free-standing animated object, see LLVOVolume::calcLOD()
                const LLVector3* box = avatar->getLastAnimExtents();
                size = (box[1] - box[0]).magVec() * 0.5f;
            }
            const LLVector3 pos(av_drawable->getPositionGroup().getF32ptr());
            return size / llmax((pos - LLViewerCamera::getInstance()->getOrigin()).magVec(), 1.f);
        }
    }
    if (!drawable || object->isAttachment())
    {
        return -1.f; // not placed yet, or its wearer is not
    }
    return drawable->getRadius() / llmax(drawable->mDistanceWRTCamera, 1.f);
}

// A dead volume stays registered until it is deleted.
static bool wants_mesh(const LLVOVolume* vobj, const LLUUID& mesh_id)
{
    return !vobj->isDead() && vobj->getVolume() && vobj->getVolume()->getParams().isMeshSculpt() && vobj->getMeshID() == mesh_id;
}

MeshDemand PendingRequestBase::demand() const
{
    return mTrackedData->mDemand;
}

// Main thread only, under mMeshMutex. Only a change of orientation needs
// a recount. Normal joins and departures update the count directly.
void MeshLoadData::selectOrientation(const LLVolumeParams& params)
{
    if (matchesOrientation(params)) return;
    mOrientation = params.getSculptType() & LL_SCULPT_FLAG_MASK;
    mMatching = 0;
    mVolumes.each([&](const LLVOVolume* object)
    {
        const auto* volume = object->getVolume();
        if (volume && matchesOrientation(volume->getParams())) ++mMatching;
    });
}

MeshDemand PendingRequestLOD::markIssued()
{
    // The original requester may have left before this dispatch slot.
    if (const auto* live = mTrackedData->mVolumes.first(
            [&](const LLVOVolume* object) { return wants_mesh(object, mId); }))
    {
        const auto& params = live->getVolume()->getParams();
        if (params.getSculptType() != mMeshParams.getSculptType())
        {
            mMeshParams = params;
            mTrackedData->selectOrientation(params);
        }
    }
    else return 0; // Every subscriber died or changed mesh before the dispatch slot.
    mTrackedData->mIssued = demand();
    return mTrackedData->mIssued;
}

void PendingRequestBase::updateScore()
{
    mScore = 0;
    if (mTrackedData)
    {
        mTrackedData->mVolumes.each([&](LLVOVolume* volume)
        {
            F32 cur_score = calculate_score(volume);
            if (cur_score > 0)
            {
                mScore = llmax(mScore, cur_score);
            }
        });
    }
}

LLViewerFetchedTexture* LLMeshUploadThread::FindViewerTexture(const LLImportMaterial& material)
{
    LLPointer< LLViewerFetchedTexture > * ppTex = static_cast< LLPointer< LLViewerFetchedTexture > * >(material.mOpaqueData);
    return ppTex ? (*ppTex).get() : NULL;
}

std::atomic<S32> LLMeshRepoThread::sActiveHeaderRequests = 0;
std::atomic<S32> LLMeshRepoThread::sActiveLODRequests = 0;
std::atomic<S32> LLMeshRepoThread::sActiveSkinRequests = 0;
std::atomic<S32> LLMeshRepoThread::sRequestLowWater{REQUEST2_LOW_WATER_MIN};
std::atomic<S32> LLMeshRepoThread::sRequestHighWater{REQUEST2_HIGH_WATER_MIN};
std::atomic<S32> LLMeshRepoThread::sRequestWaterLevel{0};

// Base handler class for all mesh users of llcorehttp.
// This is roughly equivalent to a Responder class in
// traditional LL code.  The base is going to perform
// common response/data handling in the inherited
// onCompleted() method.  Derived classes, one for each
// type of HTTP action, define processData() and
// processFailure() methods to customize handling and
// error messages.
//
// LLCore::HttpHandler
//   LLMeshHandlerBase
//     LLMeshHeaderHandler
//     LLMeshLODHandler
//     LLMeshSkinInfoHandler
//     LLMeshDecompositionHandler
//     LLMeshPhysicsShapeHandler
//   LLMeshUploadThread

class LLMeshHandlerBase : public LLCore::HttpHandler,
    public std::enable_shared_from_this<LLMeshHandlerBase>
{
public:
    typedef std::shared_ptr<LLMeshHandlerBase> ptr_t;

    LOG_CLASS(LLMeshHandlerBase);
    LLMeshHandlerBase(U32 offset, U32 requested_bytes, const RequestStats& stats = RequestStats())
        : LLCore::HttpHandler(),
          mMeshParams(),
          mProcessed(false),
          mHasDataOwnership(true),
          mHttpHandle(LLCORE_HTTP_HANDLE_INVALID),
          mOffset(offset),
          mRequestedBytes(requested_bytes),
          mStats(stats)
        {}

    virtual ~LLMeshHandlerBase() = default;

    LLMeshHandlerBase(const LLMeshHandlerBase &) = delete;
    LLMeshHandlerBase& operator=(const LLMeshHandlerBase&) = delete;

public:
    virtual void onCompleted(LLCore::HttpHandle handle, LLCore::HttpResponse * response);
    virtual void processData(LLCore::BufferArray * body, S32 body_offset, U8 * data, S32 data_size) = 0;
    virtual void processFailure(LLCore::HttpStatus status) = 0;

public:
    LLVolumeParams mMeshParams;
    bool mProcessed;
    LLCore::HttpHandle mHttpHandle;
    U32 mOffset;
    U32 mRequestedBytes;

    // Retry state of the request this handler serves.  A transient failure (see isTransientFailure) is queued
    // again with the backed-off stats until RequestStats::canRetry() says no, see retryStats().
    RequestStats mStats;

public:
    // The simulator has no mesh data to give: 404 (not found), 410 (gone) and any other 4xx that is not in the
    // transient list (see llmeshretry.h) are final.  A final failure is remembered as "no data" and not asked again;
    // Reset Mesh LOD alone asks again for a skin.
    static bool isFinalHttpFailure(const LLCore::HttpStatus& status)
    {
        return status.isHttpStatus() && LLMeshRetry::isFinalHttpCode(status.getType());
    }

    // A failure that may pass on another try: a transport problem or 5xx/499 (HttpStatus::isRetryable), and the
    // HTTP answers 403, 408, 425 and 429.  Nothing else is transient.
    static bool isTransientFailure(const LLCore::HttpStatus& status)
    {
        return status.isRetryable()
            || (status.isHttpStatus() && LLMeshRetry::isTransientHttpCode(status.getType()));
    }

protected:
    // true, with the stats for the new request filled in, if a request that failed with this status should be
    // tried again (thread: repo)
    bool retryStats(const LLCore::HttpStatus& status, RequestStats& stats) const
    {
        if (!isTransientFailure(status) || !mStats.canRetry())
        {
            return false;
        }
        stats = mStats;
        stats.updateTime();
        return true;
    }

    bool mHasDataOwnership = true;
};


// Subclass for header fetches.
//
// Thread:  repo
class LLMeshHeaderHandler : public LLMeshHandlerBase
{
public:
    LOG_CLASS(LLMeshHeaderHandler);
    LLMeshHeaderHandler(const LLVolumeParams & mesh_params, U32 offset, U32 requested_bytes, const RequestStats& stats,
                        bool physics_only)
        : LLMeshHandlerBase(offset, requested_bytes, stats),
          mPhysicsOnly(physics_only)
    {
        mMeshParams = mesh_params;
        LLMeshRepoThread::incActiveHeaderRequests();
    }
    virtual ~LLMeshHeaderHandler();

    LLMeshHeaderHandler(const LLMeshHeaderHandler&) = delete;
    LLMeshHeaderHandler& operator=(const LLMeshHeaderHandler&) = delete;

public:
    virtual void processData(LLCore::BufferArray * body, S32 body_offset, U8 * data, S32 data_size);
    virtual void processFailure(LLCore::HttpStatus status);

private:
    // the header was asked for by LLMeshRepoThread::requestPhysicsHeader (mMeshParams only carries the mesh id)
    const bool mPhysicsOnly;
};


// Subclass for LOD fetches.
//
// Thread:  repo
class LLMeshLODHandler : public LLMeshHandlerBase
{
public:
    LOG_CLASS(LLMeshLODHandler);
    LLMeshLODHandler(const LLVolumeParams & mesh_params, S32 lod, U32 offset, U32 requested_bytes, const RequestStats& stats)
        : LLMeshHandlerBase(offset, requested_bytes, stats),
          mLOD(lod)
    {
            mMeshParams = mesh_params;
            LLMeshRepoThread::incActiveLODRequests();
        }
    virtual ~LLMeshLODHandler();

    LLMeshLODHandler(const LLMeshLODHandler&) = delete;
    LLMeshLODHandler& operator=(const LLMeshLODHandler&) = delete;

public:
    virtual void processData(LLCore::BufferArray * body, S32 body_offset, U8 * data, S32 data_size);
    virtual void processFailure(LLCore::HttpStatus status);

private:
    void processLod(U8* data, S32 data_size);

public:
    S32 mLOD;
};


// Subclass for skin info fetches.
//
// Thread:  repo
class LLMeshSkinInfoHandler : public LLMeshHandlerBase
{
public:
    LOG_CLASS(LLMeshSkinInfoHandler);
    LLMeshSkinInfoHandler(const LLUUID& id, U32 offset, U32 requested_bytes, const RequestStats& stats)
        : LLMeshHandlerBase(offset, requested_bytes, stats),
          mMeshID(id)
    {
        LLMeshRepoThread::incActiveSkinRequests();
    }
    virtual ~LLMeshSkinInfoHandler();

    LLMeshSkinInfoHandler(const LLMeshSkinInfoHandler&) = delete;
    LLMeshSkinInfoHandler& operator=(const LLMeshSkinInfoHandler&) = delete;

    void processSkin(U8* data, S32 data_size);

public:
    virtual void processData(LLCore::BufferArray * body, S32 body_offset, U8 * data, S32 data_size);
    virtual void processFailure(LLCore::HttpStatus status);

public:
    LLUUID mMeshID;
};


// Subclass for decomposition fetches.
//
// Thread:  repo
class LLMeshDecompositionHandler : public LLMeshHandlerBase
{
public:
    LOG_CLASS(LLMeshDecompositionHandler);
    LLMeshDecompositionHandler(const LLUUID& id, U32 offset, U32 requested_bytes)
        : LLMeshHandlerBase(offset, requested_bytes),
          mMeshID(id)
    {}
    virtual ~LLMeshDecompositionHandler();

    LLMeshDecompositionHandler(const LLMeshDecompositionHandler&) = delete;
    LLMeshDecompositionHandler& operator=(const LLMeshDecompositionHandler&) = delete;

public:
    virtual void processData(LLCore::BufferArray * body, S32 body_offset, U8 * data, S32 data_size);
    virtual void processFailure(LLCore::HttpStatus status);

public:
    LLUUID mMeshID;
};


// Subclass for physics shape fetches.
//
// Thread:  repo
class LLMeshPhysicsShapeHandler : public LLMeshHandlerBase
{
public:
    LOG_CLASS(LLMeshPhysicsShapeHandler);
    LLMeshPhysicsShapeHandler(const LLUUID& id, U32 offset, U32 requested_bytes)
        : LLMeshHandlerBase(offset, requested_bytes),
          mMeshID(id)
    {}
    virtual ~LLMeshPhysicsShapeHandler();

    LLMeshPhysicsShapeHandler(const LLMeshPhysicsShapeHandler&) = delete;
    LLMeshPhysicsShapeHandler& operator=(const LLMeshPhysicsShapeHandler&) = delete;

public:
    virtual void processData(LLCore::BufferArray * body, S32 body_offset, U8 * data, S32 data_size);
    virtual void processFailure(LLCore::HttpStatus status);

public:
    LLUUID mMeshID;
};


void log_upload_error(
    LLCore::HttpStatus status,
    const LLSD& content,
    const char * const stage,
    const std::string & model_name,
    const std::vector<std::string> & texture_filenames)
{
    // Add notification popup.
    LLSD args;
    std::string message = content["error"]["message"].asString();
    std::string identifier = content["error"]["identifier"].asString();
    args["MESSAGE"] = message;
    args["IDENTIFIER"] = identifier;
    args["LABEL"] = model_name;

    // Log details.
    LL_WARNS(LOG_MESH) << "Error in stage:  " << stage
                       << ", Reason:  " << status.toString()
                       << " (" << status.toTerseString() << ")" << LL_ENDL;

    std::ostringstream details;
    typedef std::unordered_set<std::string> mav_errors_set_t;
    mav_errors_set_t mav_errors;

    if (content.has("error"))
    {
        const LLSD& err = content["error"];
        LL_WARNS(LOG_MESH) << "error: " << err << LL_ENDL;
        LL_WARNS(LOG_MESH) << "  mesh upload failed, stage '" << stage
                           << "', error '" << err["error"].asString()
                           << "', message '" << err["message"].asString()
                           << "', id '" << err["identifier"].asString()
                           << "'" << LL_ENDL;

        if (err.has("errors"))
        {
            details << std::endl << std::endl;

            S32 error_num = 0;
            const LLSD& err_list = err["errors"];
            for (LLSD::array_const_iterator it = err_list.beginArray();
                 it != err_list.endArray();
                 ++it)
            {
                const LLSD& err_entry = *it;
                std::string message = err_entry["message"];

                if (message.length() > 0)
                {
                    mav_errors.insert(message);
                }

                LL_WARNS(LOG_MESH) << "  error[" << error_num << "]:" << LL_ENDL;
                for (LLSD::map_const_iterator map_it = err_entry.beginMap();
                     map_it != err_entry.endMap();
                     ++map_it)
                {
                    LL_WARNS(LOG_MESH) << "    " << map_it->first << ":  "
                                       << map_it->second << LL_ENDL;
                }
                error_num++;
            }
        }

        if (err.has("TextureIndex"))
        {
            S32 texture_index = err["TextureIndex"].asInteger();
            if (texture_index < texture_filenames.size())
            {
                args["MESSAGE"] = message + "\n" + texture_filenames[texture_index];
            }
            else
            {
                llassert(false); // figure out why or how texture wasn't in the list
                args["MESSAGE"] = message + llformat("\nTexture index: %d", texture_index);
            }
        }
    }
    else
    {
        LL_WARNS(LOG_MESH) << "Bad response to mesh request, no additional error information available." << LL_ENDL;
    }

    mav_errors_set_t::iterator mav_errors_it = mav_errors.begin();
    for (; mav_errors_it != mav_errors.end(); ++mav_errors_it)
    {
        std::string mav_details = "Mav_Details_" + *mav_errors_it;
        // <FS:Ansariel> Details error can be some message already.
        //details << "Message: '" << *mav_errors_it << "': " << LLTrans::getString(mav_details) << std::endl << std::endl;
        std::string translated_details;
        if (LLTrans::findString(translated_details, mav_details))
        {
            details << "Message: '" << *mav_errors_it << "': " << translated_details << std::endl << std::endl;
        }
        else
        {
            details << "Message: '" << *mav_errors_it << "'" << std::endl << std::endl;
        }
        // </FS:Ansariel>
    }

    std::string details_str = details.str();
    if (details_str.length() > 0)
    {
        args["DETAILS"] = details_str;
    }

    gMeshRepo.uploadError(args);
}

namespace mesh_cache
{
constexpr S32 skin = LLModel::NUM_LODS;
constexpr S32 convex = skin + 1;
constexpr S32 physics = skin + 2;
constexpr S32 max_body = (std::numeric_limits<S32>::max)() - CACHE_PREAMBLE_SIZE;

// Offsets in the asset include the binary header, but not the cache preamble.
bool range(const LLMeshHeader& header, S32 part, S32& offset, S32& size)
{
    if (part >= 0 && part < skin)
    {
        offset = header.mLodOffset[part];
        size = header.mLodSize[part];
    }
    else if (part == skin)
    {
        offset = header.mSkinOffset;
        size = header.mSkinSize;
    }
    else if (part == convex)
    {
        offset = header.mPhysicsConvexOffset;
        size = header.mPhysicsConvexSize;
    }
    else if (part == physics)
    {
        offset = header.mPhysicsMeshOffset;
        size = header.mPhysicsMeshSize;
    }
    else
    {
        return false;
    }
    if (header.mHeaderSize <= 0 || offset < 0 || size <= 0 ||
        static_cast<S64>(header.mHeaderSize) + offset + size > max_body)
    {
        return false;
    }
    offset += header.mHeaderSize;
    return true;
}

bool matches(const LLMeshHeader& header, S32 part, S32 offset, S32 size)
{
    S32 start, length;
    return range(header, part, start, length) && start == offset && length == size;
}

// Always close the handle, even after a short write. Publish to memory only
// after the final buffered write has succeeded. Keep the v1 byte layout.
bool finish(LLFILE* file, S32 header_size, U32 flags)
{
    const U32 words[] = { CACHE_PREAMBLE_VERSION, static_cast<U32>(header_size), flags };
    static_assert(sizeof(words) == CACHE_PREAMBLE_SIZE);
    const bool ok = fseek(file, 0, SEEK_SET) == 0 &&
                    fwrite(words, 1, sizeof(words), file) == sizeof(words);
    return LLFile::close(file) == 0 && ok;
}

bool initialize(const LLUUID& id, const LLMeshHeader& header, const U8* data, S32 available, U32& flags)
{
    const S32 bytes = header.mHeaderSize;
    if (!data || bytes <= 0 || bytes > available || bytes > max_body)
    {
        return false;
    }
    S32 extent = bytes;
    U32 included = 0;
    for (S32 part = 0; part <= physics; ++part)
    {
        S32 start, size;
        if (range(header, part, start, size))
        {
            extent = (std::max)(extent, start + size);
            if (start + size <= available)
            {
                included |= 1u << part;
            }
        }
    }

    const std::string path = LLDiskCache::metaDataToFilepath(id, LLAssetType::AT_MESH);
    LLFILE* file = LLFile::fopen(path, "w+b");
    if (!file)
    {
        return false;
    }
    // Leave the preamble invalid until the header and any inline ranges
    // are on disk. Reserve the tail without allocating a mesh-sized buffer.
    const S32 copied = (std::min)(available, extent);
    const U8 zero = 0;
    if (fseek(file, CACHE_PREAMBLE_SIZE, SEEK_SET) != 0 ||
        fwrite(data, 1, copied, file) != static_cast<size_t>(copied) ||
        (copied < extent && (fseek(file, CACHE_PREAMBLE_SIZE + extent - 1, SEEK_SET) != 0 ||
                             fwrite(&zero, 1, 1, file) != 1)) ||
        fflush(file) != 0)
    {
        LLFile::close(file);
        LLFile::remove(path);
        return false;
    }
    if (!finish(file, bytes, included))
    {
        LLFile::remove(path);
        return false;
    }
    flags = included;
    LLMeshRepository::sCacheBytesWritten += CACHE_PREAMBLE_SIZE + copied + (copied < extent);
    ++LLMeshRepository::sCacheWrites;
    return true;
}
} // namespace mesh_cache

std::mutex& LLMeshRepoThread::cacheLock(const LLUUID& id)
{
    return mCacheLocks[std::hash<LLUUID>{}(id) % mCacheLocks.size()];
}

bool LLMeshRepoThread::installMeshHeader(const LLUUID& id, LLMeshHeader& header,
                                         const U8* data, S32 data_size, bool from_cache)
{
    std::lock_guard guard(cacheLock(id));
    {
        LLMutexLock lock(mHeaderMutex);
        auto it = mMeshHeader.find(id);
        if (it != mMeshHeader.end() && it->second.mHeaderSize > 0 && !it->second.m404)
        {
            // A second visual/physics header must not truncate completed ranges.
            return false;
        }
    }
    if (from_cache && header.getFlags())
    {
        // A truncated legacy entry must not cause a large allocation on the
        // strength of a flag alone. Recheck the read itself after allocation.
        LLFileSystem file(id, LLAssetType::AT_MESH);
        const S32 bytes = file.getSize();
        U32 flags = header.getFlags();
        for (S32 part = 0; part <= mesh_cache::physics; ++part)
        {
            S32 offset, size;
            if ((flags & (1u << part)) && (!mesh_cache::range(header, part, offset, size) ||
                                          CACHE_PREAMBLE_SIZE + offset + size > bytes))
            {
                flags &= ~(1u << part);
            }
        }
        header.setFromFlags(flags);
    }
    else if (!from_cache && !header.m404)
    {
        U32 flags = 0;
        mesh_cache::initialize(id, header, data, data_size, flags);
        header.setFromFlags(flags);
    }
    LLMutexLock lock(mHeaderMutex);
    mMeshHeader.insert_or_assign(id, header);
    return true;
}

bool LLMeshRepoThread::readMeshHeader(const LLUUID& id, U8* data, S32 capacity, S32& bytes,
                                      S32& header_size, U32& flags)
{
    std::lock_guard guard(cacheLock(id));
    LLFileSystem file(id, LLAssetType::AT_MESH);
    const S32 size = file.getSize();
    if (!data || capacity < CACHE_PREAMBLE_SIZE || size <= CACHE_PREAMBLE_SIZE)
    {
        return false;
    }
    const S32 first = (std::min)({size, capacity, 4096});
    if (!file.read(data, first) || file.getLastBytesRead() != first)
    {
        return false;
    }
    U32 words[3];
    memcpy(words, data, sizeof(words));
    if (words[0] != CACHE_PREAMBLE_VERSION || !words[1] ||
        words[1] > static_cast<U32>((std::min)(size, capacity) - CACHE_PREAMBLE_SIZE))
    {
        return false;
    }
    header_size = static_cast<S32>(words[1]);
    flags = words[2];
    S32 total = first;
    if (header_size > first - CACHE_PREAMBLE_SIZE)
    {
        total = (std::min)(size, capacity);
        if (!file.read(data + first, total - first) || file.getLastBytesRead() != total - first)
        {
            return false;
        }
    }
    bytes = total - CACHE_PREAMBLE_SIZE;
    memmove(data, data + CACHE_PREAMBLE_SIZE, bytes);
    LLMeshRepository::sCacheBytesRead += total;
    ++LLMeshRepository::sCacheReads;
    return true;
}

bool LLMeshRepoThread::cacheMeshPart(const LLUUID& id, S32 part, S32 offset, S32 size,
                                     const U8* data, S32 available)
{
    if (!data || size <= 0 || available < size)
    {
        return false;
    }
    std::lock_guard guard(cacheLock(id));
    S32 header_size;
    U32 flags;
    {
        LLMutexLock lock(mHeaderMutex);
        auto it = mMeshHeader.find(id);
        if (it == mMeshHeader.end() || !mesh_cache::matches(it->second, part, offset, size))
        {
            return false;
        }
        header_size = it->second.mHeaderSize;
        flags = it->second.getFlags();
        if (flags & (1u << part))
        {
            return true;
        }
    }

    const std::string path = LLDiskCache::metaDataToFilepath(id, LLAssetType::AT_MESH);
    LLFILE* file = LLFile::fopen(path, "r+b");
    if (!file)
    {
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0 || ftell(file) < CACHE_PREAMBLE_SIZE + offset + size ||
        fseek(file, CACHE_PREAMBLE_SIZE + offset, SEEK_SET) != 0 ||
        fwrite(data, 1, size, file) != static_cast<size_t>(size) || fflush(file) != 0)
    {
        LLFile::close(file);
        return false;
    }
    flags |= 1u << part;
    const bool written = mesh_cache::finish(file, header_size, flags);
    if (!written)
    {
        // The metadata itself may be partial. A fresh reader must miss it.
        LLFile::remove(path);
    }
    LLMutexLock lock(mHeaderMutex);
    auto it = mMeshHeader.find(id);
    if (it == mMeshHeader.end())
    {
        return false;
    }
    if (!written)
    {
        it->second.setFromFlags(0);
        for (auto& revision : it->second.mCacheRevision)
        {
            ++revision;
        }
        return false;
    }
    it->second.setFromFlags(flags);
    LLMeshRepository::sCacheBytesWritten += size + CACHE_PREAMBLE_SIZE;
    ++LLMeshRepository::sCacheWrites;
    return true;
}

void LLMeshRepoThread::invalidateMeshPart(const LLUUID& id, S32 part, U32 revision)
{
    if (part < 0 || part > mesh_cache::physics)
    {
        return;
    }
    std::lock_guard guard(cacheLock(id));
    S32 header_size;
    U32 flags;
    {
        LLMutexLock lock(mHeaderMutex);
        auto it = mMeshHeader.find(id);
        if (it == mMeshHeader.end() || it->second.mCacheRevision[part] != revision)
        {
            return;
        }
        auto& header = it->second;
        flags = header.getFlags();
        if (!(flags & (1u << part)))
        {
            return;
        }
        flags &= ~(1u << part);
        header_size = header.mHeaderSize;
        header.setFromFlags(flags);
        ++header.mCacheRevision[part];
    }
    const std::string path = LLDiskCache::metaDataToFilepath(id, LLAssetType::AT_MESH);
    LLFILE* file = LLFile::fopen(path, "r+b");
    if (file && mesh_cache::finish(file, header_size, flags))
    {
        LLMeshRepository::sCacheBytesWritten += CACHE_PREAMBLE_SIZE;
        return;
    }
    LLFile::remove(path);
    LLMutexLock lock(mHeaderMutex);
    auto it = mMeshHeader.find(id);
    if (it != mMeshHeader.end())
    {
        it->second.setFromFlags(0);
        for (auto& generation : it->second.mCacheRevision)
        {
            ++generation;
        }
    }
}

bool LLMeshRepoThread::readMeshPart(const LLUUID& id, S32 part, S32 offset, S32 size, U8* data, U32& revision)
{
    if (!data)
    {
        return false;
    }
    {
        std::lock_guard guard(cacheLock(id));
        {
            LLMutexLock lock(mHeaderMutex);
            auto it = mMeshHeader.find(id);
            if (it == mMeshHeader.end() || !mesh_cache::matches(it->second, part, offset, size) ||
                !(it->second.getFlags() & (1u << part)))
            {
                return false;
            }
            revision = it->second.mCacheRevision[part];
        }
        LLFileSystem file(id, LLAssetType::AT_MESH);
        if (file.seek(CACHE_PREAMBLE_SIZE + offset, 0) && file.read(data, size) &&
            file.getLastBytesRead() == size)
        {
            LLMeshRepository::sCacheBytesRead += size;
            ++LLMeshRepository::sCacheReads;
            // Old caches can have a flag for an unwritten reservation.
            if (std::any_of(data, data + (std::min)(size, 1024), [](U8 byte) { return byte != 0; }))
            {
                return true;
            }
        }
    }
    invalidateMeshPart(id, part, revision);
    return false;
}

LLMeshRepoThread::LLMeshRepoThread()
: LLThread("mesh repo"),
  mHttpRequest(NULL),
  mHttpOptions(),
  mHttpLargeOptions(),
  mHttpHeaders(),
  mHttpPolicyClass(LLCore::HttpRequest::DEFAULT_POLICY_ID),
  mHttpLegacyPolicyClass(LLCore::HttpRequest::DEFAULT_POLICY_ID),
  // <FS:Ansariel> [UDP Assets]
  mHttpLargePolicyClass(LLCore::HttpRequest::DEFAULT_POLICY_ID),
  mLegacyGetMeshVersion(0),
  // <FS:Ansariel> [UDP Assets]
  mWorkQueue("MeshRepoThread", 1024*1024)
{
    LLAppCoreHttp & app_core_http(LLAppViewer::instance()->getAppCoreHttp());

    mMutex = new LLMutex();
    mHeaderMutex = new LLMutex();
    mLoadedMutex = new LLMutex();
    mPendingMutex = new LLMutex();
    mSkinMapMutex = new LLMutex();
    mHttpRequest = new LLCore::HttpRequest;
    mHttpOptions = std::make_shared<LLCore::HttpOptions>();
    mHttpOptions->setTransferTimeout(SMALL_MESH_XFER_TIMEOUT);
    mHttpLargeOptions = std::make_shared<LLCore::HttpOptions>();
    mHttpLargeOptions->setTransferTimeout(LARGE_MESH_XFER_TIMEOUT);
    mHttpOptions->setService(LLCore::HttpOptions::Service::Mesh);
    mHttpLargeOptions->setService(LLCore::HttpOptions::Service::Mesh);
    // The only retry of these GETs is the schedule of llmeshretry.h (owner, 2026-12-25).  llcorehttp's own retries
    // would run inside each of its rounds.  A Retry-After header only times those, so it is not used here.
    mHttpOptions->setRetries(0);
    mHttpLargeOptions->setRetries(0);
    mHttpHeaders = std::make_shared<LLCore::HttpHeaders>();
    mHttpHeaders->append(HTTP_OUT_HEADER_ACCEPT, HTTP_CONTENT_VND_LL_MESH);
    mHttpPolicyClass = app_core_http.getPolicy(LLAppCoreHttp::AP_MESH2);
    mHttpLegacyPolicyClass = app_core_http.getPolicy(LLAppCoreHttp::AP_MESH1); // <FS:Ansariel> [UDP Assets]
    mHttpLargePolicyClass = app_core_http.getPolicy(LLAppCoreHttp::AP_LARGE_MESH);

    // Lod processing is expensive due to the number of requests
    // and a need to do expensive cacheOptimize().
    mMeshThreadPool = std::make_unique<LL::ThreadPool>("MeshLodProcessing", 2);
    mMeshThreadPool->start();
}


LLMeshRepoThread::~LLMeshRepoThread()
{
    LL_INFOS(LOG_MESH) << "Small GETs issued:  " << LLMeshRepository::sHTTPRequestCount
                       << ", Large GETs issued:  " << LLMeshRepository::sHTTPLargeRequestCount
                       << ", Max Lock Holdoffs:  " << LLMeshRepository::sMaxLockHoldoffs
                       << LL_ENDL;

    mHttpRequestSet.clear();
    mHttpHeaders.reset();

    while (!mSkinInfoQ.empty())
    {
        llassert(mSkinInfoQ.front().mInfo->getNumRefs() == 1);
        mSkinInfoQ.pop_front();
    }

    while (!mDecompositionQ.empty())
    {
        delete mDecompositionQ.front();
        mDecompositionQ.pop_front();
    }

    while (!mPhysicsQ.empty())
    {
        delete mPhysicsQ.front();
        mPhysicsQ.pop_front();
    }

    delete mHttpRequest;
    mHttpRequest = nullptr;
    delete mMutex;
    mMutex = nullptr;
    delete mHeaderMutex;
    mHeaderMutex = nullptr;
    delete mLoadedMutex;
    mLoadedMutex = nullptr;
    delete mPendingMutex;
    mPendingMutex = nullptr;
    delete mSkinMapMutex;
    mSkinMapMutex = nullptr;
    delete[] mDiskCacheBuffer;
    mDiskCacheBuffer = nullptr;
}

void LLMeshRepoThread::run()
{
    LLCDResult res = LLConvexDecomposition::initThread();
    if (res != LLCD_OK && LLConvexDecomposition::isFunctional())
    {
        LL_WARNS(LOG_MESH) << "Convex decomposition unable to be loaded.  Expect severe problems." << LL_ENDL;
    }

    auto next_wake = RequestStats::Clock::time_point::max();
    while (!LLApp::isExiting() && mWake.wait(next_wake, !mHttpRequestSet.empty()))
    {
        next_wake = RequestStats::Clock::time_point::max();
        LL_PROFILE_ZONE_NAMED("mesh_thread_loop")

        if (LLApp::isExiting())
        {
            break;
        }

        // run mWorkQueue for up to 8ms
        static std::chrono::nanoseconds WorkTimeNanoSec{std::chrono::nanoseconds::rep(8 * 1000000) };
        mWorkQueue.runFor(WorkTimeNanoSec);

        if (! mHttpRequestSet.empty())
        {
            // Dispatch all HttpHandler notifications
            mHttpRequest->update(0L);
        }
        sRequestWaterLevel.store(static_cast<S32>(mHttpRequestSet.size()), std::memory_order_relaxed);            // Stats data update

        // one reading of the water mark for the whole pass: the main thread may change it at any time
        const size_t high_water = static_cast<size_t>(sRequestHighWater.load(std::memory_order_relaxed));

        // Until the main thread has stored a capability address nothing can be asked from a simulator.  Header, LOD
        // and skin requests then stay queued, and use up no retries: a request that is only waiting for the region
        // to come up has not failed.  (Once an address is known, a request that still has none to use, because the
        // region has no such capability, is not issued, backs off and ends in the normal retry limit.)
        const bool have_caps = hasCapabilities();

        // Producers append under mMutex. Only this thread removes items, so a
        // snapshot gives a safe upper bound on this pass without a second lock
        // per pop. Work arriving during a pass leaves the next wake pending.
        auto queued = [this](const auto& queue)
        {
            LLMutexLock lock(mMutex);
            return queue.size();
        };
        auto can_issue = [this, high_water]()
        {
            return !isShuttingDown() && mHttpRequestSet.size() < high_water;
        };

        // NOTE: order of queue processing intentionally favors LOD and Skin requests over header requests
        // Todo: we are processing mLODReqQ, mHeaderReqQ, mSkinRequests, mDecompositionRequests and mPhysicsShapeRequests
        // in relatively similar manners, remake code to simplify/unify the process,
        // like processRequests(&requestQ, fetchFunction); which does same thing for each element

        if (const auto count = have_caps && can_issue() ? queued(mSkinRequests) : 0)
        {
            std::vector<UUIDBasedRequest> waiting;
            for (size_t i = 0; i < count && can_issue(); ++i)
            {
                mMutex->lock();
                auto req = mSkinRequests.front();
                mSkinRequests.pop_front();
                mMutex->unlock();
                if (serviceSkin(req, next_wake))
                {
                    waiting.emplace_back(req);
                }
            }

            LLMutexLock lock(mMutex);
            mSkinRequests.insert(mSkinRequests.end(), waiting.begin(), waiting.end());
            mWaitingSkins = static_cast<S32>(waiting.size());
        }

        // Share one pass between deferred and newly discovered cache hits.
        // Keep checking fresh requests for HTTP work even when it runs out.
        S32 reads_left = refillCachedLODs();
        if (const auto count = have_caps && can_issue() ? queued(mLODReqQ) : 0)
        {
            std::list<LODRequest> incomplete;
            S32 waiting = 0;
            for (size_t i = 0; i < count && can_issue(); ++i)
            {
                mMutex->lock();
                LODRequest req = mLODReqQ.front();
                mLODReqQ.pop();
                LLMeshRepository::sLODProcessing--;
                mMutex->unlock();
                if (!retainLOD(req)) continue;
                if (req.isDelayed(next_wake))
                {
                    // failed to load before, wait a bit
                    incomplete.push_front(req);
                    ++waiting;
                }
                else if (!fetchMeshLOD(req, reads_left))
                {
                    if (req.canRetry())
                    {
                        // failed, resubmit
                        req.updateTime();
                        req.isDelayed(next_wake);
                        incomplete.push_front(req);
                        ++waiting;
                    }
                    else
                    {
                        // too many fails
                        failLOD(req.mMeshParams, req.mLOD, req, true);
                        LL_WARNS() << "Failed to load " << req.mMeshParams << " , skip" << LL_ENDL;
                    }
                }
            }

            LLMutexLock locker(mMutex);
            for (std::list<LODRequest>::iterator iter = incomplete.begin(); iter != incomplete.end(); iter++)
            {
                mLODReqQ.push(*iter);
                ++LLMeshRepository::sLODProcessing;
            }
            mWaitingLODs = waiting;
        }
        if (!reads_left && !mCachedLODs.empty() && mCacheReads.resumeOrWait(mCachedLODs.front().mSize))
        {
            // Credits already returned, or every post completed inline.
            mWake.signal();
        }

        if (const auto count = have_caps && can_issue() ? queued(mHeaderReqQ) : 0)
        {
            std::list<HeaderRequest> incomplete;
            S32 waiting = 0;
            for (size_t i = 0; i < count && can_issue(); ++i)
            {
                mMutex->lock();
                HeaderRequest req = mHeaderReqQ.front();
                mHeaderReqQ.pop();
                mMutex->unlock();
                if (!retainHeader(req.mMeshParams, req.mDemand, req.mPhysicsOnly, req.firstAttempt())) continue;
                if (req.isDelayed(next_wake))
                {
                    // failed to load before, wait a bit
                    incomplete.push_front(req);
                    ++waiting;
                }
                else if (!fetchMeshHeader(req.mMeshParams, req, req.mPhysicsOnly))
                {
                    if (req.canRetry())
                    {
                        //failed, resubmit
                        req.updateTime();
                        req.isDelayed(next_wake);
                        incomplete.push_front(req);
                        ++waiting;
                    }
                    else
                    {
                        // the header can not be had: nothing waiting for this mesh may be left waiting
                        LL_WARNS(LOG_MESH) << "mHeaderReqQ failed: " << req.mMeshParams << ", skip" << LL_ENDL;
                        headerFailed(req.mMeshParams, false, req, req.mPhysicsOnly);
                    }
                }
            }

            LLMutexLock locker(mMutex);
            for (std::list<HeaderRequest>::iterator iter = incomplete.begin(); iter != incomplete.end(); iter++)
            {
                mHeaderReqQ.push(*iter);
            }
            mWaitingHeaders = waiting;
        }

        if (can_issue())
        {
            if (const auto count = queued(mDecompositionRequests))
            {
                std::set<UUIDBasedRequest> incomplete;
                for (size_t i = 0; i < count && can_issue(); ++i)
                {
                    mMutex->lock();
                    std::set<UUIDBasedRequest>::iterator iter = mDecompositionRequests.begin();
                    UUIDBasedRequest req = *iter;
                    mDecompositionRequests.erase(iter);
                    mMutex->unlock();
                    if (req.isDelayed(next_wake))
                    {
                        incomplete.insert(req);
                    }
                    else if (!hasHeader(req.mId) && (!have_caps || requestPhysicsHeader(req.mId)))
                    {
                        // The header is on its way: wait for it without using up the retries.
                        incomplete.insert(req);
                    }
                    else if (!hasHeader(req.mId))
                    {
                        // the header ask was given up (see headerFailed): so is this one
                        askFailed(req.mId, false, true);
                    }
                    else if (!fetchMeshDecomposition(req.mId))
                    {
                        if (req.canRetry())
                        {
                            req.updateTime();
                            req.isDelayed(next_wake);
                            incomplete.insert(req);
                        }
                        else
                        {
                            LL_DEBUGS(LOG_MESH) << "mDecompositionRequests failed: " << req.mId << LL_ENDL;
                            askFailed(req.mId, false);
                        }
                    }
                }

                if (!incomplete.empty())
                {
                    LLMutexLock locker(mMutex);
                    mDecompositionRequests.insert(incomplete.begin(), incomplete.end());
                }
            }

            if (const auto count = queued(mPhysicsShapeRequests))
            {
                std::set<UUIDBasedRequest> incomplete;
                for (size_t i = 0; i < count && can_issue(); ++i)
                {
                    mMutex->lock();
                    std::set<UUIDBasedRequest>::iterator iter = mPhysicsShapeRequests.begin();
                    UUIDBasedRequest req = *iter;
                    mPhysicsShapeRequests.erase(iter);
                    mMutex->unlock();
                    if (req.isDelayed(next_wake))
                    {
                        incomplete.insert(req);
                    }
                    else if (!hasHeader(req.mId) && (!have_caps || requestPhysicsHeader(req.mId)))
                    {
                        // The header is on its way: wait for it without using up the retries.
                        incomplete.insert(req);
                    }
                    else if (!hasHeader(req.mId))
                    {
                        // the header ask was given up (see headerFailed): so is this one
                        askFailed(req.mId, true, true);
                    }
                    else if (!fetchMeshPhysicsShape(req.mId))
                    {
                        if (req.canRetry())
                        {
                            req.updateTime();
                            req.isDelayed(next_wake);
                            incomplete.insert(req);
                        }
                        else
                        {
                            LL_DEBUGS(LOG_MESH) << "mPhysicsShapeRequests failed: " << req.mId << LL_ENDL;
                            askFailed(req.mId, true);
                        }
                    }
                }

                if (!incomplete.empty())
                {
                    LLMutexLock locker(mMutex);
                    mPhysicsShapeRequests.insert(incomplete.begin(), incomplete.end());
                }
            }
        }

        // For dev purposes only.  A dynamic change could make this false
        // and that shouldn't assert.
        // llassert_always(mHttpRequestSet.size() <= sRequestHighWater);
    }

    res = LLConvexDecomposition::quitThread();
    if (res != LLCD_OK && LLConvexDecomposition::isFunctional())
    {
        LL_WARNS(LOG_MESH) << "Convex decomposition unable to be quit." << LL_ENDL;
    }
}
void LLMeshRepoThread::cleanup()
{
    mWake.stop();
    mMeshThreadPool->close();
}

// Both a header and a server ignoring Range may contain bytes after the skin.
// Only the complete requested block belongs to the decoder and the cache.
static bool contains_skin(const U8* data, S32 data_size, S64 offset, S64 size)
{
    return data && offset >= 0 && size > 0 && offset <= static_cast<S64>(data_size) - size;
}

static bool has_skin_bindings(const LLMeshSkinInfo& info)
{
    // LLMeshSkinInfo::fromLLSD drops mismatched bindings. A non-null
    // object alone is not evidence that the binding was decoded.
    return !info.mJointNames.empty() && info.mJointNames.size() == info.mInvBindMatrix.size();
}

// A skin in the first header can answer a queued request directly. If it
// cannot, leave its existing priority, retry count and dispatch path intact.
// Only a header that created the demand may enqueue the initial prefetch.
void LLMeshRepoThread::skinFromHeader(const LLUUID& mesh_id, U8* data, S32 data_size, S64 offset, S32 size)
{
    const bool included = contains_skin(data, data_size, offset, size);
    MeshDemand demand;
    bool created;
    {
        LLMutexLock lock(gMeshRepo.mMeshMutex);
        // A canceled request can still own the slot until its result is
        // delivered. Do not leave a speculative subscriber with no work.
        if (gMeshRepo.mSkinInFlight.contains(mesh_id))
        {
            return;
        }
        auto [entry, inserted] = gMeshRepo.mLoadingSkins.try_emplace(mesh_id);
        created = inserted;
        if (created)
        {
            entry->second.mDemand = ++gMeshRepo.mLastDemand;
        }
        demand = entry->second.mDemand;
        if (included)
        {
            gMeshRepo.mSkinInFlight.emplace(mesh_id, demand);
        }
    }

    if (included)
    {
        if (skinInfoReceived(mesh_id, data + offset, size, demand))
        {
            return;
        }
        // Only the first header reaches this point. Its inline bytes are
        // revision zero. Avoid decoding the same broken range again on disk.
        invalidateMeshPart(mesh_id, mesh_cache::skin, 0);
        if (!releaseSkinForRetry(mesh_id, demand))
        {
            return;
        }
    }
    if (created)
    {
        LLMutexLock lock(mMutex);
        loadMeshSkinInfo(mesh_id, demand);
    }
}

// Return true to keep this request parked. No scene pointers leave mMeshMutex.
// An old, canceled job may still answer the new subscription, but its failure
// cannot end it. A duplicate dispatch of the same job has no work to do.
bool LLMeshRepoThread::serviceSkin(UUIDBasedRequest& req, RequestStats::Clock::time_point& next_wake)
{
    const bool no_header = !hasHeader(req.mId);
    const bool gave_up = no_header && headerGaveUp(req.mId);
    {
        LLMutexLock lock(gMeshRepo.mMeshMutex);
        auto current = gMeshRepo.mLoadingSkins.find(req.mId);
        if (current == gMeshRepo.mLoadingSkins.end() || current->second.mDemand != req.mDemand)
        {
            return false;
        }
        if (no_header && !gave_up)
        {
            if (headerPending(req.mId, req.mDemand))
            {
                return true; // the header now owns its retry schedule
            }
            // No LOD has reached the repository yet. Keep the existing
            // retry horizon as a bound if that LOD never arrives.
            using Clock = RequestStats::Clock;
            const auto now = Clock::now();
            if (req.mHeaderDeadline == Clock::time_point{})
            {
                const auto limit = std::chrono::duration<F64>(LLMeshRetry::REASK_LIMIT_SECONDS);
                req.mHeaderDeadline = now + std::chrono::duration_cast<Clock::duration>(limit);
            }
            if (now < req.mHeaderDeadline)
            {
                next_wake = std::min(next_wake, req.mHeaderDeadline);
                return true;
            }
        }
        else if (!no_header && req.isDelayed(next_wake))
        {
            return true;
        }
        const auto [owner, inserted] = gMeshRepo.mSkinInFlight.try_emplace(req.mId, req.mDemand);
        if (!inserted)
        {
            return owner->second != req.mDemand;
        }
    }

    if (!no_header)
    {
        if (fetchMeshSkinInfo(req.mId, req))
        {
            return false;
        }
        if (req.canRetry())
        {
            if (!releaseSkinForRetry(req.mId, req.mDemand))
            {
                return false;
            }
            req.updateTime();
            req.isDelayed(next_wake);
            return true;
        }
    }
    if (!gave_up)
    {
        req.mFailure = RequestStats::Failure::Transient;
        LL_WARNS(LOG_MESH) << "mSkinReqQ failed: " << req.mId << LL_ENDL;
    }
    LLMutexLock lock(mLoadedMutex);
    mSkinUnavailableQ.push_back(req);
    return false;
}

// Only the owner may move a fetch back to the queue. An unsubscribed
// generation ends here instead of consuming another retry.
bool LLMeshRepoThread::releaseSkinForRetry(const LLUUID& mesh_id, MeshDemand demand)
{
    LLMutexLock lock(gMeshRepo.mMeshMutex);
    auto owner = gMeshRepo.mSkinInFlight.find(mesh_id);
    if (owner == gMeshRepo.mSkinInFlight.end() || owner->second != demand)
    {
        return false;
    }
    gMeshRepo.mSkinInFlight.erase(owner);
    auto current = gMeshRepo.mLoadingSkins.find(mesh_id);
    return current != gMeshRepo.mLoadingSkins.end() && current->second.mDemand == demand;
}

void LLMeshRepoThread::retrySkin(const LLUUID& mesh_id, const RequestStats& stats)
{
    if (releaseSkinForRetry(mesh_id, stats.mDemand))
    {
        LLMutexLock lock(mMutex);
        mSkinRequests.emplace_back(mesh_id, stats);
    }
    // A replacement may have parked behind the canceled generation.
    mWake.signal();
}

// Mutex:  LLMeshRepoThread::mMutex must be held on entry
void LLMeshRepoThread::loadMeshSkinInfo(const LLUUID& mesh_id, MeshDemand demand)
{
    mSkinRequests.emplace_back(mesh_id, demand);
}

// Mutex:  LLMeshRepoThread::mMutex must be held on entry
void LLMeshRepoThread::loadMeshDecomposition(const LLUUID& mesh_id)
{
    mDecompositionRequests.insert(UUIDBasedRequest(mesh_id));
}

// Mutex:  LLMeshRepoThread::mMutex must be held on entry
void LLMeshRepoThread::loadMeshPhysicsShape(const LLUUID& mesh_id)
{
    mPhysicsShapeRequests.insert(UUIDBasedRequest(mesh_id));
}

// Called with mMeshMutex. A compatible replacement may use the first
// attempt, but only the original subscribers may keep its retries alive.
// The worker reads generations and counts, never scene objects.
static bool subscribed_lod(const LLUUID& id, S32 lod, MeshDemand demand, bool first_attempt)
{
    const auto& jobs = gMeshRepo.mLoadingMeshes[lod];
    auto active = jobs.find(id);
    if (active == jobs.end()) return false;
    const auto& data = active->second;
    return data.mIssued == demand && data.mMatching && (data.mDemand == demand || first_attempt);
}

// A vacancy can occur while an issued request waits for its retry. Return
// the original token to the main thread to retire it or admit a replacement.
bool LLMeshRepoThread::retainLOD(const LODRequest& req)
{
    {
        LLMutexLock lock(gMeshRepo.mMeshMutex);
        if (subscribed_lod(req.mMeshParams.getSculptID(), req.mLOD, req.mDemand, req.firstAttempt())) return true;
    }
    LLMutexLock lock(mLoadedMutex);
    mUnavailableQ.push_back(req);
    return false;
}

bool LLMeshRepoThread::retainHeader(const LLVolumeParams& params, MeshDemand demand, bool physics_only, bool first_attempt)
{
    const auto& id = params.getSculptID();
    // Physics and visual headers have independent owners. Either may have
    // arrived while the other was waiting for its retry. Only the visual
    // owner can release its parked levels, each with its own parameters.
    const bool ready = hasHeader(id);
    if (physics_only) return !ready;

    PendingLODs released;
    {
        LLMutexLock subscribers(gMeshRepo.mMeshMutex);
        LLMutexLock lock(mPendingMutex);
        auto it = mPendingLOD.find(id);
        if (it == mPendingLOD.end() || it->second.owner != demand) return false;

        if (!ready)
        {
            const auto& wishes = it->second;
            for (S32 i = 0; i < LLVolumeLODGroup::NUM_LODS; ++i)
            {
                if (wishes.demands[i] && subscribed_lod(id, i, wishes.demands[i], first_attempt)) return true;
            }
            auto skin = gMeshRepo.mLoadingSkins.find(id);
            if (skin != gMeshRepo.mLoadingSkins.end() && skin->second.mDemand == wishes.skin) return true;
        }
        released = it->second;
        mPendingLOD.erase(it);
    }
    if (ready)
    {
        LLMutexLock lock(mMutex);
        for (S32 i = 0; i < LLVolumeLODGroup::NUM_LODS; ++i)
        {
            if (released.demands[i])
            {
                mLODReqQ.emplace(released.paramsFor(i, params), i, released.demands[i]);
                ++LLMeshRepository::sLODProcessing;
            }
        }
        mWake.signal();
        return false;
    }
    LLMutexLock lock(mLoadedMutex);
    for (S32 i = 0; i < LLVolumeLODGroup::NUM_LODS; ++i)
    {
        if (released.demands[i]) mUnavailableQ.emplace_back(released.paramsFor(i, params), i, released.demands[i]);
    }
    return false;
}

void LLMeshRepoThread::retryLOD(const LLVolumeParams& params, S32 lod, const RequestStats& stats)
{
    // Both cache fallback and delayed transport retries are checked again
    // on dequeue, before waiting for a deadline or taking a network slot.
    {
        LLMutexLock lock(mMutex);
        mLODReqQ.emplace(params, lod, stats);
        ++LLMeshRepository::sLODProcessing;
    }
    mWake.signal();
}

void LLMeshRepoThread::failLOD(const LLVolumeParams& params, S32 lod, const RequestStats& stats, bool transient)
{
    LLMutexLock lock(mLoadedMutex);
    auto& result = mUnavailableQ.emplace_back(params, lod, stats);
    result.mFailure = transient ? RequestStats::Failure::Transient : RequestStats::Failure::Final;
}

void LLMeshRepoThread::failSkin(const LLUUID& id, const RequestStats& stats, bool transient)
{
    LLMutexLock lock(mLoadedMutex);
    auto& result = mSkinUnavailableQ.emplace_back(id, stats);
    result.mFailure = transient ? RequestStats::Failure::Transient : RequestStats::Failure::Final;
}

void LLMeshRepoThread::loadMeshLOD(const LLVolumeParams& mesh_params, S32 lod, MeshDemand demand)
{ // Main thread, mMeshMutex held during admission
    const LLUUID& mesh_id = mesh_params.getSculptID();
    loadMeshLOD(mesh_id, mesh_params, lod, demand);
}

void LLMeshRepoThread::loadMeshLOD(const LLUUID& mesh_id, const LLVolumeParams& mesh_params, S32 lod,
                                   MeshDemand demand)
{
    if (hasHeader(mesh_id))
    { //if we have the header, request LOD byte range

        LODRequest req(mesh_params, lod, demand);
        {
            LLMutexLock lock(mMutex);
            mLODReqQ.push(req);
            LLMeshRepository::sLODProcessing++;
        }
    }
    else
    {
        LLMutexLock lock(mPendingMutex);
        pending_lod_map::iterator pending = mPendingLOD.find(mesh_id);

        if (pending != mPendingLOD.end())
        {
            //append this lod request to existing header request
            if (lod < LLModel::NUM_LODS && lod >= 0)
            {
                // A late cancellation retry cannot displace a newer registration.
                pending->second.add(lod, demand, mesh_params);
            }
            else
            {
                LL_WARNS(LOG_MESH) << "Invalid LOD request: " << lod << " for mesh " << mesh_id << LL_ENDL;
            }
            llassert_msg(lod < LLModel::NUM_LODS, "Requested lod is out of bounds");
        }
        else
        {
            // A new demand for the mesh (a volume was set; a poll of a volume that has given up is stopped by
            // LLMeshRepository::headerGaveUp): a header ask that was given up may start one new chain.
            auto record = mGaveUp.find(mesh_id);
            if (record != mGaveUp.end())
            {
                record->second = static_cast<U8>(record->second & ~LLMeshRetry::GAVE_UP_HEADER);
            }

            //if no header request is pending, fetch header
            auto& wishes = mPendingLOD[mesh_id];
            wishes.add(lod, demand, mesh_params);
            auto skin = gMeshRepo.mLoadingSkins.find(mesh_id);
            if (skin != gMeshRepo.mLoadingSkins.end()) wishes.skin = skin->second.mDemand;

            LLMutexLock queue_lock(mMutex);
            mHeaderReqQ.emplace(mesh_params, RequestStats(demand));
        }
    }
}

U8* LLMeshRepoThread::getDiskCacheBuffer(S32 size)
{
    if (mDiskCacheBufferSize < size)
    {
        const S32 MINIMUM_BUFFER_SIZE = 8192; // a minimum to avoid frequent early reallocations
        size = llmax(MINIMUM_BUFFER_SIZE, size);
        delete[] mDiskCacheBuffer;
        try
        {
            mDiskCacheBuffer = new U8[size];
        }
        catch (std::bad_alloc&)
        {
            LL_WARNS(LOG_MESH) << "Failed to allocate memory for mesh thread's buffer, size: " << size << LL_ENDL;
            mDiskCacheBuffer = NULL;

            // Not sure what size is reasonable
            // but if 30MB allocation failed, we definitely have issues
            const S32 MAX_SIZE = 30 * 1024 * 1024; //30MB
            if (size < MAX_SIZE)
            {
                LLAppViewer::instance()->outOfMemorySoftQuit();
            } // else ignore failures for anomalously large data
        }
        mDiskCacheBufferSize = mDiskCacheBuffer ? size : 0;
    }
    else
    {
        // reusing old buffer, reset heading bytes to ensure
        // old content won't be parsable if something fails.
        memset(mDiskCacheBuffer, 0, 16);
    }
    return mDiskCacheBuffer;
}

// Mutex:  must be holding mMutex when called
// <FS:Ansariel> [UDP Assets]
//void LLMeshRepoThread::setGetMeshCap(const std::string & mesh_cap)
void LLMeshRepoThread::setGetMeshCap(const std::string & mesh_cap, const std::string & legacy_get_mesh1,
                                                                    const std::string & legacy_get_mesh2,
                                                                    int legacy_pref_version)
// </FS:Ansariel> [UDP Assets]
{
    // <FS:Ansariel> [UDP Assets]
    mLegacyGetMeshCapability = legacy_get_mesh1;
    mLegacyGetMesh2Capability = legacy_get_mesh2;
    mLegacyGetMeshVersion = legacy_pref_version;
    // </FS:Ansariel> [UDP Assets]
    mGetMeshCapability = mesh_cap;
}


// Constructs a Cap URL for the mesh.  Prefers a GetMesh2 cap
// over a GetMesh cap.
//
// Mutex:  acquires mMutex
// <FS:Ansariel> [UDP Assets]
//void LLMeshRepoThread::constructUrl(LLUUID mesh_id, std::string * url)
void LLMeshRepoThread::constructUrl(LLUUID mesh_id, std::string * url, int * legacy_version)
// </FS:Ansariel> [UDP Assets]
{
    std::string res_url;
    int res_version(0); // <FS:Ansariel> [UDP Assets]

    // Only the capability strings the main thread stored (setGetMeshCap) are read: this runs on the repo
    // thread, which must not look at gAgent or its region.
    {
        LLMutexLock lock(mMutex);
        // <FS:Ansariel> [UDP Assets]
        //res_url = mGetMeshCapability;
        if (!mGetMeshCapability.empty() && mLegacyGetMeshVersion == 0)
        {
            res_url = mGetMeshCapability;
        }
        else if (!mLegacyGetMesh2Capability.empty() && mLegacyGetMeshVersion > 1)
        {
            res_url = mLegacyGetMesh2Capability;
            res_version = 2;
        }
        else
        {
            res_url = mLegacyGetMeshCapability;
            res_version = 1;
        }
        // </FS:Ansariel> [UDP Assets]
    }

    if (!res_url.empty())
    {
        res_url += "/?mesh_id=";
        res_url += mesh_id.asString().c_str();
    }
    else
    {
        // The region is not loaded yet, or it has no ViewerAsset or GetMesh capability: the caller tries again later.
        LL_WARNS_ONCE(LOG_MESH) << "No ViewerAsset or GetMesh capability known (the region is not loaded yet or does not have one)!  Cannot load meshes yet." << LL_ENDL;
        LL_DEBUGS_ONCE(LOG_MESH) << "Cannot load mesh " << mesh_id << " due to missing capability." << LL_ENDL;
    }

    *url = res_url;
    *legacy_version = res_version; // <FS:Ansariel> [UDP Assets]
}

// Issue an HTTP GET request with byte range using the right
// policy class.
//
// @return      Valid handle or LLCORE_HTTP_HANDLE_INVALID.
//              If the latter, actual status is found in
//              mHttpStatus member which is valid until the
//              next call to this method.
//
// Thread:  repo
// <FS:Ansariel> [UDP Assets]
//LLCore::HttpHandle LLMeshRepoThread::getByteRange(const std::string & url,
LLCore::HttpHandle LLMeshRepoThread::getByteRange(const std::string & url, int legacy_cap_version,
// </FS:Ansariel> [UDP Assets]
                                                  size_t offset, size_t len,
                                                  const LLCore::HttpHandler::ptr_t &handler)
{
    // Also used in lltexturefetch.cpp
    static LLCachedControl<bool> disable_range_req(gSavedSettings, "HttpRangeRequestsDisable", false);

    LLCore::HttpHandle handle(LLCORE_HTTP_HANDLE_INVALID);

    if (len < LARGE_MESH_FETCH_THRESHOLD)
    {
        // <FS:Ansariel> [UDP Assets]
        //handle = mHttpRequest->requestGetByteRange( mHttpPolicyClass,
        handle = mHttpRequest->requestGetByteRange( ((legacy_cap_version == 0 || legacy_cap_version == 2) ? mHttpPolicyClass : mHttpLegacyPolicyClass),
        // </FS:Ansariel> [UDP Assets]
                                                    url,
                                                    (disable_range_req ? size_t(0) : offset),
                                                    (disable_range_req ? size_t(0) : len),
                                                    mHttpOptions,
                                                    mHttpHeaders,
                                                    handler);
        if (LLCORE_HTTP_HANDLE_INVALID != handle)
        {
            ++LLMeshRepository::sHTTPRequestCount;
        }
    }
    else
    {
        handle = mHttpRequest->requestGetByteRange(mHttpLargePolicyClass,
                                                   url,
                                                   (disable_range_req ? size_t(0) : offset),
                                                   (disable_range_req ? size_t(0) : len),
                                                   mHttpLargeOptions,
                                                   mHttpHeaders,
                                                   handler);
        if (LLCORE_HTTP_HANDLE_INVALID != handle)
        {
            ++LLMeshRepository::sHTTPLargeRequestCount;
        }
    }
    if (LLCORE_HTTP_HANDLE_INVALID == handle)
    {
        // Something went wrong, capture the error code for caller.
        mHttpStatus = mHttpRequest->getStatus();
    }
    return handle;
}


bool LLMeshRepoThread::fetchMeshSkinInfo(const LLUUID& mesh_id, const RequestStats& stats)
{
    LL_PROFILE_ZONE_SCOPED;
    if (!mHeaderMutex)
    {
        return false;
    }

    mHeaderMutex->lock();

    mesh_header_map::const_iterator header_it = mMeshHeader.find(mesh_id);
    if (header_it == mMeshHeader.end())
    { //we have no header info for this mesh, do nothing
        mHeaderMutex->unlock();
        return false;
    }

    ++LLMeshRepository::sMeshRequestCount;
    bool ret = true;
    const LLMeshHeader& header = header_it->second;
    S32 header_size = header.mHeaderSize;

    if (header_size > 0)
    {
        S32 version = header.mVersion;
        S32 offset, size;
        const bool valid_range = mesh_cache::range(header, mesh_cache::skin, offset, size);
        const bool in_cache = valid_range && header.mSkinInCache;

        mHeaderMutex->unlock();

        if (version <= MAX_MESH_VERSION && valid_range)
        {
            if (in_cache)
            {
                U8* buffer = new(std::nothrow) U8[size];
                if (!buffer)
                {
                    LL_WARNS(LOG_MESH) << "Failed to allocate memory for skin info, size: " << size << LL_ENDL;

                    // Not sure what size is reasonable for skin info,
                    // but if 30MB allocation failed, we definitely have issues
                    const S32 MAX_SIZE = 30 * 1024 * 1024; //30MB
                    if (size < MAX_SIZE)
                    {
                        LLAppViewer::instance()->outOfMemorySoftQuit();
                    } // else ignore failures for anomalously large data
                    LLMutexLock locker(mLoadedMutex);
                    mSkinUnavailableQ.emplace_back(mesh_id, stats);
                    return true;
                }
                U32 revision = 0;
                if (readMeshPart(mesh_id, mesh_cache::skin, offset, size, buffer, revision))
                {
                    //attempt to parse
                    bool posted = mMeshThreadPool->getQueue().post(
                        [mesh_id, buffer, size, stats, revision]
                        ()
                    {
                        if (gMeshRepo.mThread->isShuttingDown())
                        {
                            delete[] buffer;
                            return;
                        }
                        if (!gMeshRepo.mThread->skinInfoReceived(mesh_id, buffer, size, stats.mDemand))
                        {
                            gMeshRepo.mThread->invalidateMeshPart(mesh_id, mesh_cache::skin, revision);
                            gMeshRepo.mThread->retrySkin(mesh_id, stats);
                        }
                        delete[] buffer;
                    });
                    if (posted)
                    {
                        // lambda owns buffer
                        return true;
                    }
                    else if (skinInfoReceived(mesh_id, buffer, size, stats.mDemand))
                    {
                        delete[] buffer;
                        return true;
                    }
                    invalidateMeshPart(mesh_id, mesh_cache::skin, revision);
                }
                delete[] buffer;
            }

            //reading from cache failed for whatever reason, fetch from sim
            std::string http_url;
            // <FS:Ansariel> [UDP Assets]
            //constructUrl(mesh_id, &http_url);
            int legacy_cap_version(0);
            constructUrl(mesh_id, &http_url, &legacy_cap_version);
            // </FS:Ansariel> [UDP Assets]

            if (!http_url.empty())
            {
                LLMeshHandlerBase::ptr_t handler = std::make_shared<LLMeshSkinInfoHandler>(mesh_id, offset, size, stats);
                // <FS:Ansariel> [UDP Assets]
                //LLCore::HttpHandle handle = getByteRange(http_url, offset, size, handler);
                LLCore::HttpHandle handle = getByteRange(http_url, legacy_cap_version, offset, size, handler);
                // </FS:Ansariel> [UDP Assets]
                if (LLCORE_HTTP_HANDLE_INVALID == handle)
                {
                    LL_WARNS(LOG_MESH) << "HTTP GET request failed for skin info on mesh " << mID
                                       << ".  Reason:  " << mHttpStatus.toString()
                                       << " (" << mHttpStatus.toTerseString() << ")"
                                       << LL_ENDL;
                    handler->mProcessed = true; // not issued: the caller backs off
                    ret = false;
                }
                else
                {
                    handler->mHttpHandle = handle;
                    mHttpRequestSet.insert(handler);
                }
            }
            else
            {
                // no address to ask: not issued, so the caller backs off and gives up in the retry limit
                ret = false;
            }
        }
        else
        {
            LLMutexLock locker(mLoadedMutex);
            mSkinUnavailableQ.emplace_back(mesh_id, stats);
        }
    }
    else
    {
        // the header says there is no data for this mesh: release the volumes waiting for the skin
        mHeaderMutex->unlock();
        LLMutexLock locker(mLoadedMutex);
        mSkinUnavailableQ.emplace_back(mesh_id, stats);
    }

    //early out was not hit, effectively fetched
    return ret;
}

bool LLMeshRepoThread::fetchMeshDecomposition(const LLUUID& mesh_id)
{
    LL_PROFILE_ZONE_SCOPED;
    if (!mHeaderMutex)
    {
        return false;
    }

    mHeaderMutex->lock();

    auto header_it = mMeshHeader.find(mesh_id);
    if (header_it == mMeshHeader.end())
    { //we have no header info for this mesh, do nothing
        mHeaderMutex->unlock();
        return false;
    }

    ++LLMeshRepository::sMeshRequestCount;
    const auto& header = header_it->second;
    S32 header_size = header.mHeaderSize;
    bool ret = true;

    if (header_size > 0)
    {
        S32 version = header.mVersion;
        S32 offset, size;
        const bool valid_range = mesh_cache::range(header, mesh_cache::convex, offset, size);
        const bool in_cache = valid_range && header.mPhysicsConvexInCache;

        mHeaderMutex->unlock();

        if (version <= MAX_MESH_VERSION && valid_range)
        {
            if (in_cache)
            {
                U8* buffer = getDiskCacheBuffer(size);
                if (!buffer)
                {
                    // out of memory: the request ends without its data, and is asked again by the rule
                    askFailed(mesh_id, false);
                    return true;
                }
                U32 revision = 0;
                if (readMeshPart(mesh_id, mesh_cache::convex, offset, size, buffer, revision))
                { //attempt to parse
                    if (decompositionReceived(mesh_id, buffer, size))
                    {
                        return true;
                    }
                    invalidateMeshPart(mesh_id, mesh_cache::convex, revision);
                }
            }

            //reading from cache failed for whatever reason, fetch from sim
            std::string http_url;
            // <FS:Ansariel> [UDP Assets]
            //constructUrl(mesh_id, &http_url);
            int legacy_cap_version(0);
            constructUrl(mesh_id, &http_url, &legacy_cap_version);
            // </FS:Ansariel> [UDP Assets]

            if (!http_url.empty())
            {
                LLMeshHandlerBase::ptr_t handler = std::make_shared<LLMeshDecompositionHandler>(mesh_id, offset, size);
                // <FS:Ansariel> [UDP Assets]
                //LLCore::HttpHandle handle = getByteRange(http_url, offset, size, handler);
                LLCore::HttpHandle handle = getByteRange(http_url, legacy_cap_version, offset, size, handler);
                // </FS:Ansariel> [UDP Assets]
                if (LLCORE_HTTP_HANDLE_INVALID == handle)
                {
                    LL_WARNS(LOG_MESH) << "HTTP GET request failed for decomposition mesh " << mID
                                       << ".  Reason:  " << mHttpStatus.toString()
                                       << " (" << mHttpStatus.toTerseString() << ")"
                                       << LL_ENDL;
                    handler->mProcessed = true; // not issued: the caller backs off
                    ret = false;
                }
                else
                {
                    handler->mHttpHandle = handle;
                    mHttpRequestSet.insert(handler);
                }
            }
            else
            {
                // no address to ask: not issued, so the caller backs off
                ret = false;
            }
        }
    }
    else
    {
        mHeaderMutex->unlock();
    }

    //early out was not hit, effectively fetched
    return ret;
}

bool LLMeshRepoThread::fetchMeshPhysicsShape(const LLUUID& mesh_id)
{
    LL_PROFILE_ZONE_SCOPED;
    if (!mHeaderMutex)
    {
        return false;
    }

    mHeaderMutex->lock();

    auto header_it = mMeshHeader.find(mesh_id);
    if (header_it == mMeshHeader.end())
    { //we have no header info for this mesh, do nothing
        mHeaderMutex->unlock();
        return false;
    }

    ++LLMeshRepository::sMeshRequestCount;
    const auto& header = header_it->second;
    S32 header_size = header.mHeaderSize;
    bool ret = true;

    if (header_size > 0)
    {
        S32 version = header.mVersion;
        S32 offset, size;
        const bool valid_range = mesh_cache::range(header, mesh_cache::physics, offset, size);
        const bool in_cache = valid_range && header.mPhysicsMeshInCache;

        mHeaderMutex->unlock();

        // todo: check header.mHasPhysicsMesh
        if (version <= MAX_MESH_VERSION && valid_range)
        {
            if (in_cache)
            {
                U8* buffer = getDiskCacheBuffer(size);
                if (!buffer)
                {
                    // out of memory: the request ends without its data, and is asked again by the rule
                    askFailed(mesh_id, true);
                    return true;
                }
                U32 revision = 0;
                if (readMeshPart(mesh_id, mesh_cache::physics, offset, size, buffer, revision))
                { //attempt to parse
                    if (physicsShapeReceived(mesh_id, buffer, size) == MESH_OK)
                    {
                        return true;
                    }
                    invalidateMeshPart(mesh_id, mesh_cache::physics, revision);
                }
            }

            //reading from cache failed for whatever reason, fetch from sim
            std::string http_url;
            // <FS:Ansariel> [UDP Assets]
            //constructUrl(mesh_id, &http_url);
            int legacy_cap_version(0);
            constructUrl(mesh_id, &http_url, &legacy_cap_version);
            // </FS:Ansariel> [UDP Assets]

            if (!http_url.empty())
            {
                LLMeshHandlerBase::ptr_t handler = std::make_shared<LLMeshPhysicsShapeHandler>(mesh_id, offset, size);
                // <FS:Ansariel> [UDP Assets]
                //LLCore::HttpHandle handle = getByteRange(http_url, offset, size, handler);
                LLCore::HttpHandle handle = getByteRange(http_url, legacy_cap_version, offset, size, handler);
                // </FS:Ansariel> [UDP Assets]
                if (LLCORE_HTTP_HANDLE_INVALID == handle)
                {
                    LL_WARNS(LOG_MESH) << "HTTP GET request failed for physics shape on mesh " << mID
                                       << ".  Reason:  " << mHttpStatus.toString()
                                       << " (" << mHttpStatus.toTerseString() << ")"
                                       << LL_ENDL;
                    handler->mProcessed = true; // not issued: the caller backs off
                    ret = false;
                }
                else
                {
                    handler->mHttpHandle = handle;
                    mHttpRequestSet.insert(handler);
                }
            }
            else
            {
                // no address to ask: not issued, so the caller backs off
                ret = false;
            }
        }
        else
        { //no physics shape whatsoever, report back NULL
            physicsShapeReceived(mesh_id, NULL, 0);
        }
    }
    else
    {
        mHeaderMutex->unlock();
    }

    //early out was not hit, effectively fetched
    return ret;
}

//static
void LLMeshRepoThread::incActiveLODRequests()
{
    ++LLMeshRepoThread::sActiveLODRequests;
}

//static
void LLMeshRepoThread::decActiveLODRequests()
{
    --LLMeshRepoThread::sActiveLODRequests;
}

//static
void LLMeshRepoThread::incActiveHeaderRequests()
{
    ++LLMeshRepoThread::sActiveHeaderRequests;
}

//static
void LLMeshRepoThread::decActiveHeaderRequests()
{
    --LLMeshRepoThread::sActiveHeaderRequests;
}

//static
void LLMeshRepoThread::incActiveSkinRequests()
{
    ++LLMeshRepoThread::sActiveSkinRequests;
}

//static
void LLMeshRepoThread::decActiveSkinRequests()
{
    --LLMeshRepoThread::sActiveSkinRequests;
}

//return false if failed to get header
bool LLMeshRepoThread::fetchMeshHeader(const LLVolumeParams& mesh_params, const RequestStats& stats, bool physics_only)
{
    LL_PROFILE_ZONE_SCOPED;
    ++LLMeshRepository::sMeshRequestCount;

    U8 buffer[MESH_HEADER_SIZE * 2];
    S32 bytes = 0, header_size = 0;
    U32 flags = 0;
    if (readMeshHeader(mesh_params.getSculptID(), buffer, static_cast<S32>(sizeof(buffer)), bytes, header_size, flags) &&
        headerReceived(mesh_params, buffer, bytes, flags, physics_only, header_size, stats.mDemand) == MESH_OK)
    {
        return true;
    }

    //either cache entry doesn't exist or is corrupt, request header from simulator
    bool retval = true;
    std::string http_url;
    // <FS:Ansariel> [UDP Assets]
    //constructUrl(mesh_params.getSculptID(), &http_url);
    int legacy_cap_version(0);
    constructUrl(mesh_params.getSculptID(), &http_url, &legacy_cap_version);
    // </FS:Ansariel> [UDP Assets]


    if (!http_url.empty())
    {
        LL_DEBUGS(LOG_MESH) << "Mesh/Cache: Mesh header for ID " << mesh_params.getSculptID() << " - was retrieved from the simulator." << LL_ENDL;

        //grab first 4KB if we're going to bother with a fetch.  Cache will prevent future fetches if a full mesh fits
        //within the first 4KB
        //NOTE -- this will break of headers ever exceed 4KB

        LLMeshHandlerBase::ptr_t handler = std::make_shared<LLMeshHeaderHandler>(mesh_params, 0, MESH_HEADER_SIZE, stats, physics_only);
        // <FS:Ansariel> [UDP Assets]
        //LLCore::HttpHandle handle = getByteRange(http_url, 0, MESH_HEADER_SIZE, handler);
        LLCore::HttpHandle handle = getByteRange(http_url, legacy_cap_version, 0, MESH_HEADER_SIZE, handler);
        // </FS:Ansariel> [UDP Assets]
        if (LLCORE_HTTP_HANDLE_INVALID == handle)
        {
            LL_WARNS(LOG_MESH) << "HTTP GET request failed for mesh header " << mID
                               << ".  Reason:  " << mHttpStatus.toString()
                               << " (" << mHttpStatus.toTerseString() << ")"
                               << LL_ENDL;
            // Not issued: the caller backs off.  Without this the handler's destructor would queue a second,
            // fresh header request on top of the caller's backed-off one.
            handler->mProcessed = true;
            retval = false;
        }
        else
        {
            handler->mHttpHandle = handle;
            mHttpRequestSet.insert(handler);
        }
    }
    else
    {
        // no address to ask (the region's capabilities are not known yet): not issued, so the caller backs off
        // and tries again, and goes on to headerFailed() when it never works
        retval = false;
    }

    return retval;
}

// Run only on the repository thread. Do not wait on a worker, or let a
// full cache queue block unrelated HTTP requests. readMeshPart checks
// the range and presence again under the asset lock before reading.
S32 LLMeshRepoThread::refillCachedLODs()
{
    // Let HTTP, headers and skins progress even if thousands of queued
    // reads were cancelled together or every post completes inline.
    S32 remaining = CacheReads::max_jobs;
    while (remaining && !mCachedLODs.empty() && !isShuttingDown())
    {
        const auto& req = mCachedLODs.front();
        if (retainLOD(req))
        {
            if (!mCacheReads.reserve(req.mSize)) break;
            if (!readCachedLOD(req, req.mOffset, req.mSize))
            {
                // A failed read or inline decode withdrew the bad block.
                // Recheck the current header under the normal HTTP limits.
                retryLOD(req.mMeshParams, req.mLOD, req);
            }
        }
        mCachedLODs.pop_front();
        --remaining;
    }
    return remaining;
}

// One reservation covers the read, the posted work and the decode. The
// queue copies its callable, so return the reservation with the buffer.
bool LLMeshRepoThread::readCachedLOD(const LODRequest& req, S32 offset, S32 size)
{
    const auto& params = req.mMeshParams;
    const auto& mesh_id = params.getSculptID();
    const S32 lod = req.mLOD;
    auto* data = new(std::nothrow) U8[size];
    if (!data)
    {
        mCacheReads.release(size, mWake);
        LL_WARNS(LOG_MESH) << "Can't allocate memory for mesh " << mesh_id << " LOD " << lod << ", size: " << size << LL_ENDL;
        if (size < 30 * 1024 * 1024) LLAppViewer::instance()->outOfMemorySoftQuit();
        LLMutexLock lock(mLoadedMutex);
        mUnavailableQ.push_back(req);
        return true;
    }
    const std::shared_ptr<U8[]> buffer(data, [this, size](U8* bytes)
    {
        delete[] bytes;
        mCacheReads.release(size, mWake);
    });
    U32 revision = 0;
    if (!readMeshPart(mesh_id, lod, offset, size, data, revision)) return false;
    const bool posted = mMeshThreadPool->getQueue().post([this, req, buffer, size, revision]()
    {
        if (isShuttingDown()) return;
        const auto& id = req.mMeshParams.getSculptID();
        if (lodReceived(req.mMeshParams, req.mLOD, buffer.get(), size, req.mDemand) == MESH_OK)
        {
            LL_DEBUGS(LOG_MESH) << "Mesh/Cache: Mesh body for ID " << id << " - was retrieved from the cache." << LL_ENDL;
        }
        else
        {
            invalidateMeshPart(id, req.mLOD, revision);
            retryLOD(req.mMeshParams, req.mLOD, req);
        }
    });
    if (posted || isShuttingDown()) return true;
    if (lodReceived(params, lod, data, size, req.mDemand) == MESH_OK)
    {
        LL_DEBUGS(LOG_MESH) << "Mesh/Cache: Mesh body for ID " << mesh_id << " - was retrieved from the cache." << LL_ENDL;
        return true;
    }
    invalidateMeshPart(mesh_id, lod, revision);
    return false;
}

//return false if failed to get mesh lod.
bool LLMeshRepoThread::fetchMeshLOD(const LODRequest& req, S32& reads_left)
{
    LL_PROFILE_ZONE_SCOPED;
    const auto& mesh_params = req.mMeshParams;
    const S32 lod = req.mLOD;
    const RequestStats& stats = req;
    if (!mHeaderMutex)
    {
        return false;
    }

    const LLUUID& mesh_id = mesh_params.getSculptID();

    mHeaderMutex->lock();
    auto header_it = mMeshHeader.find(mesh_id);
    if (header_it == mMeshHeader.end())
    { //we have no header info for this mesh, do nothing
        mHeaderMutex->unlock();
        return false;
    }
    ++LLMeshRepository::sMeshRequestCount;
    bool retval = true;

    const auto& header = header_it->second;
    S32 header_size = header.mHeaderSize;
    if (header_size > 0)
    {
        S32 version = header.mVersion;
        S32 offset, size;
        const bool valid_range = lod < LLModel::NUM_LODS && mesh_cache::range(header, lod, offset, size);
        const bool in_cache = valid_range && header.mLodInCache[lod];
        mHeaderMutex->unlock();

        if (version <= MAX_MESH_VERSION && valid_range)
        {
            if (in_cache)
            {
                if (!mCachedLODs.empty() || !reads_left || !mCacheReads.reserve(size))
                {
                    mCachedLODs.emplace_back(req, offset, size);
                    return true;
                }
                --reads_left;
                if (readCachedLOD(req, offset, size)) return true;
            }

            //reading from cache failed for whatever reason, fetch from sim
            std::string http_url;
            // <FS:Ansariel> [UDP Assets]
            //constructUrl(mesh_id, &http_url);
            int legacy_cap_version(0);
            constructUrl(mesh_id, &http_url, &legacy_cap_version);
            // </FS:Ansariel> [UDP Assets]

            if (!http_url.empty())
            {
                LL_DEBUGS(LOG_MESH) << "Mesh/Cache: Mesh body for ID " << mesh_id << " - was retrieved from the simulator." << LL_ENDL;

                LLMeshHandlerBase::ptr_t handler = std::make_shared<LLMeshLODHandler>(mesh_params, lod, offset, size, stats);
                // <FS:Ansariel> [UDP Assets]
                //LLCore::HttpHandle handle = getByteRange(http_url, offset, size, handler);
                LLCore::HttpHandle handle = getByteRange(http_url, legacy_cap_version, offset, size, handler);
                // </FS:Ansariel> [UDP Assets]
                if (LLCORE_HTTP_HANDLE_INVALID == handle)
                {
                    LL_WARNS(LOG_MESH) << "HTTP GET request failed for LOD on mesh " << mID
                                       << ".  Reason:  " << mHttpStatus.toString()
                                       << " (" << mHttpStatus.toTerseString() << ")"
                                       << LL_ENDL;
                    // Not issued: the caller backs off (see fetchMeshHeader)
                    handler->mProcessed = true;
                    retval = false;
                }
                else
                {
                    // we already made a request, store the handle
                    handler->mHttpHandle = handle;
                    mHttpRequestSet.insert(handler);
                }
            }
            else
            {
                // no address to ask: not issued, so the caller backs off and gives up in the retry limit
                retval = false;
            }
        }
        else
        {
            LLMutexLock lock(mLoadedMutex);
            mUnavailableQ.emplace_back(mesh_params, lod, stats);
        }
    }
    else
    {
        // the header says there is no data for this mesh (404): nothing to fetch, release the waiting volumes
        mHeaderMutex->unlock();
        LLMutexLock lock(mLoadedMutex);
        mUnavailableQ.emplace_back(mesh_params, lod, stats);
    }

    return retval;
}

EMeshProcessingResult LLMeshRepoThread::headerReceived(const LLVolumeParams& mesh_params, U8* data, S32 data_size, U32 flags,
                                                       bool physics_only, S32 disk_header_size, MeshDemand request_demand)
{
    LL_PROFILE_ZONE_SCOPED;
    const LLUUID mesh_id = mesh_params.getSculptID();
    const bool from_cache = disk_header_size > 0;
    if (!physics_only)
    {
        LLMutexLock lock(mPendingMutex);
        auto pending = mPendingLOD.find(mesh_id);
        if (pending == mPendingLOD.end() || pending->second.owner != request_demand)
        {
            return MESH_OK;
        }
    }

    LLSD header_data;

    LLMeshHeader header;

    S32 header_size = 0;
    S32 skin_offset = -1;
    S32 skin_size = -1;
    S32 lod_offset[LLModel::NUM_LODS] = { -1 };
    S32 lod_size[LLModel::NUM_LODS] = { -1 };
    if (data_size > 0)
    {
        llssize dsize = data_size;
        char* result_ptr = strip_deprecated_header(reinterpret_cast<char*>(data), dsize);
        // The helper strips just the tag. A following line break is part
        // of the legacy prefix, not a binary LLSD token.
        if (dsize < data_size)
        {
            const S32 separator = dsize >= 2 && result_ptr[0] == '\r' && result_ptr[1] == '\n' ? 2 :
                                  dsize >= 1 && result_ptr[0] == '\n' ? 1 : 0;
            result_ptr += separator;
            dsize -= separator;
        }
        boost::iostreams::stream<boost::iostreams::array_source> stream(result_ptr, dsize);

        if (LLSDSerialize::fromBinary(header_data, stream, dsize, LLSD_UNTRUSTED_MAX_DEPTH) == LLSDParser::PARSE_FAILURE)
        {
            LL_WARNS(LOG_MESH) << "Mesh header parse error.  Not a valid mesh asset!  ID:  " << mesh_id
                               << LL_ENDL;
            return MESH_PARSE_FAILURE;
        }

        if (!header_data.isMap())
        {
            LL_WARNS(LOG_MESH) << "Mesh header is invalid for ID: " << mesh_id << LL_ENDL;
            return MESH_INVALID;
        }

        header.fromLLSD(header_data);

        if (header.mVersion > MAX_MESH_VERSION)
        {
            LL_INFOS(LOG_MESH) << "Wrong version in header for " << mesh_id << LL_ENDL;
            header.m404 = true;
        }
        // make sure there is at least one lod, function returns -1 and marks as 404 otherwise
        else if (LLMeshRepository::getActualMeshLOD(header, 0) >= 0)
        {
            // Both the disk cache and HTTP offsets refer to the unstripped asset.
            const std::streamoff parsed = stream.tellg();
            if (parsed <= 0 || parsed > dsize)
            {
                return MESH_INVALID;
            }
            header_size = static_cast<S32>(data_size - dsize + parsed);
            header.mHeaderSize = header_size;
            skin_offset = header.mSkinOffset;
            skin_size = header.mSkinSize;

            memcpy(lod_offset, header.mLodOffset, sizeof(lod_offset));
            memcpy(lod_size, header.mLodSize, sizeof(lod_size));
        }
    }

    // Invalid disk headers are misses. The HTTP handler owns terminal failures.
    if (header.m404 || header_size <= 0 || (from_cache && disk_header_size != header_size))
    {
        return MESH_INVALID;
    }
    if (from_cache)
    {
        // Zero flags are authoritative too. Reserved space is not payload.
        header.setFromFlags(flags);
    }

    {
        const bool first_header = installMeshHeader(mesh_id, header, data, data_size, from_cache);
        if (from_cache) flags = header.getFlags();
        LLMeshRepository::sCacheBytesHeaders += static_cast<U32>(header_size);

        // Physics and visual requests can both return a header for the same asset.
        if (first_header && skin_offset >= 0 && skin_size > 0)
        {
            const S32 available = from_cache && !header.mSkinInCache ? 0 : data_size;
            skinFromHeader(mesh_id, data, available, static_cast<S64>(header_size) + skin_offset, skin_size);
        }

        pending_lod_map::mapped_type pending_lods{};
        bool has_pending_lods = false;
        {
            LLMutexLock lock(mPendingMutex); // make sure only one thread access mPendingLOD at the same time.
            // the header is here: nothing waits for it any more, and its failed asks are forgotten
            auto record = mGaveUp.find(mesh_id);
            if (record != mGaveUp.end())
            {
                record->second = static_cast<U8>(record->second & ~(LLMeshRetry::GAVE_UP_HEADER | LLMeshRetry::GAVE_UP_PHYSICS_HEADER));
            }
            mPhysicsHeaderWait.erase(mesh_id);
            // a physics-only header has no LOD request: the wishes parked for the mesh stay for the request that
            // carries their parameters (it finds the header in the cache, or asks again)
            pending_lod_map::iterator iter = physics_only ? mPendingLOD.end() : mPendingLOD.find(mesh_id);
            if (iter != mPendingLOD.end() && iter->second.owner == request_demand)
            {
                pending_lods = iter->second;
                mPendingLOD.erase(iter);
                has_pending_lods = true;
            }
        }

        // The skin pass may have parked the subscriber before the header
        // pass ran. Schedule its next turn without waiting for another frame.
        mWake.signal();

        //check for pending requests
        if (has_pending_lods)
        {
            std::array<bool, LLVolumeLODGroup::NUM_LODS> unavailable{};
            bool has_unavailable = false;
            for (S32 i = 0; i < LLModel::NUM_LODS; ++i)
            {
                const MeshDemand demand = pending_lods.demands[i];
                if (!demand) continue;
                if (lod_size[i] > 0)
                {
                    const S64 offset = static_cast<S64>(header_size) + lod_offset[i];
                    const bool included = (!from_cache || (flags & (1u << i))) && lod_offset[i] >= 0 &&
                                          offset + lod_size[i] <= data_size;
                    if (included && i < LLVolumeLODGroup::NUM_LODS)
                    {
                        // A sibling can keep this header alive after this
                        // level was withdrawn. Retire only that level's token.
                        LLMutexLock subscribers(gMeshRepo.mMeshMutex);
                        if (!subscribed_lod(mesh_params.getSculptID(), i, demand, true))
                        {
                            unavailable[i] = has_unavailable = true;
                            continue;
                        }
                    }
                    const auto params = pending_lods.paramsFor(i, mesh_params);
                    if (included)
                    {
                        if (lodReceived(params, i, data + offset, lod_size[i], demand) == MESH_OK) continue;
                        if (first_header) invalidateMeshPart(mesh_params.getSculptID(), i, 0);
                    }
                    LLMutexLock lock(mMutex);
                    auto& req = mLODReqQ.emplace(params, i, demand);
                    req.mRequeued = included; // failed inline decode, not an untouched range
                    LLMeshRepository::sLODProcessing++;
                }
                else if (i < LLVolumeLODGroup::NUM_LODS)
                {
                    // the mesh does not have this LOD (or no data at all): the volumes waiting for it must not
                    // keep waiting, they pick the best LOD the header lists
                    unavailable[i] = has_unavailable = true;
                }
            }

            if (has_unavailable)
            {
                LLMutexLock lock(mLoadedMutex);
                for (S32 i = 0; i < LLVolumeLODGroup::NUM_LODS; ++i)
                {
                    if (unavailable[i])
                    {
                        mUnavailableQ.emplace_back(pending_lods.paramsFor(i, mesh_params), i, pending_lods.demands[i]);
                    }
                }
            }
        }
    }

    return MESH_OK;
}

EMeshProcessingResult LLMeshRepoThread::lodReceived(const LLVolumeParams& mesh_params, S32 lod, U8* data, S32 data_size,
                                                   MeshDemand demand)
{
    if (data == NULL || data_size == 0)
    {
        return MESH_NO_DATA;
    }

    LLPointer<LLVolume> volume = new LLVolume(mesh_params, LLVolumeLODGroup::getVolumeScaleFromDetail(lod));
    if (volume->unpackVolumeFaces(data, data_size))
    {
        // Use LLVolume::getNumVolumeFaces() here and not LLVolume::getNumFaces(),
        // because setMeshAssetLoaded() has not yet been called for this volume
        // (it is set later in LLMeshRepository::notifyMeshLoaded()), and
        // getNumFaces() would return the number of faces in the LLProfile
        // instead. HB
        S32 num_faces = volume->getNumVolumeFaces();
        if (num_faces > 0)
        {
            // if we have a valid SkinInfo, cache per-joint bounding boxes for this LOD
            LLPointer<LLMeshSkinInfo> skin_info = nullptr;
            {
                LLMutexLock lock(mSkinMapMutex);
                skin_map::iterator iter = mSkinMap.find(mesh_params.getSculptID());
                if (iter != mSkinMap.end())
                {
                    skin_info = iter->second;
                }
            }
            // <Vulkanstorm> never touches gAgentAvatarp from this thread (it can still be under construction on the
            // main thread): the skin copy is initialised from the published joint number table. A copy that is not
            // initialised yet is skipped, the main thread computes its rigging info on first use.
            if (skin_info.notNull())
            {
                // this thread's copy of the skin (see skinInfoReceived); a copy shared by two pool threads
                // (two LODs of one mesh) is only read here, its numbers are set by the repo thread before it is stored
                if (skin_info->mJointNumsInitialized)
                {
                    for (S32 i = 0; i < num_faces; ++i)
                    {
                        LLVolumeFace& face = volume->getVolumeFace(i);
                        LLSkinningUtil::updateRiggingInfo(skin_info, face);
                    }
                }
            }
            // </Vulkanstorm>

            LoadedMesh mesh(volume, mesh_params, lod, demand);
            {
                LLMutexLock lock(mLoadedMutex);
                mLoadedQ.push_back(mesh);
                // LLPointer is not thread safe, since we added this pointer into
                // threaded list, make sure counter gets decreased inside mutex lock
                // and won't affect mLoadedQ processing
                volume = NULL;
                // might be good idea to turn mesh into pointer to avoid making a copy
                mesh.mVolume = NULL;
            }
            {
                // make sure skin info is not removed from list while we are decreasing reference count
                LLMutexLock lock(mSkinMapMutex);
                skin_info = nullptr;
            }
            return MESH_OK;
        }
    }

    return MESH_UNKNOWN;
}

bool LLMeshRepoThread::skinInfoReceived(const LLUUID& mesh_id, U8* data, S32 data_size, MeshDemand demand)
{
    LL_PROFILE_ZONE_SCOPED;
    LLSD skin;

    if (!data || data_size <= 0)
    {
        return false;
    }
    {
        try
        {
            U32 uzip_result = LLUZipHelper::unzip_llsd(skin, data, data_size, UNZIP_ASSET_MAX_OUT);
            if (uzip_result != LLUZipHelper::ZR_OK)
            {
                LL_WARNS(LOG_MESH) << "Mesh skin info parse error.  Not a valid mesh asset!  ID:  " << mesh_id
                    << " uzip result" << uzip_result
                    << LL_ENDL;
                return false;
            }
        }
        catch (std::bad_alloc&)
        {
            LL_WARNS(LOG_MESH) << "Out of memory for mesh ID " << mesh_id << " of size: " << data_size << LL_ENDL;
            return false;
        }
    }

    {
        LLPointer<LLMeshSkinInfo> info = nullptr;
        info = new LLMeshSkinInfo(mesh_id, skin);
        if (!has_skin_bindings(*info))
        {
            LL_WARNS(LOG_MESH) << "Missing or inconsistent skin bindings for mesh " << mesh_id << LL_ENDL;
            return false;
        }

        // <Vulkanstorm> joint numbers are consistent inside LLVOAvatar and animations, but inconsistent inside meshes,
        // generate a map of mesh joint numbers to LLVOAvatar joint numbers. From the table the main thread publishes
        // after the self avatar's joints are built; without it (not published yet, or a joint it does not know) the
        // skin stays uninitialised and the main thread initialises it on first use. Never gAgentAvatarp from here.
        if (const LLJointNumTable* joint_nums = LLSkinningUtil::jointNumTables().get())
        {
            LLSkinningUtil::initJointNumsFromTable(info, *joint_nums);
        }
        // </Vulkanstorm>

        // A retired decode must not replace the worker's copy either.
        // The current owner keeps its slot until intake or a retry.
        {
            LLMutexLock lock(gMeshRepo.mMeshMutex);
            auto owner = gMeshRepo.mSkinInFlight.find(mesh_id);
            if (owner == gMeshRepo.mSkinInFlight.end() || owner->second != demand) return true;
        }
        // copy the skin info for the background thread so we can use it
        // to calculate per-joint bounding boxes when volumes are loaded
        {
            LLMutexLock lock(mSkinMapMutex);
            mSkinMap[mesh_id] = new LLMeshSkinInfo(*info);
        }

        {
            // Move the LLPointer in to the skin info queue to avoid reference
            // count modification after we leave the lock
            LLMutexLock lock(mLoadedMutex);
            mSkinInfoQ.push_back({std::move(info), demand});
        }
    }

    return true;
}

bool LLMeshRepoThread::decompositionReceived(const LLUUID& mesh_id, U8* data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    LLSD decomp;

    if (data_size > 0)
    {
        try
        {
            U32 uzip_result = LLUZipHelper::unzip_llsd(decomp, data, data_size, UNZIP_ASSET_MAX_OUT);
            if (uzip_result != LLUZipHelper::ZR_OK)
            {
                LL_WARNS(LOG_MESH) << "Mesh decomposition parse error.  Not a valid mesh asset!  ID:  " << mesh_id
                    << " uzip result: " << uzip_result
                    << LL_ENDL;
                return false;
            }
        }
        catch (const std::bad_alloc&)
        {
            LL_WARNS(LOG_MESH) << "Out of memory for mesh ID " << mesh_id << " of size: " << data_size << LL_ENDL;
            return false;
        }
    }

    {
        LLModel::Decomposition* d = new LLModel::Decomposition(decomp);
        d->mMeshID = mesh_id;
        {
            LLMutexLock lock(mLoadedMutex);
            mDecompositionQ.push_back(d);
            mAskFailures[0].erase(mesh_id);
        }
    }

    return true;
}

EMeshProcessingResult LLMeshRepoThread::physicsShapeReceived(const LLUUID& mesh_id, U8* data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    LLSD physics_shape;

    LLModel::Decomposition* d = new LLModel::Decomposition();
    d->mMeshID = mesh_id;

    if (data == NULL)
    { //no data, no physics shape exists
        d->mPhysicsShapeMesh.clear();
    }
    else
    {
        LLVolumeParams volume_params;
        volume_params.setType(LL_PCODE_PROFILE_SQUARE, LL_PCODE_PATH_LINE);
        volume_params.setSculptID(mesh_id, LL_SCULPT_TYPE_MESH);
        LLPointer<LLVolume> volume = new LLVolume(volume_params,0);

        if (volume->unpackVolumeFaces(data, data_size))
        {
            d->mPhysicsShapeMesh.clear();

            std::vector<LLVector3>& pos = d->mPhysicsShapeMesh.mPositions;
            std::vector<LLVector3>& norm = d->mPhysicsShapeMesh.mNormals;

            for (S32 i = 0; i < volume->getNumVolumeFaces(); ++i)
            {
                const LLVolumeFace& face = volume->getVolumeFace(i);

                for (S32 i = 0; i < face.mNumIndices; ++i)
                {
                    U16 idx = face.mIndices[i];

                    pos.push_back(LLVector3(face.mPositions[idx].getF32ptr()));
                    norm.push_back(LLVector3(face.mNormals[idx].getF32ptr()));
                }
            }
        }
    }

    {
        LLMutexLock lock(mLoadedMutex);
        mPhysicsQ.push_back(d);
        mAskFailures[1].erase(mesh_id);
    }
    return MESH_OK;
}

LLMeshUploadThread::LLMeshUploadThread(LLMeshUploadThread::instance_list_t& data, const LLMeshUploadThread::lod_sources_map_t& sources_list,
                                       LLVector3& scale, bool upload_textures,
                                       bool upload_skin, bool upload_joints, bool lock_scale_if_joint_position,
                                       const std::string & upload_url, LLUUID destination_folder_id, bool do_upload,
                                       LLHandle<LLWholeModelFeeObserver> fee_observer,
                                       LLHandle<LLWholeModelUploadObserver> upload_observer)
  : LLThread("mesh upload"),
    LLCore::HttpHandler(),
    mDiscarded(false),
    mDoUpload(do_upload),
    mWholeModelUploadURL(upload_url),
    mDestinationFolderId(destination_folder_id),
    mFeeObserverHandle(fee_observer),
    mUploadObserverHandle(upload_observer)
{
    mInstanceList = data;
    mLodSources = sources_list;
    mUploadTextures = upload_textures;
    mUploadSkin = upload_skin;
    mUploadJoints = upload_joints;
    mLockScaleIfJointPosition = lock_scale_if_joint_position;
    mMutex = new LLMutex();
    mPendingUploads = 0;
    mFinished = false;
    mOrigin = gAgent.getPositionAgent();
    mHost = gAgent.getRegionHost();

    mWholeModelFeeCapability = gAgent.getRegionCapability("NewFileAgentInventory");

    mOrigin += gAgent.getAtAxis() * scale.magVec();

    mMeshUploadTimeOut = gSavedSettings.getS32("MeshUploadTimeOut");

    mHttpRequest = new LLCore::HttpRequest;
    mHttpOptions = std::make_shared<LLCore::HttpOptions>();
    mHttpOptions->setTransferTimeout(mMeshUploadTimeOut);
    mHttpOptions->setUseRetryAfter(gSavedSettings.getBOOL("MeshUseHttpRetryAfter"));
    mHttpOptions->setRetries(UPLOAD_RETRY_LIMIT);
    mHttpHeaders = std::make_shared<LLCore::HttpHeaders>();
    mHttpHeaders->append(HTTP_OUT_HEADER_CONTENT_TYPE, HTTP_CONTENT_LLSD_XML);
    mHttpPolicyClass = LLAppViewer::instance()->getAppCoreHttp().getPolicy(LLAppCoreHttp::AP_UPLOADS);
}

LLMeshUploadThread::~LLMeshUploadThread()
{
    delete mHttpRequest;
    mHttpRequest = NULL;
    delete mMutex;
    mMutex = NULL;
}

LLMeshUploadThread::DecompRequest::DecompRequest(LLModel* mdl, LLModel* base_model, LLMeshUploadThread* thread)
{
    mStage = "single_hull";
    mModel = mdl;
    mDecompID = &mdl->mDecompID;
    mBaseModel = base_model;
    mThread = thread;

    //copy out positions and indices
    assignData(mdl) ;

    mThread->mFinalDecomp = this;
    mThread->mPhysicsComplete = false;
}

void LLMeshUploadThread::DecompRequest::completed()
{
    if (mThread->mFinalDecomp == this)
    {
        mThread->mPhysicsComplete = true;
    }

    llassert(mHull.size() == 1);

    mThread->mHullMap[mBaseModel] = mHull[0];
}

//called in the main thread.
void LLMeshUploadThread::preStart()
{
    //build map of LLModel refs to instances for callbacks
    for (instance_list_t::iterator iter = mInstanceList.begin(); iter != mInstanceList.end(); ++iter)
    {
        mInstance[iter->mModel].push_back(*iter);
    }
}

void LLMeshUploadThread::discard()
{
    LLMutexLock lock(mMutex);
    mDiscarded = true;
}

bool LLMeshUploadThread::isDiscarded() const
{
    LLMutexLock lock(mMutex);
    return mDiscarded;
}

void LLMeshUploadThread::run()
{
    if (mDoUpload)
    {
        doWholeModelUpload();
    }
    else
    {
        requestWholeModelFee();
    }
}

void dump_llsd_to_file(const LLSD& content, std::string filename)
{
    if (gSavedSettings.getBOOL("MeshUploadLogXML"))
    {
        filename = gDirUtilp->getExpandedFilename(LL_PATH_LOGS,
            filename);
        llofstream of(filename.c_str());
        LLSDSerialize::toPrettyXML(content,of);
    }
}

LLSD llsd_from_file(std::string filename)
{
    llifstream ifs(filename.c_str());
    LLSD result;
    LLSDSerialize::fromXML(result,ifs);
    return result;
}

void LLMeshUploadThread::packModelIntance(
    LLModel* model,
    LLMeshUploadThread::instance_list_t& instance_list,
    std::string& model_name,
    LLSD& res,
    S32& mesh_num,
    S32& texture_num,
    S32& instance_num,
    std::unordered_set<LLViewerTexture* >& textures,
    std::unordered_map<LLViewerTexture*, S32> texture_index,
    std::unordered_map<LLModel*, S32>& mesh_index,
    std::vector<std::string>& texture_list_dest,
    bool include_textures
    )
{
    LLMeshUploadData data;
    data.mBaseModel = model;

    LLModelInstance& first_instance = *(instance_list.begin());
    for (S32 i = 0; i < 5; i++)
    {
        data.mModel[i] = first_instance.mLOD[i];
    }

    if (mesh_index.find(data.mBaseModel) == mesh_index.end())
    {
        // Have not seen this model before - create a new mesh_list entry for it.
        if (model_name.empty())
        {
            model_name = data.mBaseModel->getName();
        }

        std::stringstream ostr;

        LLModel::Decomposition& decomp =
            data.mModel[LLModel::LOD_PHYSICS].notNull() ?
            data.mModel[LLModel::LOD_PHYSICS]->mPhysics :
            data.mBaseModel->mPhysics;

        decomp.mBaseHull = mHullMap[data.mBaseModel];

        LLSD mesh_header = LLModel::writeModel(
            ostr,
            data.mModel[LLModel::LOD_PHYSICS],
            data.mModel[LLModel::LOD_HIGH],
            data.mModel[LLModel::LOD_MEDIUM],
            data.mModel[LLModel::LOD_LOW],
            data.mModel[LLModel::LOD_IMPOSTOR],
            decomp,
            mUploadSkin,
            mUploadJoints,
            mLockScaleIfJointPosition,
            LLModel::WRITE_BINARY,
            false,
            data.mBaseModel->mSubmodelID);

        data.mAssetData = ostr.str();
        std::string str = ostr.str();

        res["mesh_list"][mesh_num] = LLSD::Binary(str.begin(), str.end());
        mesh_index[data.mBaseModel] = mesh_num;
        mesh_num++;
    }

    // For all instances that use this model
    for (instance_list_t::iterator instance_iter = instance_list.begin();
        instance_iter != instance_list.end();
        ++instance_iter)
    {
        LLModelInstance& instance = *instance_iter;

        LLSD instance_entry;

        for (S32 i = 0; i < 5; i++)
        {
            data.mModel[i] = instance.mLOD[i];
        }

        LLVector3 pos, scale;
        LLQuaternion rot;
        LLMatrix4 transformation = instance.mTransform;
        decomposeMeshMatrix(transformation, pos, rot, scale);
        instance_entry["position"] = ll_sd_from_vector3(pos);
        instance_entry["rotation"] = ll_sd_from_quaternion(rot);
        instance_entry["scale"] = ll_sd_from_vector3(scale);

        instance_entry["material"] = LL_MCODE_WOOD;
        if (model->mSubmodelID)
        {
            // Should it really be different?
            instance_entry["physics_shape_type"] = (U8)(LLViewerObject::PHYSICS_SHAPE_NONE);
        }
        else
        {
            instance_entry["physics_shape_type"] = data.mModel[LLModel::LOD_PHYSICS].notNull() ? (U8)(LLViewerObject::PHYSICS_SHAPE_PRIM) : (U8)(LLViewerObject::PHYSICS_SHAPE_CONVEX_HULL);
        }
        instance_entry["mesh"] = mesh_index[data.mBaseModel];
        instance_entry["mesh_name"] = instance.mLabel;

        instance_entry["face_list"] = LLSD::emptyArray();

        // We want to be able to allow more than 8 materials...
        //
        S32 end = llmin((S32)data.mBaseModel->mMaterialList.size(), instance.mModel->getNumVolumeFaces());

        for (S32 face_num = 0; face_num < end; face_num++)
        {
            // multiple faces can reuse the same material
            LLImportMaterial& material = instance.mMaterial[data.mBaseModel->mMaterialList[face_num]];
            LLSD face_entry = LLSD::emptyMap();

            LLViewerFetchedTexture* texture = NULL;

            if (material.mDiffuseMapFilename.size())
            {
                texture = FindViewerTexture(material);
            }

            if ((texture != NULL) &&
                (textures.find(texture) == textures.end()))
            {
                textures.insert(texture);
            }

            std::stringstream texture_str;
            if (texture != NULL && include_textures && mUploadTextures)
            {
                if (texture->hasSavedRawImage())
                {
                    LLImageDataLock lock(texture->getSavedRawImage());

                    LLPointer<LLImageJ2C> upload_file =
                        LLViewerTextureList::convertToUploadFile(texture->getSavedRawImage());

                    if (!upload_file.isNull() && upload_file->getDataSize() && !upload_file->isBufferInvalid())
                    {
                        texture_str.write((const char*)upload_file->getData(), upload_file->getDataSize());
                    }
                }
            }

            if (texture != NULL &&
                mUploadTextures &&
                texture_index.find(texture) == texture_index.end())
            {
                texture_index[texture] = texture_num;
                if (include_textures)
                {
                    std::string str = texture_str.str();
                    res["texture_list"][texture_num] = LLSD::Binary(str.begin(), str.end());
                }
                else
                {   // When not including the whole texture, we need to send some metadata about the image
                    // to ensure accurate price estimation. If not included, the server will assume all
                    // textures are 1024 x 1024, which could lead to a low estimate.
                    LLSD info = LLSD::emptyMap();

                    S32 texture_width = 0;
                    S32 texture_height = 0;
                    if (texture->hasSavedRawImage())
                    {
                        LLImageDataLock lock(texture->getSavedRawImage());

                        LLPointer<LLImageJ2C> upload_file = LLViewerTextureList::convertToUploadFile(texture->getSavedRawImage());

                        if (!upload_file.isNull() && upload_file->getDataSize() && !upload_file->isBufferInvalid())
                        {
                            texture_width  = upload_file->getWidth();
                            texture_height = upload_file->getHeight();
                        }
                    }

                    if ((texture_width <= 0) || (texture_height <= 0))
                    {
                        // Fall back to the texture's stored dimensions if we can't get dimensions from the raw image.
                        texture_width = texture->getFullWidth();
                        texture_height = texture->getFullHeight();
                    }

                    info["width"] = texture_width;
                    info["height"] = texture_height;
                    res["texture_info"][texture_num] = info;
                    res["texture_list"][texture_num] = LLSD::Binary(); // empty binary to indicate texture is not included, for older server compatibility
                }
                // store indexes for error handling;
                texture_list_dest.push_back(material.mDiffuseMapFilename);
                texture_num++;
            }

            // Subset of TextureEntry fields.
            if (texture != NULL && mUploadTextures)
            {
                face_entry["image"] = texture_index[texture];
                face_entry["scales"] = 1.0;
                face_entry["scalet"] = 1.0;
                face_entry["offsets"] = 0.0;
                face_entry["offsett"] = 0.0;
                face_entry["imagerot"] = 0.0;
            }
            face_entry["diffuse_color"] = ll_sd_from_color4(material.mDiffuseColor);
            face_entry["fullbright"] = material.mFullbright;
            instance_entry["face_list"][face_num] = face_entry;
        }

        res["instance_list"][instance_num] = instance_entry;
        instance_num++;
    }
}

void LLMeshUploadThread::wholeModelToLLSD(LLSD& dest, std::vector<std::string>& texture_list_dest, bool include_textures)
{
    LLSD result;

    LLSD res;
    if (mDestinationFolderId.isNull())
    {
        result["folder_id"] = gInventory.findUserDefinedCategoryUUIDForType(LLFolderType::FT_OBJECT);
        result["texture_folder_id"] = gInventory.findUserDefinedCategoryUUIDForType(LLFolderType::FT_TEXTURE);
    }
    else
    {
        result["folder_id"] = mDestinationFolderId;
        result["texture_folder_id"] = mDestinationFolderId;
    }
    result["asset_type"] = "mesh";
    result["inventory_type"] = "object";
    result["description"] = "(No Description)";
    result["next_owner_mask"] = LLSD::Integer(LLFloaterPerms::getNextOwnerPerms("Uploads"));
    result["group_mask"] = LLSD::Integer(LLFloaterPerms::getGroupPerms("Uploads"));
    result["everyone_mask"] = LLSD::Integer(LLFloaterPerms::getEveryonePerms("Uploads"));

    res["mesh_list"] = LLSD::emptyArray();
    res["texture_list"] = LLSD::emptyArray();
    res["instance_list"] = LLSD::emptyArray();
    LLSD& lod_sources = res["source_format"];
    lod_sources["high"] = 0;
    for (auto &source : mLodSources)
    {
        lod_sources[source.first] = source.second;
    }
    S32 mesh_num = 0;
    S32 texture_num = 0;
    S32 instance_num = 0;

    std::unordered_set<LLViewerTexture* > textures;
    std::unordered_map<LLViewerTexture*,S32> texture_index;

    std::unordered_map<LLModel*,S32> mesh_index;
    std::string model_name;

    // If server gets a m1, m2, m3, m4 list, m1 becomes the root
    // and the rest go as m4, m3, m2
    // to counter that mInstance is sorted as m4, m3, m2, m1
    // and we grab m1 from the end and send it first
    LLModel* root_model = nullptr;
    for (instance_map_t::reverse_iterator iter = mInstance.rbegin(); iter != mInstance.rend(); ++iter)
    {
        if (iter->first->mSubmodelID)
        {
            // Submodel can't be root
            continue;
        }
        root_model = iter->first;
        packModelIntance(
            iter->first,
            iter->second,
            model_name,
            res,
            mesh_num,
            texture_num,
            instance_num,
            textures,
            texture_index,
            mesh_index,
            texture_list_dest,
            include_textures);
        break;
    }

    // Handle models, ignore submodels for now.
    // Probably should pre-sort by mSubmodelID instead of running twice.
    // Note: mInstance should be sorted by model name for the sake of
    // deterministic order.
    for (auto& iter : mInstance)
    {
        if (iter.first->mSubmodelID)
        {
            // These are handled below to insure correct parenting order on creation
            // due to map walking being based on model address (aka random)
            continue;
        }
        if (root_model == iter.first)
        {
            // Reached root, root was already packed and is last non-submodel
            break;
        }
        packModelIntance(
            iter.first,
            iter.second,
            model_name,
            res,
            mesh_num,
            texture_num,
            instance_num,
            textures,
            texture_index,
            mesh_index,
            texture_list_dest,
            include_textures);
    }

    // Now handle the submodels.
    for (auto& iter : mInstance)
    {
        if (!iter.first->mSubmodelID)
        {
            // These were handled above already...
            continue;
        }
        packModelIntance(
            iter.first,
            iter.second,
            model_name,
            res,
            mesh_num,
            texture_num,
            instance_num,
            textures,
            texture_index,
            mesh_index,
            texture_list_dest,
            include_textures);
    }

    if (model_name.empty()) model_name = "mesh model";
    result["name"] = model_name;
    res["metric"] = "MUT_Unspecified";
    result["asset_resources"] = res;
    dump_llsd_to_file(result,make_dump_name("whole_model_",dump_num));

    dest = result;
}

void LLMeshUploadThread::generateHulls()
{
    bool has_valid_requests = false ;

    for (instance_map_t::iterator iter = mInstance.begin(); iter != mInstance.end(); ++iter)
    {
        LLMeshUploadData data;
        data.mBaseModel = iter->first;

        LLModelInstance& instance = *(iter->second.begin());

        for (S32 i = 0; i < 5; i++)
        {
            data.mModel[i] = instance.mLOD[i];
        }

        //queue up models for hull generation
        LLModel* physics = NULL;

        if (data.mModel[LLModel::LOD_PHYSICS].notNull())
        {
            physics = data.mModel[LLModel::LOD_PHYSICS];
        }
        else if (data.mModel[LLModel::LOD_LOW].notNull())
        {
            physics = data.mModel[LLModel::LOD_LOW];
        }
        else if (data.mModel[LLModel::LOD_MEDIUM].notNull())
        {
            physics = data.mModel[LLModel::LOD_MEDIUM];
        }
        else
        {
            physics = data.mModel[LLModel::LOD_HIGH];
        }

        llassert(physics != NULL);

        DecompRequest* request = new DecompRequest(physics, data.mBaseModel, this);
        if(request->isValid())
        {
            gMeshRepo.mDecompThread->submitRequest(request);
            has_valid_requests = true ;
        }
    }

    if (has_valid_requests)
    {
        // *NOTE:  Interesting livelock condition on shutdown.  If there
        // is an upload request in generateHulls() when shutdown starts,
        // the main thread isn't available to manage communication between
        // the decomposition thread and the upload thread and this loop
        // wouldn't complete in turn stalling the main thread.  The check
        // on isDiscarded() prevents that.
        while (! mPhysicsComplete && ! isDiscarded())
        {
            apr_sleep(100);
        }
    }
}

void LLMeshUploadThread::doWholeModelUpload()
{
    LL_DEBUGS(LOG_MESH) << "Starting model upload.  Instances:  " << mInstance.size() << LL_ENDL;

    if (mWholeModelUploadURL.empty())
    {
        LL_WARNS(LOG_MESH) << "Missing mesh upload capability, unable to upload, fee request failed."
                           << LL_ENDL;
    }
    else
    {
        generateHulls();
        LL_DEBUGS(LOG_MESH) << "Hull generation completed." << LL_ENDL;

        mModelData = LLSD::emptyMap();
        mTextureFiles.clear();
        wholeModelToLLSD(mModelData, mTextureFiles, true);
        LLSD body = mModelData["asset_resources"];

        dump_llsd_to_file(body, make_dump_name("whole_model_body_", dump_num));

        LLCore::HttpHandle handle = LLCoreHttpUtil::requestPostWithLLSD(mHttpRequest,
                                                                        mHttpPolicyClass,
                                                                        mWholeModelUploadURL,
                                                                        body,
                                                                        mHttpOptions,
                                                                        mHttpHeaders,
                                                                        LLCore::HttpHandler::ptr_t(this, &NoOpDeletor));
        if (LLCORE_HTTP_HANDLE_INVALID == handle)
        {
            mHttpStatus = mHttpRequest->getStatus();

            LL_WARNS(LOG_MESH) << "Couldn't issue request for full model upload.  Reason:  " << mHttpStatus.toString()
                               << " (" << mHttpStatus.toTerseString() << ")"
                               << LL_ENDL;
        }
        else
        {
            U32 sleep_time(10);

            LL_DEBUGS(LOG_MESH) << "POST request issued." << LL_ENDL;

            mHttpRequest->update(0);
            while (! LLApp::isExiting() && ! finished() && ! isDiscarded())
            {
                ms_sleep(sleep_time);
                sleep_time = llmin(250U, sleep_time + sleep_time);
                mHttpRequest->update(0);
            }

            if (isDiscarded())
            {
                LL_DEBUGS(LOG_MESH) << "Mesh upload operation discarded." << LL_ENDL;
            }
            else
            {
                LL_DEBUGS(LOG_MESH) << "Mesh upload operation completed." << LL_ENDL;
            }
        }
    }
}

void LLMeshUploadThread::requestWholeModelFee()
{
    dump_num++;

    generateHulls();

    mModelData = LLSD::emptyMap();
    mTextureFiles.clear();
    wholeModelToLLSD(mModelData, mTextureFiles, false);
    dump_llsd_to_file(mModelData, make_dump_name("whole_model_fee_request_", dump_num));
    LLCore::HttpHandle handle = LLCoreHttpUtil::requestPostWithLLSD(mHttpRequest,
                                                                    mHttpPolicyClass,
                                                                    mWholeModelFeeCapability,
                                                                    mModelData,
                                                                    mHttpOptions,
                                                                    mHttpHeaders,
                                                                    LLCore::HttpHandler::ptr_t(this, &NoOpDeletor));
    if (LLCORE_HTTP_HANDLE_INVALID == handle)
    {
        mHttpStatus = mHttpRequest->getStatus();

        LL_WARNS(LOG_MESH) << "Couldn't issue request for model fee.  Reason:  " << mHttpStatus.toString()
                           << " (" << mHttpStatus.toTerseString() << ")"
                           << LL_ENDL;
    }
    else
    {
        U32 sleep_time(10);

        mHttpRequest->update(0);
        while (! LLApp::isExiting() && ! finished() && ! isDiscarded())
        {
            ms_sleep(sleep_time);
            sleep_time = llmin(250U, sleep_time + sleep_time);
            mHttpRequest->update(0);
        }
        if (isDiscarded())
        {
            LL_DEBUGS(LOG_MESH) << "Mesh fee query operation discarded." << LL_ENDL;
        }
    }
}


// Does completion duty for both fee queries and actual uploads.
void LLMeshUploadThread::onCompleted(LLCore::HttpHandle handle, LLCore::HttpResponse * response)
{
    // QA/Devel:  0x2 to enable fake error import on upload, 0x1 on fee check
    const S32 fake_error(gSavedSettings.getS32("MeshUploadFakeErrors") & (mDoUpload ? 0xa : 0x5));
    LLCore::HttpStatus status(response->getStatus());
    if (fake_error)
    {
        status = (fake_error & 0x0c) ? LLCore::HttpStatus(500) : LLCore::HttpStatus(200);
    }
    std::string reason(status.toString());
    LLSD body;

    mFinished = true;

    if (mDoUpload)
    {
        // model upload case
        LLWholeModelUploadObserver * observer(mUploadObserverHandle.get());

        if (! status)
        {
            LL_WARNS(LOG_MESH) << "Upload failed.  Reason:  " << reason
                               << " (" << status.toTerseString() << ")"
                               << LL_ENDL;

            // Build a fake body for the alert generator
            body["error"] = LLSD::emptyMap();
            body["error"]["message"] = reason;
            body["error"]["identifier"] = "NetworkError";       // from asset-upload/upload_util.py
            log_upload_error(status, body, "upload", mModelData["name"].asString(), mTextureFiles);

            if (observer)
            {
                doOnIdleOneTime(boost::bind(&LLWholeModelUploadObserver::onModelUploadFailure, observer));
            }
        }
        else
        {
            if (fake_error & 0x2)
            {
                body = llsd_from_file("fake_upload_error.xml");
            }
            else
            {
                // *TODO:  handle error in conversion process
                LLCoreHttpUtil::responseToLLSD(response, true, body);
            }
            dump_llsd_to_file(body, make_dump_name("whole_model_upload_response_", dump_num));

            if (body["state"].asString() == "complete")
            {
                // requested "mesh" asset type isn't actually the type
                // of the resultant object, fix it up here.
                mModelData["asset_type"] = "object";
                gMeshRepo.updateInventory(LLMeshRepository::inventory_data(mModelData, body));

                if (observer)
                {
                    doOnIdleOneTime(boost::bind(&LLWholeModelUploadObserver::onModelUploadSuccess, observer));
                }
            }
            else
            {
                LL_WARNS(LOG_MESH) << "Upload failed.  Not in expected 'complete' state." << LL_ENDL;
                log_upload_error(status, body, "upload", mModelData["name"].asString(), mTextureFiles);

                if (observer)
                {
                    doOnIdleOneTime(boost::bind(&LLWholeModelUploadObserver::onModelUploadFailure, observer));
                }
            }
        }
    }
    else
    {
        // model fee case
        LLWholeModelFeeObserver* observer(mFeeObserverHandle.get());
        mWholeModelUploadURL.clear();

        if (! status)
        {
            LL_WARNS(LOG_MESH) << "Fee request failed.  Reason:  " << reason
                               << " (" << status.toTerseString() << ")"
                               << LL_ENDL;

            // Build a fake body for the alert generator
            body["error"] = LLSD::emptyMap();
            body["error"]["message"] = reason;
            body["error"]["identifier"] = "NetworkError";       // from asset-upload/upload_util.py
            log_upload_error(status, body, "fee", mModelData["name"].asString(), mTextureFiles);

            if (observer)
            {
                observer->setModelPhysicsFeeErrorStatus(status.toULong(), reason, body["error"]);
            }
        }
        else
        {
            if (fake_error & 0x1)
            {
                body = llsd_from_file("fake_upload_error.xml");
            }
            else
            {
                // *TODO:  handle error in conversion process
                LLCoreHttpUtil::responseToLLSD(response, true, body);
            }
            dump_llsd_to_file(body, make_dump_name("whole_model_fee_response_", dump_num));

            if (body["state"].asString() == "upload")
            {
                mWholeModelUploadURL = body["uploader"].asString();

                if (observer)
                {
                    body["data"]["upload_price"] = body["upload_price"];
                    observer->onModelPhysicsFeeReceived(body["data"], mWholeModelUploadURL);
                }
            }
            else
            {
                LL_WARNS(LOG_MESH) << "Fee request failed.  Not in expected 'upload' state." << LL_ENDL;
                log_upload_error(status, body, "fee", mModelData["name"].asString(), mTextureFiles);

                if (observer)
                {
                    observer->setModelPhysicsFeeErrorStatus(status.toULong(), reason, body["error"]);
                }
            }
        }
    }
}


// Main thread, one delivery pass. The local skin queue owns the skin pointers.
// Mark geometry in publication order, but run the avatar work with the skin
// installed, after any LOD redirects. Never wait for another pass or tick.
struct MeshSkinBatch
{
    struct Mark
    {
        LLPointer<LLVOVolume> object;
        LLPointer<LLVolume> displayed;
    };
    const std::deque<LLMeshRepoThread::LoadedSkin>& ready;
    boost::unordered_flat_map<MeshDemand, const LLMeshSkinInfo*> by_demand;
    boost::container::small_vector<Mark, 128> marked;
    size_t next = 0;
    boost::unordered_flat_map<LLVOVolume*, size_t> by_object;

    explicit MeshSkinBatch(const std::deque<LLMeshRepoThread::LoadedSkin>& skins) : ready(skins)
    {
        if (ready.size() > 4)
        {
            by_demand.reserve(ready.size());
            for (const auto& skin : ready) by_demand.try_emplace(skin.mDemand, skin.mInfo.get());
        }
    }

    bool hasSkin(const LLUUID& id, MeshDemand demand) const
    {
        if (!by_demand.empty())
        {
            const auto skin = by_demand.find(demand);
            return skin != by_demand.end() && skin->second->mMeshID == id;
        }
        return std::any_of(ready.begin(), ready.end(), [&](const auto& skin)
        {
            return skin.mDemand == demand && skin.mInfo->mMeshID == id;
        });
    }

    bool take(LLVOVolume* object)
    {
        if (next == marked.size()) return false;
        // Most pairs have the same subscriber order. Index only the remaining
        // recipients if the two streams diverge, including on cancellation.
        if (marked[next].object.get() == object)
        {
            return marked[next++].displayed.get() == object->getVolume();
        }
        if (by_object.empty())
        {
            by_object.reserve(marked.size() - next);
            for (size_t i = next; i < marked.size(); ++i) by_object.emplace(marked[i].object.get(), i);
        }
        auto it = by_object.find(object);
        if (it == by_object.end() || it->second < next) return false;
        auto& mark = marked[it->second];
        if (!mark.displayed.get()) return false;
        const bool same = mark.displayed.get() == object->getVolume();
        mark.displayed = nullptr;
        return same;
    }

    void finish()
    {
        // A callback can cancel a skin subscription without destroying the
        // volume. Its original geometry notification must still complete.
        for (; next < marked.size(); ++next)
        {
            auto& mark = marked[next];
            LLVOVolume* object = mark.object;
            if (!mark.displayed.get() || object->isDead()) continue;
            auto* current = object->getVolume();
            if (current == mark.displayed.get()) object->finishMeshLoaded();
            else if (current && current->getParams() == mark.displayed->getParams())
                object->notifyMeshLoaded();
        }
    }
};

// Thread: main, without a lock: the objects told of their meshes may ask for others.
// Meshes are streamed (llmeshstream.h): each frame hands over a share of what has arrived, the most urgent first. Of one
// mesh the success goes before the failure. Skins and all other failures go at once.
void LLMeshRepoThread::notifyLoadedMeshes()
{
    if (!mMutex)
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED;

    std::deque<LoadedMesh> loaded_queue;
    std::deque<LODRequest> unavil_queue;
    std::deque<LoadedSkin> skin_info_q;
    std::deque<UUIDBasedRequest> skin_info_unavail_q;
    std::list<LLModel::Decomposition*> decomp_q;
    std::list<LLModel::Decomposition*> physics_q;
    std::vector<FailedAsk> due;
    F64 now;
    {
        LLMutexLock lock(mLoadedMutex);
        loaded_queue.swap(mLoadedQ);
        unavil_queue.swap(mUnavailableQ);
        skin_info_q.swap(mSkinInfoQ);
        skin_info_unavail_q.swap(mSkinUnavailableQ);
        decomp_q.swap(mDecompositionQ);
        physics_q.swap(mPhysicsQ);
        // The asks that ended without data and whose wait is over are forgotten, so that the next ask for them starts
        // a new request.
        now = LLTimer::getTotalSeconds();
        for (auto it = mFailedAskQ.begin(); it != mFailedAskQ.end();)
        {
            if (it->mAskAgainAt <= now)
            {
                due.push_back(*it);
                it = mFailedAskQ.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    const bool update_metrics = !loaded_queue.empty() || !unavil_queue.empty();

    auto& delivery = gMeshRepo.mDeliveryLog;
    delivery.begin(now, !loaded_queue.empty() || mStream.size() || !skin_info_q.empty(),
                   [](unsigned second, const llmeshstream::DeliveryWindow& window)
                   {
                       LL_INFOS("MeshDelivery") << "mesh_delivery second=" << second << window << LL_ENDL;
                   });
    const F64 started = delivery.recording ? static_cast<F64>(LLTimer::getTotalSeconds()) : 0.;
    auto* sample = delivery.recording ? &delivery.pass.results : nullptr;
    for (LoadedMesh& mesh : loaded_queue)
    {
        size_t bytes = 0; // position, normal, tangent, weights and indices, about
        for (S32 i = 0; i < mesh.mVolume->getNumVolumeFaces(); ++i)
        {
            const auto& face = mesh.mVolume->getVolumeFace(i);
            bytes += (size_t)face.mNumVertices * 64 + (size_t)face.mNumIndices * 2;
        }
        if (sample) delivery.pass.before_bytes += bytes;
        mStream.add(std::move(mesh), bytes, LLTimer::getTotalSeconds());
    }
    if (sample) delivery.pass.before = mStream.size();
    // Display may skip a view or generate many views during one application tick.
    const U32 tick = LLFrameTimer::getFrameCount();
    std::optional<MeshSkinBatch> batch;
    if (mStreamFrame != tick)
    {
        mStreamFrame = tick;
        // a teleport, or somebody who left: without anybody who waits it would only take up a share
        auto abandoned = [](const LoadedMesh& mesh)
        {
            auto& waiting = gMeshRepo.mLoadingMeshes[mesh.mLOD];
            const auto it = waiting.find(mesh.mMeshParams.getSculptID());
            if (it == waiting.end()) return true;
            // A replacement may join the same issued decode. A duplicate
            // completion must never consume a later orientation's request.
            const auto& data = it->second;
            if (data.mIssued && mesh.mDemand != data.mIssued) return true;
            if (!data.mIssued && mesh.mDemand != data.mDemand &&
                (mesh.mMeshParams.getSculptType() & LL_SCULPT_FLAG_MASK) != data.mOrientation) return true;
            if (!it->second.mVolumes.empty()) return false;
            if (it->second.mIssued == mesh.mDemand)
            {
                LLMutexLock lock(gMeshRepo.mMeshMutex);
                waiting.erase(it);
            }
            return true;
        };
        mStream.drop(abandoned, sample);
        // as when it was asked for: as urgent as the most urgent of the objects that wait for it
        auto urgency = [](const LoadedMesh& mesh)
        {
            F32 score = 0.f;
            const auto& waiting = gMeshRepo.mLoadingMeshes[mesh.mLOD];
            if (const auto it = waiting.find(mesh.mMeshParams.getSculptID()); it != waiting.end())
            {
                it->second.mVolumes.each([&](LLVOVolume* volume)
                {
                    score = llmax(score, calculate_score(volume));
                });
            }
            return score;
        };
        if (mStream.size() && !skin_info_q.empty()) batch.emplace(skin_info_q);
        auto give = [pairs = batch ? &*batch : nullptr](const LoadedMesh& mesh)
        {
            if (mesh.mVolume->getNumVolumeFaces() > 0)
            {
                gMeshRepo.notifyMeshLoaded(mesh.mMeshParams, mesh.mVolume, mesh.mLOD, pairs);
            }
            else
            {
                gMeshRepo.notifyMeshUnavailable(mesh.mMeshParams, mesh.mLOD,
                                                LLVolumeLODGroup::getVolumeDetailFromScale(mesh.mVolume->getDetail()), mesh.mDemand);
            }
        };
        mStream.play(llmeshstream::Pace::after(gFrameIntervalSeconds.value()),
                     [] { return LLTimer::getTotalSeconds(); }, urgency, abandoned, give, sample);
    }
    if (sample)
    {
        delivery.pass.after = mStream.size();
        delivery.pass.interval_us = static_cast<U64>(gFrameIntervalSeconds.value() * 1.e6 + .5);
        const F64 elapsed = static_cast<F64>(LLTimer::getTotalSeconds()) - started;
        delivery.pass.geometry_us = elapsed > 0. ? static_cast<U64>(elapsed * 1.e6 + .5) : 0;
    }

    unavil_queue.insert(unavil_queue.begin(), mHeldUnavailable.begin(), mHeldUnavailable.end());
    mHeldUnavailable.clear();
    for (const auto& req : unavil_queue)
    {
        auto same = [&req](const LoadedMesh& mesh)
        {
            return mesh.mDemand == req.mDemand && mesh.mLOD == req.mLOD &&
                   mesh.mMeshParams.getSculptID() == req.mMeshParams.getSculptID();
        };
        if (mStream.any(same))
        {
            mHeldUnavailable.push_back(req);
        }
        else
        {
            gMeshRepo.notifyMeshUnavailable(req.mMeshParams, req.mLOD, req.mLOD, req.mDemand, req.mFailure);
        }
    }
    for (const auto& skin : skin_info_q)
    {
        gMeshRepo.notifySkinInfoReceived(skin.mInfo, skin.mDemand, batch && !batch->marked.empty() ? &*batch : nullptr);
    }
    if (batch) batch->finish();
    if (sample) delivery.finish();
    for (const auto& req : skin_info_unavail_q)
    {
        gMeshRepo.notifySkinInfoUnavailable(req.mId, req.mDemand, req.mFailure);
    }
    for (LLModel::Decomposition* decomp : decomp_q)
    {
        gMeshRepo.notifyDecompositionReceived(decomp, false);
    }
    for (LLModel::Decomposition* decomp : physics_q)
    {
        gMeshRepo.notifyDecompositionReceived(decomp, true);
    }
    for (const FailedAsk& ask : due)
    {
        if (ask.mPhysics)
        {
            gMeshRepo.mLoadingPhysicsShapes.erase(ask.mId);
        }
        else
        {
            gMeshRepo.mLoadingDecompositions.erase(ask.mId);
        }
    }

    if (update_metrics)
    {
        // Ping time-to-load metrics for mesh download operations.
        LLMeshRepository::metricsProgress(0);
    }
}

S32 LLMeshRepoThread::getActualMeshLOD(const LLVolumeParams& mesh_params, S32 lod)
{ //only ever called from main thread
    LLMutexLock lock(mHeaderMutex);
    mesh_header_map::iterator iter = mMeshHeader.find(mesh_params.getSculptID());

    if (iter != mMeshHeader.end())
    {
        auto& header = iter->second;
        if (header.mHeaderSize > 0)
        {
            return LLMeshRepository::getActualMeshLOD(header, lod);
        }
    }

    return lod;
}

//static
S32 LLMeshRepository::getActualMeshLOD(LLMeshHeader& header, S32 lod)
{
    lod = llclamp(lod, 0, 3);

    if (header.m404)
    {
        return -1;
    }

    S32 version = header.mVersion;

    if (version > MAX_MESH_VERSION)
    {
        return -1;
    }

    if (header.mLodSize[lod] > 0)
    {
        return lod;
    }

    //search down to find the next available lower lod
    for (S32 i = lod-1; i >= 0; --i)
    {
        if (header.mLodSize[i] > 0)
        {
            return i;
        }
    }

    //search up to find then ext available higher lod
    for (S32 i = lod+1; i < LLVolumeLODGroup::NUM_LODS; ++i)
    {
        if (header.mLodSize[i] > 0)
        {
            return i;
        }
    }

    //header exists and no good lod found, treat as 404
    header.m404 = true;

    return -1;
}

// Handle failed or successful requests for mesh assets.
//
// Support for 200 responses was added for several reasons.  One,
// a service or cache can ignore range headers and give us a
// 200 with full asset should it elect to.  We also support
// a debug flag which disables range requests for those very
// few users that have some sort of problem with their networking
// services.  But the 200 response handling is suboptimal:  rather
// than cache the whole asset, we just extract the part that would
// have been sent in a 206 and process that.  Inefficient but these
// are cases far off the norm.
void LLMeshHandlerBase::onCompleted(LLCore::HttpHandle handle, LLCore::HttpResponse * response)
{
    LL_PROFILE_ZONE_SCOPED;
    mProcessed = true;

    unsigned int retries(0U);
    response->getRetries(NULL, &retries);
    LLMeshRepository::sHTTPRetryCount += retries;

    LLCore::HttpStatus status(response->getStatus());
    if (! status || MESH_HTTP_RESPONSE_FAILED)
    {
        processFailure(status);
        ++LLMeshRepository::sHTTPErrorCount;
    }
    else
    {
        // From texture fetch code and may apply here:
        //
        // A warning about partial (HTTP 206) data.  Some grid services
        // do *not* return a 'Content-Range' header in the response to
        // Range requests with a 206 status.  We're forced to assume
        // we get what we asked for in these cases until we can fix
        // the services.
        //
        // May also need to deal with 200 status (full asset returned
        // rather than partial) and 416 (request completely unsatisfyable).
        // Always been exposed to these but are less likely here where
        // speculative loads aren't done.
        LLCore::BufferArray * body(response->getBody());
        S32 body_offset(0);
        U8 * data(NULL);
        auto data_size(body ? body->size() : 0);

        if (data_size > 0)
        {
            static const LLCore::HttpStatus par_status(HTTP_PARTIAL_CONTENT);

            unsigned int offset(0), length(0), full_length(0);

            if (par_status == status)
            {
                // 206 case
                response->getRange(&offset, &length, &full_length);
                if (! offset && ! length)
                {
                    // This is the case where we receive a 206 status but
                    // there wasn't a useful Content-Range header in the response.
                    // This could be because it was badly formatted but is more
                    // likely due to capabilities services which scrub headers
                    // from responses.  Assume we got what we asked for...`
                    // length = data_size;
                    offset = mOffset;
                }
            }
            else
            {
                // 200 case, typically
                offset = 0;
            }

            // *DEBUG:  To test validation below
            // offset += 1;

            // Validate that what we think we received is consistent with
            // what we've asked for.  I.e. first byte we wanted lies somewhere
            // in the response.
            if (offset > mOffset
                || (offset + data_size) <= mOffset
                || (mOffset - offset) >= data_size)
            {
                // No overlap with requested range.  Fail request with
                // suitable error.  Shouldn't happen unless server/cache/ISP
                // is doing something awful.
                LL_WARNS(LOG_MESH) << "Mesh response (bytes ["
                                   << offset << ".." << (offset + length - 1)
                                   << "]) didn't overlap with request's origin (bytes ["
                                   << mOffset << ".." << (mOffset + mRequestedBytes - 1)
                                   << "])." << LL_ENDL;
                processFailure(LLCore::HttpStatus(LLCore::HttpStatus::LLCORE, LLCore::HE_INV_CONTENT_RANGE_HDR));
                ++LLMeshRepository::sHTTPErrorCount;
                goto common_exit;
            }

            // *TODO: Try to get rid of data copying and add interfaces
            // that support BufferArray directly.  Introduce a two-phase
            // handler, optional first that takes a body, fallback second
            // that requires a temporary allocation and data copy.
            body_offset = mOffset - offset;
            data = new(std::nothrow) U8[data_size - body_offset];
            if (data)
            {
                body->read(body_offset, (char *) data, data_size - body_offset);
                LLMeshRepository::sBytesReceived += static_cast<U32>(data_size);
            }
            else
            {
                LL_WARNS(LOG_MESH) << "Failed to allocate " << data_size - body_offset << " memory for mesh response" << LL_ENDL;
                processFailure(LLCore::HttpStatus(LLCore::HttpStatus::LLCORE, LLCore::HE_BAD_ALLOC));
                ++LLMeshRepository::sHTTPErrorCount;
                goto common_exit; // the failure is reported, processData() has no data to work with
            }
        }

        processData(body, body_offset, data, static_cast<S32>(data_size) - body_offset);

        if (mHasDataOwnership)
        {
            delete [] data;
        }
    }

    // Release handler
common_exit:
    gMeshRepo.mThread->mHttpRequestSet.erase(this->shared_from_this());
}


LLMeshHeaderHandler::~LLMeshHeaderHandler()
{
    if (!mProcessed && !LLApp::isExiting() && gMeshRepo.mThread && !gMeshRepo.mThread->isShuttingDown())
    {
        LL_WARNS(LOG_MESH) << "Mesh header fetch canceled unexpectedly." << LL_ENDL;
        gMeshRepo.mThread->headerFailed(mMeshParams, false, mStats, mPhysicsOnly);
    }
    LLMeshRepoThread::decActiveHeaderRequests();
}

void LLMeshHeaderHandler::processFailure(LLCore::HttpStatus status)
{
    // Can't get the header so none of the LODs or the skin will be available.  A transient failure is asked again
    // by headerFailed (the schedule of llmeshretry.h, then given up with its one warning); anything else is final, and
    // remembered as "no data" (404, 410, any other 4xx that is not transient).
    const bool final_failure = !isTransientFailure(status);
    if (final_failure)
    {
        LL_WARNS(LOG_MESH) << "Error during mesh header handling.  ID:  " << mMeshParams.getSculptID()
                           << ", Reason:  " << status.toString()
                           << " (" << status.toTerseString() << ").  The mesh has no data."
                           << LL_ENDL;
    }
    else
    {
        LL_INFOS(LOG_MESH) << "Error during mesh header handling.  ID:  " << mMeshParams.getSculptID()
                           << ", Reason:  " << status.toString()
                           << " (" << status.toTerseString() << ")."
                           << LL_ENDL;
    }

    gMeshRepo.mThread->headerFailed(mMeshParams, final_failure, mStats, mPhysicsOnly);
}

void LLMeshHeaderHandler::processData(LLCore::BufferArray * /* body */, S32 /* body_offset */,
                                      U8 * data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    LLUUID mesh_id = mMeshParams.getSculptID();
    bool success = (!MESH_HEADER_PROCESS_FAILED)
        && ((data != NULL) == (data_size > 0)); // if we have data but no size or have size but no data, something is wrong;
    llassert(success);
    EMeshProcessingResult res = MESH_UNKNOWN;
    if (success)
    {
        res = gMeshRepo.mThread->headerReceived(mMeshParams, data, data_size, 0, mPhysicsOnly, 0, mStats.mDemand);
        success = (res == MESH_OK);
    }
    if (! success)
    {
        // *TODO:  Get real reason for parse failure here.  Might we want to retry?
        LL_WARNS(LOG_MESH) << "Unable to parse mesh header.  ID:  " << mesh_id
                           << ", Size: " << data_size
                           << ", Reason: " << res << " The mesh has no data."
                           << LL_ENDL;

        // Can't get the header so none of the LODs or the skin will be available (what the sim sent is not a header)
        gMeshRepo.mThread->headerFailed(mMeshParams, true, mStats, mPhysicsOnly);
    }
}

LLMeshLODHandler::~LLMeshLODHandler()
{
    if (!mProcessed && !LLApp::isExiting() && gMeshRepo.mThread && !gMeshRepo.mThread->isShuttingDown())
    {
        LL_WARNS(LOG_MESH) << "Mesh LOD fetch canceled unexpectedly." << LL_ENDL;
        if (mStats.canRetry())
        {
            mStats.updateTime();
            gMeshRepo.mThread->retryLOD(mMeshParams, mLOD, mStats);
        }
        else
        {
            gMeshRepo.mThread->failLOD(mMeshParams, mLOD, mStats, true);
        }
    }
    LLMeshRepoThread::decActiveLODRequests();
}

void LLMeshLODHandler::processFailure(LLCore::HttpStatus status)
{
    RequestStats retry_stats;
    if (retryStats(status, retry_stats))
    {
        LL_INFOS(LOG_MESH) << "Error during mesh LOD handling.  ID:  " << mMeshParams.getSculptID()
                           << ", Reason:  " << status.toString()
                           << " (" << status.toTerseString() << ").  Retrying."
                           << LL_ENDL;

        gMeshRepo.mThread->retryLOD(mMeshParams, mLOD, retry_stats);
        return;
    }

    LL_WARNS(LOG_MESH) << "Error during mesh LOD handling.  ID:  " << mMeshParams.getSculptID()
                       << ", Reason:  " << status.toString()
                       << " (" << status.toTerseString() << ").  Not retrying."
                       << LL_ENDL;

    gMeshRepo.mThread->failLOD(mMeshParams, mLOD, mStats, isTransientFailure(status));
}
void LLMeshLODHandler::processLod(U8* data, S32 data_size)
{
    EMeshProcessingResult result = gMeshRepo.mThread->lodReceived(mMeshParams, mLOD, data, data_size, mStats.mDemand);
    if (result == MESH_OK)
    {
        gMeshRepo.mThread->cacheMeshPart(mMeshParams.getSculptID(), mLOD, mOffset, mRequestedBytes, data, data_size);
    }
    else
    {
        LL_WARNS(LOG_MESH) << "Error during mesh LOD processing.  ID:  " << mMeshParams.getSculptID()
            << ", Reason: " << result
            << " LOD: " << mLOD
            << " Data size: " << data_size
            << " Not retrying."
            << LL_ENDL;
        gMeshRepo.mThread->failLOD(mMeshParams, mLOD, mStats, false);
    }
}

void LLMeshLODHandler::processData(LLCore::BufferArray * /* body */, S32 /* body_offset */,
                                   U8 * data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    if ((!MESH_LOD_PROCESS_FAILED)
        && ((data != NULL) == (data_size > 0))) // if we have data but no size or have size but no data, something is wrong
    {
        LLMeshHandlerBase::ptr_t shrd_handler = shared_from_this();
        bool posted = gMeshRepo.mThread->mMeshThreadPool->getQueue().post(
            [shrd_handler, data, data_size]
            ()
        {
            if (gMeshRepo.mThread->isShuttingDown())
            {
                delete[] data;
                return;
            }
            LLMeshLODHandler* handler = (LLMeshLODHandler * )shrd_handler.get();
            handler->processLod(data, data_size);
            delete[] data;
        });

        if (posted)
        {
            // ownership of data was passed to the lambda
            mHasDataOwnership = false;
        }
        else
        {
            // mesh thread dies later than event queue, so this is normal
            LL_INFOS_ONCE(LOG_MESH) << "Failed to post work into mMeshThreadPool" << LL_ENDL;
            processLod(data, data_size);
        }
    }
    else
    {
        LL_WARNS(LOG_MESH) << "Error during mesh LOD processing.  ID:  " << mMeshParams.getSculptID()
                           << ", Unknown reason.  Not retrying."
                           << " LOD: " << mLOD
                           << " Data size: " << data_size
                           << LL_ENDL;
        LLMutexLock lock(gMeshRepo.mThread->mLoadedMutex);
        gMeshRepo.mThread->mUnavailableQ.emplace_back(mMeshParams, mLOD, mStats);
    }
}

LLMeshSkinInfoHandler::~LLMeshSkinInfoHandler()
{
    if (!mProcessed && !LLApp::isExiting() && gMeshRepo.mThread && !gMeshRepo.mThread->isShuttingDown())
    {
        LL_WARNS(LOG_MESH) << "Mesh skin fetch canceled unexpectedly." << LL_ENDL;
        if (mStats.canRetry())
        {
            mStats.updateTime();
            gMeshRepo.mThread->retrySkin(mMeshID, mStats);
        }
        else
        {
            gMeshRepo.mThread->failSkin(mMeshID, mStats, true);
        }
    }
    LLMeshRepoThread::decActiveSkinRequests();
}

void LLMeshSkinInfoHandler::processFailure(LLCore::HttpStatus status)
{
    RequestStats retry_stats;
    if (retryStats(status, retry_stats))
    {
        LL_INFOS(LOG_MESH) << "Error during mesh skin info handling.  ID:  " << mMeshID
                           << ", Reason:  " << status.toString()
                           << " (" << status.toTerseString() << ").  Retrying."
                           << LL_ENDL;

        gMeshRepo.mThread->retrySkin(mMeshID, retry_stats);
        return;
    }

    LL_WARNS(LOG_MESH) << "Error during mesh skin info handling.  ID:  " << mMeshID
                       << ", Reason:  " << status.toString()
                       << " (" << status.toTerseString() << ").  Not retrying."
                       << LL_ENDL;
    gMeshRepo.mThread->failSkin(mMeshID, mStats, isTransientFailure(status));
}

void LLMeshSkinInfoHandler::processSkin(U8* data, S32 data_size)
{
    if (gMeshRepo.mThread->skinInfoReceived(mMeshID, data, data_size, mStats.mDemand))
    {
        gMeshRepo.mThread->cacheMeshPart(mMeshID, mesh_cache::skin, mOffset, mRequestedBytes, data, data_size);
    }
    else
    {
        LL_WARNS(LOG_MESH) << "Error during mesh skin info processing.  ID:  " << mMeshID
            << ", Unknown reason.  Not retrying."
            << LL_ENDL;
        gMeshRepo.mThread->failSkin(mMeshID, mStats, false);
    }
}

void LLMeshSkinInfoHandler::processData(LLCore::BufferArray * /* body */, S32 /* body_offset */,
                                        U8 * data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    if (!contains_skin(data, data_size, 0, mRequestedBytes))
    {
        // The range starts at the right byte but ends too soon. Use the same
        // transport retry policy as a non-overlapping Content-Range.
        processFailure(LLCore::HttpStatus(LLCore::HttpStatus::LLCORE, LLCore::HE_INV_CONTENT_RANGE_HDR));
        ++LLMeshRepository::sHTTPErrorCount;
        return;
    }
    if (!MESH_SKIN_INFO_PROCESS_FAILED)
    {
        data_size = static_cast<S32>(mRequestedBytes);
        LLMeshHandlerBase::ptr_t shrd_handler = shared_from_this();
        bool posted = gMeshRepo.mThread->mMeshThreadPool->getQueue().post(
            [shrd_handler, data, data_size]
            ()
        {
            if (gMeshRepo.mThread->isShuttingDown())
            {
                delete[] data;
                return;
            }
            LLMeshSkinInfoHandler* handler = (LLMeshSkinInfoHandler*)shrd_handler.get();
            handler->processSkin(data, data_size);
            delete[] data;
        });

        if (posted)
        {
            // ownership of data was passed to the lambda
            mHasDataOwnership = false;
        }
        else
        {
            // mesh thread dies later than event queue, so this is normal
            LL_INFOS_ONCE(LOG_MESH) << "Failed to post work into mMeshThreadPool" << LL_ENDL;
            processSkin(data, data_size);
        }
    }
    else
    {
        LL_WARNS(LOG_MESH) << "Error during mesh skin info processing.  ID:  " << mMeshID
                           << ", Unknown reason.  Not retrying."
                           << LL_ENDL;
        LLMutexLock lock(gMeshRepo.mThread->mLoadedMutex);
        gMeshRepo.mThread->mSkinUnavailableQ.emplace_back(mMeshID, mStats);
    }
}

LLMeshDecompositionHandler::~LLMeshDecompositionHandler()
{
    if (!mProcessed)
    {
        LL_WARNS(LOG_MESH) << "deleting unprocessed request handler (may be ok on exit)" << LL_ENDL;
    }
}

void LLMeshDecompositionHandler::processFailure(LLCore::HttpStatus status)
{
    LL_INFOS(LOG_MESH) << "Error during mesh decomposition handling.  ID:  " << mMeshID
                       << ", Reason:  " << status.toString()
                       << " (" << status.toTerseString() << ")."
                       << LL_ENDL;
    // the request is over: askFailed asks again (transient failure) or gives up, with the one warning
    gMeshRepo.mThread->askFailed(mMeshID, false, !isTransientFailure(status));
}

void LLMeshDecompositionHandler::processData(LLCore::BufferArray * /* body */, S32 /* body_offset */,
                                             U8 * data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    if ((!MESH_DECOMP_PROCESS_FAILED)
        && ((data != NULL) == (data_size > 0)) // if we have data but no size or have size but no data, something is wrong
        && gMeshRepo.mThread->decompositionReceived(mMeshID, data, data_size))
    {
        gMeshRepo.mThread->cacheMeshPart(mMeshID, mesh_cache::convex, mOffset, mRequestedBytes, data, data_size);
    }
    else
    {
        LL_INFOS(LOG_MESH) << "Error during mesh decomposition processing.  ID:  " << mMeshID
                           << ", the data can not be used."
                           << LL_ENDL;
        gMeshRepo.mThread->askFailed(mMeshID, false, true);
    }
}

LLMeshPhysicsShapeHandler::~LLMeshPhysicsShapeHandler()
{
    if (!mProcessed)
    {
        LL_WARNS(LOG_MESH) << "deleting unprocessed request handler (may be ok on exit)" << LL_ENDL;
    }
}

void LLMeshPhysicsShapeHandler::processFailure(LLCore::HttpStatus status)
{
    LL_INFOS(LOG_MESH) << "Error during mesh physics shape handling.  ID:  " << mMeshID
                       << ", Reason:  " << status.toString()
                       << " (" << status.toTerseString() << ")."
                       << LL_ENDL;
    // the request is over: askFailed asks again (transient failure) or gives up, with the one warning
    gMeshRepo.mThread->askFailed(mMeshID, true, !isTransientFailure(status));
}

void LLMeshPhysicsShapeHandler::processData(LLCore::BufferArray * /* body */, S32 /* body_offset */,
                                            U8 * data, S32 data_size)
{
    LL_PROFILE_ZONE_SCOPED;
    if ((!MESH_PHYS_SHAPE_PROCESS_FAILED)
        && ((data != NULL) == (data_size > 0)) // if we have data but no size or have size but no data, something is wrong
        && gMeshRepo.mThread->physicsShapeReceived(mMeshID, data, data_size) == MESH_OK)
    {
        gMeshRepo.mThread->cacheMeshPart(mMeshID, mesh_cache::physics, mOffset, mRequestedBytes, data, data_size);
    }
    else
    {
        LL_INFOS(LOG_MESH) << "Error during mesh physics shape processing.  ID:  " << mMeshID
                           << ", the data can not be used."
                           << LL_ENDL;
        gMeshRepo.mThread->askFailed(mMeshID, true, true);
    }
}

LLMeshRepository::LLMeshRepository()
: mMeshMutex(NULL),
  mDecompThread(NULL),
  mMeshThreadCount(0),
  mLegacyGetMeshVersion(0), // <FS:Ansariel> [UDP Assets]
  mThread(NULL)
{
    mSkinInfoCullTimer.resetWithExpiry(10.f);
}

void LLMeshRepository::init()
{
    mMeshMutex = new LLMutex();

    LLConvexDecomposition::getInstance()->initSystem();

    if (!LLConvexDecomposition::isFunctional())
    {
        LL_INFOS(LOG_MESH) << "Using STUB for LLConvexDecomposition" << LL_ENDL;
    }

    mDecompThread = new LLPhysicsDecomp();
    mDecompThread->start();

    while (!mDecompThread->mInited)
    { //wait for physics decomp thread to init
        apr_sleep(100);
    }

    metrics_teleport_started_signal = LLViewerMessage::getInstance()->setTeleportStartedCallback(teleport_started);

    mThread = new LLMeshRepoThread();
    mThread->start();
}

void LLMeshRepository::shutdown()
{
    LL_INFOS(LOG_MESH) << "Shutting down mesh repository." << LL_ENDL;
    llassert(mThread != NULL);

    metrics_teleport_started_signal.disconnect();

    for (U32 i = 0; i < mUploads.size(); ++i)
    {
        LL_INFOS(LOG_MESH) << "Discard the pending mesh uploads." << LL_ENDL;
        mUploads[i]->discard() ; //discard the uploading requests.
    }

    mThread->cleanup();

    while (!mThread->isStopped())
    {
        apr_sleep(10);
    }
    delete mThread;
    mThread = NULL;
    for (auto& lod : mLoadingMeshes) lod.clear();
    mLoadingSkins.clear();
    mPendingRequests.clear();
    sLODPending = 0;
    sLODProcessing = 0;
    mSkinInFlight.clear();

    for (U32 i = 0; i < mUploads.size(); ++i)
    {
        LL_INFOS(LOG_MESH) << "Waiting for pending mesh upload " << (i + 1) << "/" << mUploads.size() << LL_ENDL;
        while (!mUploads[i]->isStopped())
        {
            apr_sleep(10);
        }
        delete mUploads[i];
    }

    mUploads.clear();

    delete mMeshMutex;
    mMeshMutex = NULL;

    LL_INFOS(LOG_MESH) << "Shutting down decomposition system." << LL_ENDL;

    if (mDecompThread)
    {
        mDecompThread->shutdown();
        delete mDecompThread;
        mDecompThread = NULL;
    }

    LLConvexDecomposition::quitSystem();
}

//called in the main thread.
S32 LLMeshRepository::update()
{
    // Conditionally log a mesh metrics event
    metricsUpdate();

    if(mUploadWaitList.empty())
    {
        return 0 ;
    }

    auto size = mUploadWaitList.size() ;
    for (size_t i = 0; i < size; ++i)
    {
        mUploads.push_back(mUploadWaitList[i]);
        mUploadWaitList[i]->preStart() ;
        mUploadWaitList[i]->start() ;
    }
    mUploadWaitList.clear() ;

    return static_cast<S32>(size);
}

void LLMeshRepository::unregisterMesh(LLVOVolume* vobj, const LLVolumeParams& mesh_params, S32 detail)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME;

    llassert((mesh_params.getSculptType() & LL_SCULPT_TYPE_MASK) == LL_SCULPT_TYPE_MESH);
    llassert(mesh_params.getSculptID().notNull());
    LLMutexLock lock(mMeshMutex);
    auto& lod = mLoadingMeshes[detail];
    auto param_iter = lod.find(mesh_params.getSculptID());
    if (param_iter != lod.end())
    {
        auto& data = param_iter->second;
        if (!data.removeVolume(vobj)) return;
        if (data.matchesOrientation(mesh_params))
        {
            llassert(data.mMatching);
            --data.mMatching;
            // A different orientation can join before the last matching
            // object leaves. Its lifetime must not inherit the old failure.
            if (!data.mMatching && !data.mVolumes.empty() && data.mIssued == data.mDemand)
            {
                data.mDemand = ++mLastDemand;
            }
        }
        if (!data.mIssued && data.mVolumes.empty()) lod.erase(param_iter);
        else if (data.mIssued && !data.mMatching && mThread) mThread->mWake.signal();
    }
}

void LLMeshRepository::unregisterSkinInfo(const LLUUID& mesh_id, LLVOVolume* vobj)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME;

    llassert(mesh_id.notNull());
    // the repo thread adds entries to mLoadingSkins (headerReceived) under this mutex
    LLMutexLock lock(mMeshMutex);
    auto skin_pair_iter = mLoadingSkins.find(mesh_id);
    if (skin_pair_iter != mLoadingSkins.end())
    {
        skin_pair_iter->second.removeVolume(vobj);
        if (skin_pair_iter->second.mVolumes.empty())
        {
            mLoadingSkins.erase(skin_pair_iter);
            if (mThread)
            {
                mThread->mWake.signal();
            }
        }
    }
}

// Lots of dead objects make expensive calls to
// LLMeshRepository::unregisterMesh which may delay shutdown. Avoid this by
// preemptively unregistering all meshes.
// We can also do this safely if all objects are confirmed dead for some other
// reason.
void LLMeshRepository::unregisterAllMeshes()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME;

    // The size of mLoadingMeshes and mLoadingSkins may be large and thus
    // expensive to iterate over in LLVOVolume::~LLVOVolume.
    // This is unnecessary during shutdown, so we ignore the referenced objects in the
    // least expensive way which is still safe: by clearing these containers.
    // Clear now and not in LLMeshRepository::shutdown because
    // LLMeshRepository::notifyLoadedMeshes could (depending on invocation
    // order) reference a pointer to an object after it has been deleted.
    LLMutexLock lock(mMeshMutex);
    for (auto& lod : mLoadingMeshes)
    {
        lod.clear();
    }
    mLoadingSkins.clear();
}

// Thread: main.  A trigger for a worn mesh (LOD going up, camera focus on the wearer, teleport, worn again, Reset
// Mesh LOD): what of its mesh was given up after transient failures has its "unavailable" mark forgotten and is asked
// for once, if this object wants it and does not have it.  A request still running for it takes the volume over
// (mLoadingMeshes, mLoadingSkins), so this starts no second chain.  An answer that was final is not in the record
// and so is not asked again here (a skin is by Reset Mesh LOD, see LLVOAvatar::retryGivenUpMeshes).
void LLMeshRepository::retryGivenUp(LLVOVolume* vobj)
{
    if (!mThread || !vobj || !vobj->isMesh() || !vobj->getVolume())
    {
        return;
    }
    const LLUUID mesh_id = vobj->getVolume()->getParams().getSculptID();
    const U8 record = mThread->restartGivenUp(mesh_id);
    if (!LLMeshRetry::wantsNewAsk(record))
    {
        return;
    }

    const LLVolumeParams params = vobj->getVolume()->getParams();
    const S32 wanted_lod = getActualMeshLOD(params, vobj->getLOD());
    for (S32 lod = 0; lod < LLVolumeLODGroup::NUM_LODS; ++lod)
    {
        if (!(record & LLMeshRetry::gaveUpLod(lod)))
        {
            continue;
        }
        LLVolume* sys_volume = LLPrimitive::getVolumeManager()->refVolume(params, lod);
        sys_volume->setMeshAssetUnavaliable(false);
        if (lod == wanted_lod && !sys_volume->isMeshAssetLoaded())
        {
            loadMesh(vobj, params, lod);
        }
        LLPrimitive::getVolumeManager()->unrefVolume(sys_volume);
    }

    // a header that says there is no skin is final
    if ((record & LLMeshRetry::GAVE_UP_SKIN) && !vobj->getSkinInfo() && (!hasHeader(mesh_id) || hasSkinInfo(mesh_id)))
    {
        vobj->retrySkinInfo();
    }
}

S32 LLMeshRepository::loadMesh(LLVOVolume* vobj, const LLVolumeParams& mesh_params, S32 new_lod, S32 last_lod)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK; //LL_LL_RECORD_BLOCK_TIME(FTM_MESH_FETCH);

    // Manage time-to-load metrics for mesh download operations.
    metricsProgress(1);

    if (new_lod < 0 || new_lod >= LLVolumeLODGroup::NUM_LODS)
    {
        return new_lod;
    }

    // The plain shape shown for a mesh that does not exist has no mesh to ask for (LLVOVolume::getLODTriangleCount asks
    // for it), and LLVOVolume::unregisterOldMeshAndSkin would not take the object off the list again.
    if (!mesh_params.isMeshSculpt())
    {
        return new_lod;
    }

    {
        LLMutexLock lock(mMeshMutex);
        //add volume to list of loading meshes
        const auto& mesh_id = mesh_params.getSculptID();
        mesh_load_map::iterator iter = mLoadingMeshes[new_lod].find(mesh_id);
        if (iter != mLoadingMeshes[new_lod].end())
        { //request pending for this mesh, append volume id to list
            auto& data = iter->second;
            if (!data.mVolumes.contains(vobj))
            {
                // A dead object can remain registered until its destructor.
                // With no live subscriber, a replacement can use the issued
                // result but must not inherit the previous demand's failure.
                if (data.mIssued && !data.mVolumes.first(
                    [&](const LLVOVolume* other) { return wants_mesh(other, mesh_id); }))
                {
                    data.mVolumes.clear();
                    data.mDemand = ++mLastDemand;
                    data.mMatching = 0;
                }
                data.addVolume(vobj);
                if (data.matchesOrientation(mesh_params)) ++data.mMatching;
            }
        }
        else
        {
            //first request for this mesh
            std::shared_ptr<PendingRequestBase> request = std::make_shared<PendingRequestLOD>(mesh_params, new_lod);
            mPendingRequests.emplace_back(request);
            auto& data = mLoadingMeshes[new_lod][mesh_id];
            data.mOrientation = mesh_params.getSculptType() & LL_SCULPT_FLAG_MASK;
            data.mMatching = 1;
            data.initData(vobj, request, ++mLastDemand);
            LLMeshRepository::sLODPending++;
        }
    }

    //do a quick search to see if we can't display something while we wait for this mesh to load
    LLVolume* volume = vobj->getVolume();

    if (volume)
    {
        LLVolumeParams params = volume->getParams();

        LLVolumeLODGroup* group = LLPrimitive::getVolumeManager()->getGroup(params);

        if (group)
        {
            //first, see if last_lod is available (don't transition down to avoid funny popping a la SH-641)
            if (last_lod >= 0)
            {
                LLVolume* lod = group->refLOD(last_lod);
                if (lod && lod->isMeshAssetLoaded() && lod->getNumVolumeFaces() > 0)
                {
                    group->derefLOD(lod);
                    return last_lod;
                }
                group->derefLOD(lod);
            }

            //next, see what the next lowest LOD available might be
            for (S32 i = new_lod -1; i >= 0; --i)
            {
                LLVolume* lod = group->refLOD(i);
                if (lod && lod->isMeshAssetLoaded() && lod->getNumVolumeFaces() > 0)
                {
                    group->derefLOD(lod);
                    return i;
                }

                group->derefLOD(lod);
            }

            //no lower LOD is a available, is a higher lod available?
            for (S32 i = new_lod+1; i < LLVolumeLODGroup::NUM_LODS; ++i)
            {
                LLVolume* lod = group->refLOD(i);
                if (lod && lod->isMeshAssetLoaded() && lod->getNumVolumeFaces() > 0)
                {
                    group->derefLOD(lod);
                    return i;
                }

                group->derefLOD(lod);
            }
        }
    }

    return new_lod;
}

void LLMeshRepository::notifyLoadedMeshes()
{ //called from main thread
    LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK; //LL_RECORD_BLOCK_TIME(FTM_MESH_FETCH);

    // <FS:Ansariel> [UDP Assets]
    //// GetMesh2 operation with keepalives, etc.  With pipelining,
    //// we'll increase this.  See llappcorehttp and llcorehttp for
    //// discussion on connection strategies.
    //LLAppCoreHttp & app_core_http(LLAppViewer::instance()->getAppCoreHttp());
    //S32 scale(app_core_http.isPipelined(LLAppCoreHttp::AP_MESH2)
    //          ? (2 * LLAppCoreHttp::PIPELINING_DEPTH)
    //          : 5);

    //static LLCachedControl<U32> mesh2_max_req(gSavedSettings, "Mesh2MaxConcurrentRequests");
    //LLMeshRepoThread::sMaxConcurrentRequests = mesh2_max_req;
    //LLMeshRepoThread::sRequestHighWater = llclamp(scale * S32(LLMeshRepoThread::sMaxConcurrentRequests),
    //                                              REQUEST2_HIGH_WATER_MIN,
    //                                              REQUEST2_HIGH_WATER_MAX);
    //LLMeshRepoThread::sRequestLowWater = llclamp(LLMeshRepoThread::sRequestHighWater / 2,
    //                                             REQUEST2_LOW_WATER_MIN,
    //                                             REQUEST2_LOW_WATER_MAX);

    if (mLegacyGetMeshVersion == 1)
    {
        // Legacy GetMesh operation with high connection concurrency
        static LLCachedControl<U32> meshMaxConcurrentRequests(gSavedSettings, "MeshMaxConcurrentRequests");
        if (meshMaxConcurrentRequests() > MESH_CONCURRENT_REQUEST_LIMIT)
        {
            U32 mesh_max_concurrent_requests_default = gSavedSettings.getControl("MeshMaxConcurrentRequests")->getDefault().asInteger();
            LLSD args;
            args["VALUE"] = llformat("%d", meshMaxConcurrentRequests());
            args["MAX"] = llformat("%d", MESH_CONCURRENT_REQUEST_LIMIT);
            args["DEFAULT"] = llformat("%d", mesh_max_concurrent_requests_default);
            args["DEBUGNAME"] = "MeshMaxConccurrentRequests";
            LLNotificationsUtil::add("MeshMaxConcurrentReqTooHigh", args);
            gSavedSettings.setU32("MeshMaxConcurrentRequests", mesh_max_concurrent_requests_default);
        }
        const U32 max_requests = meshMaxConcurrentRequests();
        const S32 high_water = llclamp(2 * S32(max_requests),
                                       REQUEST_HIGH_WATER_MIN,
                                       REQUEST_HIGH_WATER_MAX);
        LLMeshRepoThread::sRequestHighWater.store(high_water, std::memory_order_relaxed);
        LLMeshRepoThread::sRequestLowWater.store(llclamp(high_water / 2,
                                                         REQUEST_LOW_WATER_MIN,
                                                         REQUEST_LOW_WATER_MAX), std::memory_order_relaxed);
    }
    else
    {
        // GetMesh2 operation with keepalives, etc.  With pipelining,
        // we'll increase this.  See llappcorehttp and llcorehttp for
        // discussion on connection strategies.
        LLAppCoreHttp & app_core_http(LLAppViewer::instance()->getAppCoreHttp());
        S32 scale(app_core_http.isPipelined(LLAppCoreHttp::AP_MESH2)
                  ? (2 * LLAppCoreHttp::PIPELINING_DEPTH)
                  : 5);

        static LLCachedControl<U32> mesh2MaxConcurrentRequests(gSavedSettings, "Mesh2MaxConcurrentRequests");
        if (mesh2MaxConcurrentRequests() > MESH2_CONCURRENT_REQUEST_LIMIT)
        {
            U32 mesh2_max_concurrent_requests_default = gSavedSettings.getControl("Mesh2MaxConcurrentRequests")->getDefault().asInteger();
            LLSD args;
            args["VALUE"] = llformat("%d", mesh2MaxConcurrentRequests());
            args["MAX"] = llformat("%d", MESH2_CONCURRENT_REQUEST_LIMIT);
            args["DEFAULT"] = llformat("%d", mesh2_max_concurrent_requests_default);
            args["DEBUGNAME"] = "Mesh2MaxConccurrentRequests";
            LLNotificationsUtil::add("MeshMaxConcurrentReqTooHigh", args);
            gSavedSettings.setU32("Mesh2MaxConcurrentRequests", mesh2_max_concurrent_requests_default);
        }
        const U32 max_requests = mesh2MaxConcurrentRequests();
        const S32 high_water = llclamp(scale * S32(max_requests),
                                       REQUEST2_HIGH_WATER_MIN,
                                       REQUEST2_HIGH_WATER_MAX);
        LLMeshRepoThread::sRequestHighWater.store(high_water, std::memory_order_relaxed);
        LLMeshRepoThread::sRequestLowWater.store(llclamp(high_water / 2,
                                                         REQUEST2_LOW_WATER_MIN,
                                                         REQUEST2_LOW_WATER_MAX), std::memory_order_relaxed);
    }
    // </FS:Ansariel> [UDP Assets]

    //clean up completed upload threads
    for (std::vector<LLMeshUploadThread*>::iterator iter = mUploads.begin(); iter != mUploads.end(); )
    {
        LLMeshUploadThread* thread = *iter;

        if (thread->isStopped() && thread->finished())
        {
            iter = mUploads.erase(iter);
            delete thread;
        }
        else
        {
            ++iter;
        }
    }

    //update inventory
    if (!mInventoryQ.empty())
    {
        LLMutexLock lock(mMeshMutex);
        while (!mInventoryQ.empty())
        {
            inventory_data& data = mInventoryQ.front();

            LLAssetType::EType asset_type = LLAssetType::lookup(data.mPostData["asset_type"].asString());
            LLInventoryType::EType inventory_type = LLInventoryType::lookup(data.mPostData["inventory_type"].asString());

            // Handle addition of texture, if any.
            if ( data.mResponse.has("new_texture_folder_id") )
            {
                const LLUUID& new_folder_id = data.mResponse["new_texture_folder_id"].asUUID();

                if ( new_folder_id.notNull() )
                {
                    LLUUID parent_id = gInventory.findUserDefinedCategoryUUIDForType(LLFolderType::FT_TEXTURE);

                    std::string name;
                    // Check if the server built a different name for the texture folder
                    if ( data.mResponse.has("new_texture_folder_name") )
                    {
                        name = data.mResponse["new_texture_folder_name"].asString();
                    }
                    else
                    {
                        name = data.mPostData["name"].asString();
                    }

                    // Add the category to the internal representation
                    LLPointer<LLViewerInventoryCategory> cat =
                        new LLViewerInventoryCategory(new_folder_id, parent_id,
                            LLFolderType::FT_NONE, name, gAgent.getID());
                    cat->setVersion(LLViewerInventoryCategory::VERSION_UNKNOWN);

                    LLInventoryModel::LLCategoryUpdate update(cat->getParentUUID(), 1);
                    gInventory.accountForUpdate(update);
                    gInventory.updateCategory(cat);
                }
            }

            on_new_single_inventory_upload_complete(
                asset_type,
                inventory_type,
                data.mPostData["asset_type"].asString(),
                data.mPostData["folder_id"].asUUID(),
                data.mPostData["name"],
                data.mPostData["description"],
                data.mResponse,
                data.mResponse["upload_price"]);
            //}

            mInventoryQ.pop();
        }
    }

    //call completed callbacks on finished decompositions
    mDecompThread->notifyCompleted();

    if (mSkinInfoCullTimer.checkExpirationAndReset(10.f))
    {
        //// Clean up dead skin info
        //U64Bytes skinbytes(0);
        for (auto iter = mSkinMap.begin(), ender = mSkinMap.end(); iter != ender;)
        {
            auto copy_iter = iter++;
            LLUUID id = copy_iter->first;

            //skinbytes += U64Bytes(sizeof(LLMeshSkinInfo));
            //skinbytes += U64Bytes(copy_iter->second->mJointNames.size() * sizeof(std::string));
            //skinbytes += U64Bytes(copy_iter->second->mJointNums.size() * sizeof(S32));
            //skinbytes += U64Bytes(copy_iter->second->mJointNames.size() * sizeof(LLMatrix4a));
            //skinbytes += U64Bytes(copy_iter->second->mJointNames.size() * sizeof(LLMatrix4));

            if (copy_iter->second->getNumRefs() == 1)
            {
                mSkinMap.erase(copy_iter);

                // erase from background thread, only what was removed here
                mThread->mWorkQueue.post([=, this]()
                    {
                        LLMutexLock skin_lock(mThread->mSkinMapMutex);
                        mThread->mSkinMap.erase(id);
                    });
            }
        }
        //LL_INFOS() << "Skin info cache elements:" << mSkinMap.size() << " Memory: " << U64Kilobytes(skinbytes) << LL_ENDL;
    }

    // Before the locks below: they may be busy, and the objects told of their meshes may ask for others.
    mThread->notifyLoadedMeshes();

    // For major operations, attempt to get the required locks
    // without blocking and punt if they're not available.  The
    // longest run of holdoffs is kept in sMaxLockHoldoffs just
    // to collect the data.  In testing, I've never seen a value
    // greater than 2 (written to log on exit).
    {
        LLMutexTrylock lock1(mMeshMutex);
        LLMutexTrylock lock2(mThread->mMutex);
        LLMutexTrylock lock3(mThread->mHeaderMutex);
        LLMutexTrylock lock4(mThread->mPendingMutex);

        static U32 hold_offs(0);
        if (! lock1.isLocked() || ! lock2.isLocked() || ! lock3.isLocked() || ! lock4.isLocked())
        {
            // If we can't get the locks, skip and pick this up later.
            // Eventually thread queue will be free enough
            ++hold_offs;
            sMaxLockHoldoffs = llmax(sMaxLockHoldoffs, hold_offs);
            if (hold_offs > 4)
            {
                LL_WARNS_ONCE() << "High mesh thread holdoff" << LL_ENDL;
            }
            mThread->mWake.signal();
            return;
        }
        hold_offs = 0;

        if (LLViewerRegion* region = gAgent.getRegion(); region && region->capabilitiesReceived())
        {
            // Update capability urls.  Refreshed when the capability strings differ from the ones the repo thread
            // holds (mMutex is held here), not when the region name differs: a region that is entered again, or
            // whose capabilities change, with the same name must not leave the thread on old addresses.
            // <FS:Ansariel> [UDP Assets]
            const bool use_v1(gSavedSettings.getBOOL("MeshUseGetMesh1"));
            const std::string mesh_cap(region->getViewerAssetUrl());
            const std::string legacy_mesh1_cap(region->getCapability("GetMesh"));
            const std::string legacy_mesh2_cap(region->getCapability("GetMesh2"));
            const int version = ((mesh_cap.empty() && legacy_mesh2_cap.empty()) || use_v1) ? 1 : (!mesh_cap.empty() ? 0 : 2);
            if (version != mThread->mLegacyGetMeshVersion
                || mesh_cap != mThread->mGetMeshCapability
                || legacy_mesh1_cap != mThread->mLegacyGetMeshCapability
                || legacy_mesh2_cap != mThread->mLegacyGetMesh2Capability)
            {
                mLegacyGetMeshVersion = version;
                mThread->setGetMeshCap(mesh_cap, legacy_mesh1_cap, legacy_mesh2_cap, mLegacyGetMeshVersion);
                LL_DEBUGS(LOG_MESH) << "Retrieving caps for region '" << region->getName()
                                    << "', ViewerAsset cap:  " << mesh_cap
                                    << ", GetMesh2 cap:  " << legacy_mesh2_cap
                                    << ", GetMesh cap:  " << legacy_mesh1_cap
                                    << ", using version:  " << mLegacyGetMeshVersion
                                    << LL_ENDL;
            }
            // </FS:Ansariel> [UDP Assets]
        }

        //popup queued error messages from background threads
        while (!mUploadErrorQ.empty())
        {
            LLSD substitutions(mUploadErrorQ.front());
            if (substitutions.has("DETAILS"))
            {
                LLNotificationsUtil::add("MeshUploadErrorDetails", substitutions);
            }
            else
            {
                LLNotificationsUtil::add("MeshUploadError", substitutions);
            }
            mUploadErrorQ.pop();
        }

        // mPendingRequests go into queues, queues go into active http requests.
        // Checking sRequestHighWater to keep queues at least somewhat populated
        // for faster transition into http
        S32 active_count = LLMeshRepoThread::sActiveHeaderRequests + LLMeshRepoThread::sActiveLODRequests + LLMeshRepoThread::sActiveSkinRequests;
        // the queues of requests the repo thread has not started yet (mMutex is held here)
        // Those waiting out a back-off (or for a header that does) hold no HTTP slot, for up to a minute and more: they
        // do not count, or a few failing meshes would hold back every other one.  Per queue: a count may be a pass old.
        active_count += llmax(0, (S32)mThread->mLODReqQ.size() - mThread->mWaitingLODs);
        active_count += llmax(0, (S32)mThread->mHeaderReqQ.size() - mThread->mWaitingHeaders);
        active_count += llmax(0, (S32)mThread->mSkinRequests.size() - mThread->mWaitingSkins);
        // what has arrived and waits for its turn counts too: while the viewer is behind, less is asked for
        active_count += (S32)mThread->mStream.size();
        const S32 request_high_water = LLMeshRepoThread::sRequestHighWater.load(std::memory_order_relaxed);
        if (active_count < request_high_water)
        {
            // Nothing waits any more for a request without tracked data (its waiting volumes were all unregistered): do
            // not forward it and do not spend a slot on it.
            std::erase_if(mPendingRequests, [](const std::shared_ptr<PendingRequestBase>& req_p)
                {
                    if (req_p->hasTrackedData())
                    {
                        return false;
                    }
                    if (req_p->getRequestType() == MESH_REQUEST_LOD)
                    {
                        LLMeshRepository::sLODPending--;
                    }
                    return true;
                });

            const auto push_end = mPendingRequests.begin()
                + llmin((size_t)(request_high_water - active_count), mPendingRequests.size());
            if (push_end != mPendingRequests.end())
            {
                LL_PROFILE_ZONE_NAMED("Mesh score update");
                // More requests than the high-water limit allows so
                // sort and forward the most important.

                // update "score" for pending requests
                for (std::shared_ptr<PendingRequestBase>& req_p : mPendingRequests)
                {
                    req_p->checkScore();
                }

                //sort by "score"
                std::partial_sort(mPendingRequests.begin(), push_end,
                                  mPendingRequests.end(), PendingRequestBase::CompareScoreGreater());
            }
            for (auto iter = mPendingRequests.begin(); iter != push_end; ++iter)
            {
                const std::shared_ptr<PendingRequestBase>& req_p = *iter;
                switch (req_p->getRequestType())
                {
                case MESH_REQUEST_LOD:
                    {
                        PendingRequestLOD* lod = (PendingRequestLOD*)req_p.get();
                        const MeshDemand demand = lod->markIssued();
                        if (demand) mThread->loadMeshLOD(lod->mMeshParams, lod->mLOD, demand);
                        else mLoadingMeshes[lod->mLOD].erase(lod->getId());
                        LLMeshRepository::sLODPending--;
                        break;
                    }
                case MESH_REQUEST_SKIN:
                    {
                        PendingRequestUUID* skin = (PendingRequestUUID*)req_p.get();
                        mThread->loadMeshSkinInfo(skin->getId(), skin->demand());
                        break;
                    }

                default:
                    LL_ERRS() << "Unknown request type in LLMeshRepository::notifyLoadedMeshes" << LL_ENDL;
                    break;
                }
            }
            mPendingRequests.erase(mPendingRequests.begin(), push_end);
        }

        //send decomposition requests
        while (!mPendingDecompositionRequests.empty())
        {
            mThread->loadMeshDecomposition(mPendingDecompositionRequests.front());
            mPendingDecompositionRequests.pop();
        }

        //send physics shapes decomposition requests
        while (!mPendingPhysicsShapeRequests.empty())
        {
            mThread->loadMeshPhysicsShape(mPendingPhysicsShapeRequests.front());
            mPendingPhysicsShapeRequests.pop();
        }
    }

    mThread->mWake.signal();
}

// The volumes that wait for a request which is answered now; the request is over with this. The pointers keep the
// volumes, and the entry is gone before the first of them is told: it may ask for a mesh or a skin at once, the same
// one included.
static std::vector<LLPointer<LLVOVolume>> end_request(std::unordered_map<LLUUID, MeshLoadData>& requests,
                                                      std::unordered_map<LLUUID, MeshLoadData>::iterator iter)
{
    std::vector<LLPointer<LLVOVolume>> volumes;
    volumes.reserve(iter->second.mVolumes.size());
    iter->second.mVolumes.each([&](LLVOVolume* object) { volumes.emplace_back(object); });
    requests.erase(iter);
    return volumes;
}

// Main thread. Publish once to each destination before a callback can change
// the group or remove another subscriber. The original wearer may have left.
static bool publish_geometry(LLMeshRepository::mesh_load_map& waiting,
                             LLMeshRepository::mesh_load_map::iterator entry,
                             LLVolume* decoded, S32 detail, S32 selected, MeshSkinBatch* batch = nullptr)
{
    struct Recipient
    {
        LLPointer<LLVOVolume> object;
        LLPointer<LLVolume> displayed;
    };
    const LLUUID id = entry->first;
    // Keep an ordinary crowd's callback snapshot local. Larger groups grow
    // normally, and nested deliveries never share writable scratch storage.
    boost::container::small_vector<Recipient, 128> recipients;
    recipients.reserve(entry->second.mVolumes.size());
    std::vector<LLPointer<LLVOVolume>> other_orientations;
    std::map<LLVolumeParams, bool> lookups;
    const auto flags = decoded ? decoded->getParams().getSculptType() & LL_SCULPT_FLAG_MASK : 0;
    entry->second.mVolumes.each([&](LLVOVolume* object)
    {
        if (object->isDead()) return;
        LLVolume* displayed = object->getVolume();
        if (!displayed) return;
        // Most subscribers point to a volume we have already bound in this
        // pass. Its storage identity includes the authored LOD and orientation.
        if (decoded && displayed->sharesMeshFaces(decoded))
        {
            recipients.emplace_back(object, displayed);
            return;
        }
        const auto& params = displayed->getParams();
        if (!params.isMeshSculpt() || params.getSculptID() != id) return;
        if (decoded && (params.getSculptType() & LL_SCULPT_FLAG_MASK) != flags)
        {
            // Unpacking bakes reflection, winding and normals into the arrays.
            other_orientations.emplace_back(object);
            return;
        }

        // A managed volume at the requested level already is the destination.
        // Look up a different LOD (including exact triangle queries) only once.
        const bool lookup = displayed->isUnique() ||
            LLVolumeLODGroup::getVolumeDetailFromScale(displayed->getDetail()) != detail;
        LLVolume* target = displayed;
        if (lookup)
        {
            auto [it, first] = lookups.try_emplace(params, false);
            if (!first)
            {
                if (it->second) recipients.emplace_back(object, displayed);
                return;
            }
            target = LLPrimitive::getVolumeManager()->refVolume(params, detail);
            if (!target) return;
            it->second = true;
        }

        if (decoded)
        {
            if (!target->sharesMeshFaces(decoded))
            {
                target->shareMeshFaces(decoded);
                target->setMeshAssetLoaded(true);
            }
        }
        else if (!target->isMeshAssetUnavaliable())
        {
            target->setMeshAssetUnavaliable(true);
        }
        if (lookup) LLPrimitive::getVolumeManager()->unrefVolume(target);
        recipients.emplace_back(object, displayed);
    });
    bool pair_all = false;
    boost::container::small_vector<U8, 128> paired;
    {
        LLMutexLock lock(gMeshRepo.mMeshMutex);
        waiting.erase(entry);
        if (batch)
        {
            const auto owner = gMeshRepo.mSkinInFlight.find(id);
            const auto subscribers = gMeshRepo.mLoadingSkins.find(id);
            if (owner != gMeshRepo.mSkinInFlight.end() && subscribers != gMeshRepo.mLoadingSkins.end() &&
                batch->hasSkin(id, owner->second))
            {
                const auto& volumes = subscribers->second.mVolumes;
                // Equal subscription lists need no per-object hash lookups.
                if (volumes.size() == recipients.size())
                {
                    size_t index = 0;
                    volumes.each([&](LLVOVolume* object)
                    {
                        if (recipients[index].object.get() == object) ++index;
                    });
                    pair_all = index == recipients.size();
                }
                if (!pair_all)
                {
                    paired.reserve(recipients.size());
                    for (const auto& recipient : recipients)
                        paired.push_back(volumes.contains(recipient.object.get()));
                }
            }
            else batch = nullptr;
        }
    }
    if (pair_all && batch->marked.empty()) batch->marked.reserve(recipients.size());

    // Rejoin the normal request queue once per distinct remaining orientation.
    // Register before callbacks so that detaches cancel that demand normally.
    for (LLVOVolume* object : other_orientations)
    {
        gMeshRepo.loadMesh(object, object->getVolume()->getParams(), detail);
    }
    for (size_t i = 0; i < recipients.size(); ++i)
    {
        auto& recipient = recipients[i];
        LLVOVolume* object = recipient.object;
        if (object->isDead()) continue;
        auto* current = object->getVolume();
        const auto& params = recipient.displayed->getParams();
        if (current != recipient.displayed.get() && (!current || current->getParams() != params)) continue;
        if (decoded)
        {
            if (gMeshRepo.mDeliveryLog.recording) ++gMeshRepo.mDeliveryLog.pass.callbacks;
            if (batch && (pair_all || paired[i]))
            {
                if (current != recipient.displayed.get()) recipient.displayed = current;
                batch->marked.emplace_back(std::move(recipient.object), std::move(recipient.displayed));
                object->markMeshLoaded();
            }
            else object->notifyMeshLoaded();
            continue;
        }

        // Only redirect a placeholder or a substitute whose displayed LOD
        // differs from the one selected by the new header.
        const S32 displayed = LLVolumeLODGroup::getVolumeDetailFromScale(current->getDetail());
        if ((displayed == detail && !current->isMeshAssetLoaded()) ||
            (selected >= 0 && selected != detail && selected != displayed && object->getLOD() == detail))
        {
            object->setVolume(params, detail);
        }
    }
    return !recipients.empty();
}

void LLMeshRepository::notifySkinInfoReceived(LLMeshSkinInfo* info, MeshDemand demand, MeshSkinBatch* batch)
{ //called from main thread
    std::vector<LLPointer<LLVOVolume>> volumes;
    {
        LLMutexLock lock(mMeshMutex);
        // A replacement may join a still-owned successful decode. Once a
        // different job owns the slot this result is no longer authoritative.
        auto owner = mSkinInFlight.find(info->mMeshID);
        if (owner == mSkinInFlight.end() || owner->second != demand) return;
        mSkinInFlight.erase(owner);
        skin_load_map::iterator iter = mLoadingSkins.find(info->mMeshID);
        if (iter != mLoadingSkins.end())
        {
            volumes = end_request(mLoadingSkins, iter);
        }
    }
    mSkinMap[info->mMeshID] = info;
    sCacheBytesSkins += info->sizeBytes();
    for (LLVOVolume* vobj : volumes)
    {
        if (wants_mesh(vobj, info->mMeshID))
        {
            if (mDeliveryLog.recording) ++mDeliveryLog.pass.skins;
            vobj->notifySkinInfoLoaded(info, batch && batch->take(vobj));
            // A worn mesh and its skin belong together (owner, 2026-12-26): when the skin comes after the mesh was
            // given up, the mesh is asked for again.  LLVOVolume::notifyMeshLoaded does the same for the skin.
            if (vobj->isAttachment() && vobj->getVolume() && !vobj->getVolume()->isMeshAssetLoaded() &&
                wants_mesh(vobj, info->mMeshID))
            {
                retryGivenUp(vobj);
            }
        }
    }
}

void LLMeshRepository::notifySkinInfoUnavailable(const LLUUID& mesh_id, MeshDemand demand, RequestStats::Failure failure)
{ //called from main thread
    std::vector<LLPointer<LLVOVolume>> volumes;
    {
        LLMutexLock lock(mMeshMutex);
        auto owner = mSkinInFlight.find(mesh_id);
        if (owner == mSkinInFlight.end() || owner->second != demand) return;
        mSkinInFlight.erase(owner);
        skin_load_map::iterator iter = mLoadingSkins.find(mesh_id);
        if (iter == mLoadingSkins.end()) return;
        if (iter->second.mDemand != demand)
        {
            if (mThread) mThread->mWake.signal();
            return;
        }
        volumes = end_request(mLoadingSkins, iter);
    }
    if (failure != RequestStats::Failure::Unrecorded)
    {
        mThread->noteLoadFailure(mesh_id, LLMeshRetry::GAVE_UP_SKIN, failure == RequestStats::Failure::Transient);
    }
    for (LLVOVolume* vobj : volumes)
    {
        // a failure must not take away a skin that is there
        if (wants_mesh(vobj, mesh_id) && !vobj->getSkinInfo())
        {
            vobj->notifySkinInfoUnavailable();
        }
    }
}

void LLMeshRepository::notifyDecompositionReceived(LLModel::Decomposition* decomp, bool physics_mesh)
{
    LLUUID decomp_id = decomp->mMeshID; // Copy to avoid invalidation in below deletion
    decomposition_map::iterator iter = mDecompositionMap.find(decomp_id);
    if (iter == mDecompositionMap.end())
    { //just insert decomp into map
        mDecompositionMap[decomp_id] = decomp;
        sCacheBytesDecomps += decomp->sizeBytes();
    }
    else
    { //merge decomp with existing entry
        sCacheBytesDecomps -= iter->second->sizeBytes();
        iter->second->merge(decomp);
        sCacheBytesDecomps += iter->second->sizeBytes();
        delete decomp;
    }

    if (physics_mesh)
    {
        mLoadingPhysicsShapes.erase(decomp_id);
    }
    else
    {
        mLoadingDecompositions.erase(decomp_id);
    }
}

void LLMeshRepository::notifyMeshLoaded(const LLVolumeParams& mesh_params, LLVolume* volume, S32 lod,
                                        MeshSkinBatch* batch)
{
    auto& waiting = mLoadingMeshes[lod];
    const auto entry = waiting.find(mesh_params.getSculptID());
    if (!volume || entry == waiting.end()) return;

    // Success for this immutable asset and level also serves new subscribers.
    const S32 detail = LLVolumeLODGroup::getVolumeDetailFromScale(volume->getDetail());
    if (publish_geometry(waiting, entry, volume, detail, detail, batch))
    {
        LLViewerStatsRecorder::instance().meshLoaded();
    }
}

void LLMeshRepository::notifyMeshUnavailable(const LLVolumeParams& mesh_params, S32 request_lod, S32 volume_lod,
                                             MeshDemand demand, RequestStats::Failure failure)
{
    auto& waiting = mLoadingMeshes[request_lod];
    const auto entry = waiting.find(mesh_params.getSculptID());
    if (entry == waiting.end()) return;

    auto& data = entry->second;
    if ((data.mIssued ? data.mIssued : data.mDemand) != demand) return;
    if (data.mDemand != demand)
    {
        // The last subscriber left after dispatch. Only a successful decode
        // could have served its replacement. Return one new request to the
        // normal priority queue, with the replacement's own retry lifetime.
        if (LLVOVolume* object = data.mVolumes.first(
                [&](const LLVOVolume* other) { return wants_mesh(other, entry->first); }))
        {
            LLMutexLock lock(mMeshMutex);
            auto request = std::make_shared<PendingRequestLOD>(object->getVolume()->getParams(), request_lod);
            mPendingRequests.emplace_back(request);
            data.mIssued = 0;
            data.selectOrientation(object->getVolume()->getParams());
            data.track(request);
            ++sLODPending;
            return;
        }
        LLMutexLock lock(mMeshMutex);
        waiting.erase(entry);
        return;
    }
    if (data.mVolumes.empty())
    {
        LLMutexLock lock(mMeshMutex);
        waiting.erase(entry);
        return;
    }
    if (failure != RequestStats::Failure::Unrecorded)
    {
        mThread->noteLoadFailure(mesh_params.getSculptID(), LLMeshRetry::gaveUpLod(request_lod),
                                 failure == RequestStats::Failure::Transient);
    }
    const S32 selected = getActualMeshLOD(mesh_params, volume_lod);
    publish_geometry(waiting, entry, nullptr, volume_lod, selected);
}

// Thread: main.  True while a request for this volume's mesh or skin is running or in the waits of llmeshretry.h.
// Each registration ends with the data, or with "unavailable" once the request is given up.
bool LLMeshRepository::isAskedFor(const LLVOVolume& volume) const
{
    if (!volume.getVolume()) return false;
    const LLUUID& mesh_id = volume.getMeshID();
    LLVOVolume* waiting = const_cast<LLVOVolume*>(&volume); // only compared
    for (const auto& loads : mLoadingMeshes)
    {
        const auto entry = loads.find(mesh_id);
        if (entry != loads.end() && entry->second.mVolumes.contains(waiting)) return true;
    }
    LLMutexLock lock(mMeshMutex);
    const auto entry = mLoadingSkins.find(mesh_id);
    return entry != mLoadingSkins.end() && entry->second.mVolumes.contains(waiting);
}

S32 LLMeshRepository::getActualMeshLOD(const LLVolumeParams& mesh_params, S32 lod)
{
    return mThread->getActualMeshLOD(mesh_params, lod);
}

const LLMeshSkinInfo* LLMeshRepository::getSkinInfo(const LLUUID& mesh_id, LLVOVolume* requesting_obj)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;
    if (mesh_id.notNull())
    {
        skin_map::iterator iter = mSkinMap.find(mesh_id);
        if (iter != mSkinMap.end())
        {
            return iter->second;
        }

        //no skin info known about given mesh, try to fetch it
        if (requesting_obj != nullptr)
        {
            LLMutexLock lock(mMeshMutex);
            auto [entry, inserted] = mLoadingSkins.try_emplace(mesh_id);
            if (inserted)
            {
                std::shared_ptr<PendingRequestBase> request = std::make_shared<PendingRequestUUID>(mesh_id, MESH_REQUEST_SKIN);
                entry->second.initData(requesting_obj, request, ++mLastDemand);
                mPendingRequests.emplace_back(request);
            }
            else if (!entry->second.mVolumes.contains(requesting_obj))
            {
                entry->second.addVolume(requesting_obj);
            }
        }
    }
    return nullptr;
}

void LLMeshRepository::fetchPhysicsShape(const LLUUID& mesh_id)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK; //LL_RECORD_BLOCK_TIME(FTM_MESH_FETCH);

    if (mesh_id.notNull())
    {
        LLModel::Decomposition* decomp = NULL;
        decomposition_map::iterator iter = mDecompositionMap.find(mesh_id);
        if (iter != mDecompositionMap.end())
        {
            decomp = iter->second;
        }

        //decomposition block hasn't been fetched yet
        if (!decomp || decomp->mPhysicsShapeMesh.empty())
        {
            LLMutexLock lock(mMeshMutex);
            //add volume to list of loading meshes
            std::unordered_set<LLUUID>::iterator iter = mLoadingPhysicsShapes.find(mesh_id);
            if (iter == mLoadingPhysicsShapes.end())
            { //no request pending for this skin info
                mLoadingPhysicsShapes.insert(mesh_id);
                mPendingPhysicsShapeRequests.push(mesh_id);
            }
        }
    }
}

LLModel::Decomposition* LLMeshRepository::getDecomposition(const LLUUID& mesh_id)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK; //LL_RECORD_BLOCK_TIME(FTM_MESH_FETCH);

    LLModel::Decomposition* ret = NULL;

    if (mesh_id.notNull())
    {
        decomposition_map::iterator iter = mDecompositionMap.find(mesh_id);
        if (iter != mDecompositionMap.end())
        {
            ret = iter->second;
        }

        //decomposition block hasn't been fetched yet
        if (!ret || ret->mBaseHullMesh.empty())
        {
            LLMutexLock lock(mMeshMutex);
            //add volume to list of loading meshes
            std::unordered_set<LLUUID>::iterator iter = mLoadingDecompositions.find(mesh_id);
            if (iter == mLoadingDecompositions.end())
            { //no request pending for this skin info
                mLoadingDecompositions.insert(mesh_id);
                mPendingDecompositionRequests.push(mesh_id);
            }
        }
    }

    return ret;
}

void LLMeshRepository::buildHull(const LLVolumeParams& params, S32 detail)
{
    LLVolume* volume = LLPrimitive::sVolumeManager->refVolume(params, detail);

    if (!volume->mHullPoints)
    {
        //all default params
        //execute first stage
        //set simplify mode to retain
        //set retain percentage to zero
        //run second stage
    }

    LLPrimitive::sVolumeManager->unrefVolume(volume);
}

bool LLMeshRepository::hasPhysicsShape(const LLUUID& mesh_id)
{
    if (mesh_id.isNull())
    {
        return false;
    }

    if (mThread->hasPhysicsShapeInHeader(mesh_id))
    {
        return true;
    }

    LLModel::Decomposition* decomp = getDecomposition(mesh_id);
    if (decomp && !decomp->mHull.empty())
    {
        return true;
    }

    return false;
}

bool LLMeshRepository::hasSkinInfo(const LLUUID& mesh_id)
{
    LL_PROFILE_ZONE_SCOPED;

    if (mesh_id.isNull())
    {
        return false;
    }

    if (mThread->hasSkinInfoInHeader(mesh_id))
    {
        return true;
    }

    const LLMeshSkinInfo* skininfo = getSkinInfo(mesh_id);
    if (skininfo)
    {
        return true;
    }

    return false;
}

bool LLMeshRepository::hasHeader(const LLUUID& mesh_id) const
{
    if (mesh_id.isNull())
    {
        return false;
    }

    return mThread->hasHeader(mesh_id);
}

bool LLMeshRepository::headerGaveUp(const LLUUID& mesh_id) const
{
    return mesh_id.notNull() && mThread->headerGaveUp(mesh_id);
}

bool LLMeshRepoThread::hasPhysicsShapeInHeader(const LLUUID& mesh_id) const
{
    LLMutexLock lock(mHeaderMutex);
    mesh_header_map::const_iterator iter = mMeshHeader.find(mesh_id);
    if (iter != mMeshHeader.end() && iter->second.mHeaderSize > 0)
    {
        const LLMeshHeader &mesh = iter->second;
        if (mesh.mPhysicsMeshSize > 0)
        {
            return true;
        }
    }

    return false;
}

bool LLMeshRepoThread::hasSkinInfoInHeader(const LLUUID& mesh_id) const
{
    LLMutexLock lock(mHeaderMutex);
    mesh_header_map::const_iterator iter = mMeshHeader.find(mesh_id);
    if (iter != mMeshHeader.end() && iter->second.mHeaderSize > 0)
    {
        const LLMeshHeader& mesh = iter->second;
        if (mesh.mSkinOffset >= 0
            && mesh.mSkinSize > 0)
        {
            return true;
        }
    }

    return false;
}

bool LLMeshRepoThread::hasHeader(const LLUUID& mesh_id) const
{
    LLMutexLock lock(mHeaderMutex);
    mesh_header_map::const_iterator iter = mMeshHeader.find(mesh_id);
    return iter != mMeshHeader.end();
}

bool LLMeshRepoThread::headerPending(const LLUUID& mesh_id, MeshDemand skin)
{
    LLMutexLock lock(mPendingMutex);
    auto pending = mPendingLOD.find(mesh_id);
    if (pending == mPendingLOD.end()) return false;
    if (!pending->second.skin) pending->second.skin = skin;
    return true;
}

bool LLMeshRepoThread::hasCapabilities() const
{
    LLMutexLock lock(mMutex);
    return !mGetMeshCapability.empty() || !mLegacyGetMesh2Capability.empty() || !mLegacyGetMeshCapability.empty();
}

// Thread: repo.  A header request failed.  Nothing may keep waiting for the header for ever.
//
// permanent: the simulator has no usable header for the mesh (404, 410 or another final 4xx, not a header,
// invalid).  The mesh is then recorded with the same stub header an empty answer makes (m404, no header size):
// hasHeader() is true, the LODs are reported unavailable without a request, and nothing is drawn, as for any mesh
// without data.  An existing header is never replaced.  The parked LOD wishes are dropped and the volumes waiting
// for a LOD or the skin are told they are unavailable.
//
// Otherwise (a transient failure, or a request that could not be issued) the header is asked again by the rule in
// llmeshretry.h (owner, 2026-12-25), with the LOD wishes parked; stats are the retry state of the failed request.
// Then the ask is given up with one warning: the wishes are dropped and released as unavailable, and a new demand
// (loadMeshLOD) may start one new chain.
//
// physics_only: the request was one of requestPhysicsHeader (mesh_params only carries the mesh id).  Only its own
// wait and record are touched: the LOD wishes belong to the request that carries their parameters.
void LLMeshRepoThread::headerFailed(const LLVolumeParams& mesh_params, bool permanent, const RequestStats& stats,
                                    bool physics_only)
{
    const LLUUID& mesh_id = mesh_params.getSculptID();
    if (!retainHeader(mesh_params, stats.mDemand, physics_only)) return;
    if (permanent)
    {
        LLMeshHeader stub;
        stub.m404 = true;
        LLMutexLock lock(mHeaderMutex);
        mMeshHeader.try_emplace(mesh_id, stub);
    }

    const bool reask = !permanent && stats.canRetry();
    pending_lod_map::mapped_type failed_lods{};
    if (!reask)
    {
        LLMutexLock lock(mPendingMutex);
        if (permanent)
        {
            mGaveUp.erase(mesh_id);
        }
        else
        {
            // a header given up takes its LODs and skin with it
            const int lost = physics_only ? LLMeshRetry::GAVE_UP_PHYSICS_HEADER
                : (LLMeshRetry::GAVE_UP_HEADER | LLMeshRetry::GAVE_UP_LODS | LLMeshRetry::GAVE_UP_SKIN);
            U8& record = mGaveUp[mesh_id];
            record = static_cast<U8>(record | lost);
        }
        if (physics_only || permanent)
        {
            mPhysicsHeaderWait.erase(mesh_id);
        }
        if (!physics_only)
        {
            const auto pending = mPendingLOD.find(mesh_id);
            if (pending != mPendingLOD.end() && pending->second.owner == stats.mDemand)
            {
                failed_lods = pending->second;
                mPendingLOD.erase(pending);
            }
        }
    }

    if (reask)
    {
        HeaderRequest req(mesh_params, stats, physics_only);
        req.updateTime();
        LL_INFOS(LOG_MESH) << "Asking again for the header of mesh " << mesh_id << " (try " << req.getRetries()
                           << " of " << LLMeshRetry::MAX_REASKS << ")" << LL_ENDL;
        LLMutexLock lock(mMutex);
        mHeaderReqQ.push(req);
        mWake.signal();
        return;
    }

    if (!permanent)
    {
        LL_WARNS(LOG_MESH) << "Giving up on the header of mesh " << mesh_id << " after its retries" << (physics_only ? " (asked for its physics shape or decomposition)" : "")
                           << LL_ENDL;
    }

    if (physics_only)
    {
        // the physics shape and decomposition requests of the mesh find the end of the wait themselves
        return;
    }

    // Capture only the demands released by this header. New registrations
    // can arrive before the display thread admits these failures.
    MeshDemand skin_demand = 0;
    {
        LLMutexLock lock(gMeshRepo.mMeshMutex);
        auto entry = gMeshRepo.mLoadingSkins.find(mesh_id);
        if (entry != gMeshRepo.mLoadingSkins.end() && entry->second.mDemand == failed_lods.skin
            && gMeshRepo.mSkinInFlight.try_emplace(mesh_id, entry->second.mDemand).second)
        {
            skin_demand = entry->second.mDemand;
        }
    }

    // mPendingMutex and mMeshMutex are released before taking mLoadedMutex.
    LLMutexLock lock(mLoadedMutex);
    for (int i(0); i < LLVolumeLODGroup::NUM_LODS; ++i)
    {
        if (failed_lods.demands[i])
            mUnavailableQ.emplace_back(failed_lods.paramsFor(i, mesh_params), i, failed_lods.demands[i]);
    }
    if (skin_demand) mSkinUnavailableQ.emplace_back(mesh_id, skin_demand);
}

bool LLMeshRepoThread::requestPhysicsHeader(const LLUUID& mesh_id)
{
    LLMutexLock lock(mPendingMutex);
    if (mPhysicsHeaderWait.find(mesh_id) != mPhysicsHeaderWait.end())
    {
        return true;
    }

    auto record = mGaveUp.find(mesh_id);
    if (record != mGaveUp.end() && (record->second & LLMeshRetry::GAVE_UP_PHYSICS_HEADER))
    {
        return false;
    }

    // Only the mesh id of the parameters is used: no LOD is wished, the request is marked physics-only
    LLVolumeParams params;
    params.setSculptID(mesh_id, LL_SCULPT_TYPE_MESH);

    mPhysicsHeaderWait.insert(mesh_id);

    LLMutexLock queue_lock(mMutex);
    mHeaderReqQ.push(HeaderRequest(params, true));
    mWake.signal();
    return true;
}

bool LLMeshRepoThread::headerGaveUp(const LLUUID& mesh_id) const
{
    LLMutexLock lock(mPendingMutex);
    auto record = mGaveUp.find(mesh_id);
    return record != mGaveUp.end() && (record->second & LLMeshRetry::GAVE_UP_HEADER);
}

// Thread: main. Only a failure accepted by the current subscriber can change retry state.
void LLMeshRepoThread::noteLoadFailure(const LLUUID& mesh_id, U8 what, bool transient)
{
    LLMutexLock lock(mPendingMutex);
    auto record = mGaveUp.find(mesh_id);
    if (record != mGaveUp.end())
    {
        record->second = LLMeshRetry::noteGiveUp(record->second, what, transient);
    }
    else if (transient)
    {
        mGaveUp.emplace(mesh_id, what);
    }
}

// Thread: main
U8 LLMeshRepoThread::restartGivenUp(const LLUUID& mesh_id)
{
    LLMutexLock lock(mPendingMutex);
    auto record = mGaveUp.find(mesh_id);
    if (record == mGaveUp.end())
    {
        return 0;
    }
    const U8 bits = record->second;
    record->second = static_cast<U8>(record->second & ~LLMeshRetry::GAVE_UP_HEADER);
    return bits;
}

void LLMeshRepoThread::askFailed(const LLUUID& mesh_id, bool physics, bool final)
{
    LLMutexLock lock(mLoadedMutex);
    AskFailures& state = mAskFailures[physics ? 1 : 0][mesh_id];
    const F64 now = LLTimer::getTotalSeconds();
    if (state.mCount == 0)
    {
        state.mFirstAt = now;
    }
    const U32 failures = ++state.mCount;
    if (!final && LLMeshRetry::mayReask(failures, now - state.mFirstAt))
    {
        // the main thread forgets the loading mark when the wait is over (notifyLoadedMeshes): the next ask starts over
        const F64 delay = LLMeshRetry::reaskDelay(failures, mesh_retry_jitter_unit());
        mFailedAskQ.push_back({ mesh_id, physics, LLTimer::getTotalSeconds() + delay });
        LL_INFOS(LOG_MESH) << "Asking again for the " << (physics ? "physics shape" : "decomposition") << " of mesh "
                           << mesh_id << " in " << delay << " s (try " << failures << " of " << LLMeshRetry::MAX_REASKS
                           << ")" << LL_ENDL;
    }
    else
    {
        // the loading mark stays: nothing asks again for this mesh in this session
        LL_WARNS(LOG_MESH) << "Giving up on the " << (physics ? "physics shape" : "decomposition") << " of mesh "
                           << mesh_id << (final ? " (the answer is final)" : " after the failed tries") << LL_ENDL;
    }
}

// <FS:Ansariel> DAE export
LLUUID LLMeshRepository::getCreatorFromHeader(const LLUUID& mesh_id)
{
    if (mesh_id.isNull())
    {
        return LLUUID();
    }

    return mThread->getCreatorFromHeader(mesh_id);
}

LLUUID LLMeshRepoThread::getCreatorFromHeader(const LLUUID& mesh_id)
{
    LLMutexLock lock(mHeaderMutex);
    mesh_header_map::iterator iter = mMeshHeader.find(mesh_id);
    if (iter != mMeshHeader.end() && iter->second.mHeaderSize > 0)
    {
        LLMeshHeader& mesh = iter->second;
        return mesh.mCreatorId;
    }

    return LLUUID();
}
// </FS:Ansariel>

void LLMeshRepository::uploadModel(std::vector<LLModelInstance>& data, const std::map<std::string, std::string> &lod_sources,
                                   LLVector3& scale, bool upload_textures,
                                   bool upload_skin, bool upload_joints, bool lock_scale_if_joint_position,
                                   std::string upload_url, const LLUUID& destination_folder_id, bool do_upload,
                                   LLHandle<LLWholeModelFeeObserver> fee_observer, LLHandle<LLWholeModelUploadObserver> upload_observer)
{
    LLMeshUploadThread* thread = new LLMeshUploadThread(data, lod_sources, scale, upload_textures,
                                                        upload_skin, upload_joints, lock_scale_if_joint_position,
                                                        upload_url, destination_folder_id, do_upload, fee_observer, upload_observer);
    mUploadWaitList.push_back(thread);
}

S32 LLMeshRepository::getMeshSize(const LLUUID& mesh_id, S32 lod) const
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME;
    if (mThread && mesh_id.notNull() && LLPrimitive::NO_LOD != lod)
    {
        LLMutexLock lock(mThread->mHeaderMutex);
        LLMeshRepoThread::mesh_header_map::const_iterator iter = mThread->mMeshHeader.find(mesh_id);
        if (iter != mThread->mMeshHeader.end() && iter->second.mHeaderSize > 0)
        {
            const LLMeshHeader& header = iter->second;

            if (header.m404)
            {
                return -1;
            }

            S32 size = header.mLodSize[lod];
            return size;
        }

    }

    return -1;
}

void LLMeshUploadThread::decomposeMeshMatrix(LLMatrix4& transformation,
                                             LLVector3& result_pos,
                                             LLQuaternion& result_rot,
                                             LLVector3& result_scale)
{
    // check for reflection
    bool reflected = (transformation.determinant() < 0);

    // compute position
    LLVector3 position = LLVector3(0, 0, 0) * transformation;

    // compute scale
    LLVector3 x_transformed = LLVector3(1, 0, 0) * transformation - position;
    LLVector3 y_transformed = LLVector3(0, 1, 0) * transformation - position;
    LLVector3 z_transformed = LLVector3(0, 0, 1) * transformation - position;
    F32 x_length = x_transformed.normalize();
    F32 y_length = y_transformed.normalize();
    F32 z_length = z_transformed.normalize();
    LLVector3 scale = LLVector3(x_length, y_length, z_length);

    // adjust for "reflected" geometry
    LLVector3 x_transformed_reflected = x_transformed;
    if (reflected)
    {
        x_transformed_reflected *= -1.0;
    }

    // compute rotation
    LLMatrix3 rotation_matrix;
    rotation_matrix.setRows(x_transformed_reflected, y_transformed, z_transformed);
    LLQuaternion quat_rotation = rotation_matrix.quaternion();
    quat_rotation.normalize(); // the rotation_matrix might not have been orthoginal.  make it so here.
    LLVector3 euler_rotation;
    quat_rotation.getEulerAngles(&euler_rotation.mV[VX], &euler_rotation.mV[VY], &euler_rotation.mV[VZ]);

    result_pos = position + mOrigin;
    result_scale = scale;
    result_rot = quat_rotation;
}

void LLMeshRepository::updateInventory(inventory_data data)
{
    LLMutexLock lock(mMeshMutex);
    dump_llsd_to_file(data.mPostData,make_dump_name("update_inventory_post_data_",dump_num));
    dump_llsd_to_file(data.mResponse,make_dump_name("update_inventory_response_",dump_num));
    mInventoryQ.push(data);
}

void LLMeshRepository::uploadError(LLSD& args)
{
    LLMutexLock lock(mMeshMutex);
    mUploadErrorQ.push(args);
}

F32 LLMeshRepository::getEstTrianglesMax(LLUUID mesh_id)
{
    LLMeshCostData costs;
    if (getCostData(mesh_id, costs))
    {
        return costs.getEstTrisMax();
    }
    else
    {
        return 0.f;
    }
}

F32 LLMeshRepository::getEstTrianglesStreamingCost(LLUUID mesh_id)
{
    LLMeshCostData costs;
    if (getCostData(mesh_id, costs))
    {
        return costs.getEstTrisForStreamingCost();
    }
    else
    {
        return 0.f;
    }
}

// FIXME replace with calc based on LLMeshCostData
F32 LLMeshRepository::getStreamingCostLegacy(LLUUID mesh_id, F32 radius, S32* bytes, S32* bytes_visible, S32 lod, F32 *unscaled_value)
{
    F32 result = 0.f;
    if (mThread && mesh_id.notNull())
    {
        LLMutexLock lock(mThread->mHeaderMutex);
        LLMeshRepoThread::mesh_header_map::iterator iter = mThread->mMeshHeader.find(mesh_id);
        if (iter != mThread->mMeshHeader.end() && iter->second.mHeaderSize > 0)
        {
            result  = getStreamingCostLegacy(iter->second, radius, bytes, bytes_visible, lod, unscaled_value);
        }
    }
    if (result > 0.f)
    {
        LLMeshCostData data;
        if (getCostData(mesh_id, data))
        {
            F32 ref_streaming_cost = data.getRadiusBasedStreamingCost(radius);
            F32 ref_weighted_tris = data.getRadiusWeightedTris(radius);
            if (!is_approx_equal(ref_streaming_cost,result))
            {
                LL_WARNS() << mesh_id << "streaming mismatch " << result << " " << ref_streaming_cost << LL_ENDL;
            }
            if (unscaled_value && !is_approx_equal(ref_weighted_tris,*unscaled_value))
            {
                LL_WARNS() << mesh_id << "weighted_tris mismatch " << *unscaled_value << " " << ref_weighted_tris << LL_ENDL;
            }
            if (bytes && (*bytes != data.getSizeTotal()))
            {
                LL_WARNS() << mesh_id << "bytes mismatch " << *bytes << " " << data.getSizeTotal() << LL_ENDL;
            }
            if (bytes_visible && (lod >=0) && (lod < LLVolumeLODGroup::NUM_LODS) && (*bytes_visible != data.getSizeByLOD(lod)))
            {
                LL_WARNS() << mesh_id << "bytes_visible mismatch " << *bytes_visible << " " << data.getSizeByLOD(lod) << LL_ENDL;
            }
        }
        else
        {
            LL_WARNS() << "getCostData failed!!!" << LL_ENDL;
        }
    }
    return result;
}

// FIXME replace with calc based on LLMeshCostData
//static
F32 LLMeshRepository::getStreamingCostLegacy(LLMeshHeader& header, F32 radius, S32* bytes, S32* bytes_visible, S32 lod, F32 *unscaled_value)
{
    if (header.m404
        || header.mLodSize[0] <= 0
        || (header.mVersion > MAX_MESH_VERSION))
    {
        return 0.f;
    }

    F32 max_distance = 512.f;

    F32 dlowest = llmin(radius/0.03f, max_distance);
    F32 dlow = llmin(radius/0.06f, max_distance);
    F32 dmid = llmin(radius/0.24f, max_distance);

    static LLCachedControl<U32> metadata_discount_ch(gSavedSettings, "MeshMetaDataDiscount", 384);  //discount 128 bytes to cover the cost of LLSD tags and compression domain overhead
    static LLCachedControl<U32> minimum_size_ch(gSavedSettings, "MeshMinimumByteSize", 16); //make sure nothing is "free"
    static LLCachedControl<U32> bytes_per_triangle_ch(gSavedSettings, "MeshBytesPerTriangle", 16);

    F32 metadata_discount = (F32)metadata_discount_ch;
    F32 minimum_size = (F32)minimum_size_ch;
    F32 bytes_per_triangle = (F32)bytes_per_triangle_ch;

    S32 bytes_lowest = header.mLodSize[0];
    S32 bytes_low = header.mLodSize[1];
    S32 bytes_mid = header.mLodSize[2];
    S32 bytes_high = header.mLodSize[3];

    if (bytes_high == 0)
    {
        return 0.f;
    }

    if (bytes_mid == 0)
    {
        bytes_mid = bytes_high;
    }

    if (bytes_low == 0)
    {
        bytes_low = bytes_mid;
    }

    if (bytes_lowest == 0)
    {
        bytes_lowest = bytes_low;
    }

    F32 triangles_lowest = llmax((F32) bytes_lowest-metadata_discount, minimum_size)/bytes_per_triangle;
    F32 triangles_low = llmax((F32) bytes_low-metadata_discount, minimum_size)/bytes_per_triangle;
    F32 triangles_mid = llmax((F32) bytes_mid-metadata_discount, minimum_size)/bytes_per_triangle;
    F32 triangles_high = llmax((F32) bytes_high-metadata_discount, minimum_size)/bytes_per_triangle;

    if (bytes)
    {
        *bytes = 0;
        *bytes += header.mLodSize[0];
        *bytes += header.mLodSize[1];
        *bytes += header.mLodSize[2];
        *bytes += header.mLodSize[3];
    }

    if (bytes_visible)
    {
        lod = LLMeshRepository::getActualMeshLOD(header, lod);
        if (lod >= 0 && lod <= 3)
        {
            *bytes_visible = header.mLodSize[lod];
        }
    }

    F32 max_area = 102944.f; //area of circle that encompasses region (see MAINT-6559)
    F32 min_area = 1.f;

    F32 high_area = llmin(F_PI*dmid*dmid, max_area);
    F32 mid_area = llmin(F_PI*dlow*dlow, max_area);
    F32 low_area = llmin(F_PI*dlowest*dlowest, max_area);
    F32 lowest_area = max_area;

    lowest_area -= low_area;
    low_area -= mid_area;
    mid_area -= high_area;

    high_area = llclamp(high_area, min_area, max_area);
    mid_area = llclamp(mid_area, min_area, max_area);
    low_area = llclamp(low_area, min_area, max_area);
    lowest_area = llclamp(lowest_area, min_area, max_area);

    F32 total_area = high_area + mid_area + low_area + lowest_area;
    high_area /= total_area;
    mid_area /= total_area;
    low_area /= total_area;
    lowest_area /= total_area;

    F32 weighted_avg = triangles_high*high_area +
                       triangles_mid*mid_area +
                       triangles_low*low_area +
                       triangles_lowest*lowest_area;

    if (unscaled_value)
    {
        *unscaled_value = weighted_avg;
    }

    static LLCachedControl<U32> mesh_triangle_budget(gSavedSettings, "MeshTriangleBudget");
    return weighted_avg / mesh_triangle_budget * 15000.f;
}

LLMeshCostData::LLMeshCostData()
{
    std::fill(mSizeByLOD.begin(), mSizeByLOD.end(), 0);
    std::fill(mEstTrisByLOD.begin(), mEstTrisByLOD.end(), 0.f);
}

bool LLMeshCostData::init(const LLMeshHeader& header)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME;

    std::fill(mSizeByLOD.begin(), mSizeByLOD.end(), 0);
    std::fill(mEstTrisByLOD.begin(), mEstTrisByLOD.end(), 0.f);

    S32 bytes_high = header.mLodSize[3];
    S32 bytes_med = header.mLodSize[2];
    if (bytes_med == 0)
    {
        bytes_med = bytes_high;
    }
    S32 bytes_low = header.mLodSize[1];
    if (bytes_low == 0)
    {
        bytes_low = bytes_med;
    }
    S32 bytes_lowest = header.mLodSize[0];
    if (bytes_lowest == 0)
    {
        bytes_lowest = bytes_low;
    }

    mSizeByLOD[0] = bytes_lowest;
    mSizeByLOD[1] = bytes_low;
    mSizeByLOD[2] = bytes_med;
    mSizeByLOD[3] = bytes_high;

    static LLCachedControl<U32> metadata_discount(gSavedSettings, "MeshMetaDataDiscount", 384);  //discount 128 bytes to cover the cost of LLSD tags and compression domain overhead
    static LLCachedControl<U32> minimum_size(gSavedSettings, "MeshMinimumByteSize", 16); //make sure nothing is "free"
    static LLCachedControl<U32> bytes_per_triangle(gSavedSettings, "MeshBytesPerTriangle", 16);

    for (S32 i=0; i<LLVolumeLODGroup::NUM_LODS; i++)
    {
        mEstTrisByLOD[i] = llmax((F32)mSizeByLOD[i] - (F32)metadata_discount, (F32)minimum_size) / (F32)bytes_per_triangle;
    }

    return true;
}


S32 LLMeshCostData::getSizeByLOD(S32 lod) const
{
    if (llclamp(lod,0,3) != lod)
    {
        return 0;
    }
    return mSizeByLOD[lod];
}

S32 LLMeshCostData::getSizeTotal() const
{
    return mSizeByLOD[0] + mSizeByLOD[1] + mSizeByLOD[2] + mSizeByLOD[3];
}

F32 LLMeshCostData::getEstTrisByLOD(S32 lod) const
{
    if (llclamp(lod,0,3) != lod)
    {
        return 0.f;
    }
    return mEstTrisByLOD[lod];
}

F32 LLMeshCostData::getEstTrisMax() const
{
    return llmax(mEstTrisByLOD[0], mEstTrisByLOD[1], mEstTrisByLOD[2], mEstTrisByLOD[3]);
}

F32 LLMeshCostData::getRadiusWeightedTris(F32 radius) const
{
    F32 max_distance = 512.f;

    F32 dlowest = llmin(radius/0.03f, max_distance);
    F32 dlow = llmin(radius/0.06f, max_distance);
    F32 dmid = llmin(radius/0.24f, max_distance);

    F32 triangles_lowest = mEstTrisByLOD[0];
    F32 triangles_low = mEstTrisByLOD[1];
    F32 triangles_mid = mEstTrisByLOD[2];
    F32 triangles_high = mEstTrisByLOD[3];

    F32 max_area = 102944.f; //area of circle that encompasses region (see MAINT-6559)
    F32 min_area = 1.f;

    F32 high_area = llmin(F_PI*dmid*dmid, max_area);
    F32 mid_area = llmin(F_PI*dlow*dlow, max_area);
    F32 low_area = llmin(F_PI*dlowest*dlowest, max_area);
    F32 lowest_area = max_area;

    lowest_area -= low_area;
    low_area -= mid_area;
    mid_area -= high_area;

    high_area = llclamp(high_area, min_area, max_area);
    mid_area = llclamp(mid_area, min_area, max_area);
    low_area = llclamp(low_area, min_area, max_area);
    lowest_area = llclamp(lowest_area, min_area, max_area);

    F32 total_area = high_area + mid_area + low_area + lowest_area;
    high_area /= total_area;
    mid_area /= total_area;
    low_area /= total_area;
    lowest_area /= total_area;

    F32 weighted_avg = triangles_high*high_area +
                       triangles_mid*mid_area +
                       triangles_low*low_area +
                       triangles_lowest*lowest_area;

    return weighted_avg;
}

F32 LLMeshCostData::getEstTrisForStreamingCost() const
{
    LL_DEBUGS("StreamingCost") << "tris_by_lod: "
                               << mEstTrisByLOD[0] << ", "
                               << mEstTrisByLOD[1] << ", "
                               << mEstTrisByLOD[2] << ", "
                               << mEstTrisByLOD[3] << LL_ENDL;

    F32 charged_tris = mEstTrisByLOD[3];
    F32 allowed_tris = mEstTrisByLOD[3];
    constexpr F32 ENFORCE_FLOOR = 64.0f;
    for (S32 i=2; i>=0; i--)
    {
        // How many tris can we have in this LOD without affecting land impact?
        // - normally an LOD should be at most half the size of the previous one.
        // - once we reach a floor of ENFORCE_FLOOR, don't require LODs to get any smaller.
        allowed_tris = llclamp(allowed_tris/2.0f,ENFORCE_FLOOR,mEstTrisByLOD[i]);
        F32 excess_tris = mEstTrisByLOD[i]-allowed_tris;
        if (excess_tris>0.f)
        {
            LL_DEBUGS("StreamingCost") << "excess tris in lod[" << i << "] " << excess_tris << " allowed " << allowed_tris <<  LL_ENDL;
            charged_tris += excess_tris;
        }
    }
    return charged_tris;
}

F32 LLMeshCostData::getRadiusBasedStreamingCost(F32 radius) const
{
    static LLCachedControl<U32> mesh_triangle_budget(gSavedSettings, "MeshTriangleBudget");
    return getRadiusWeightedTris(radius)/mesh_triangle_budget*15000.f;
}

F32 LLMeshCostData::getTriangleBasedStreamingCost() const
{
    F32 result = ANIMATED_OBJECT_COST_PER_KTRI * 0.001f * getEstTrisForStreamingCost();
    return result;
}

bool LLMeshRepository::getCostData(LLUUID mesh_id, LLMeshCostData& data)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_VOLUME;
    data = LLMeshCostData();

    if (mThread && mesh_id.notNull())
    {
        LLMutexLock lock(mThread->mHeaderMutex);
        LLMeshRepoThread::mesh_header_map::iterator iter = mThread->mMeshHeader.find(mesh_id);
        if (iter != mThread->mMeshHeader.end() && iter->second.mHeaderSize > 0)
        {
            LLMeshHeader& header = iter->second;

            bool header_invalid = (header.m404
                                   || header.mLodSize[0] <= 0
                                   || header.mVersion > MAX_MESH_VERSION);
            if (!header_invalid)
            {
                return getCostData(header, data);
            }

            return true;
        }
    }
    return false;
}

// <FS:ND> Use a const ref, just to make sure no one modifies header and we can pass a copy.
// bool LLMeshRepository::getCostData(LLSD& header, LLMeshCostData& data)
bool LLMeshRepository::getCostData(const LLMeshHeader& header, LLMeshCostData& data)
// </FS:ND>
{
    data = LLMeshCostData();

    if (!data.init(header))
    {
        return false;
    }

    return true;
}

LLPhysicsDecomp::LLPhysicsDecomp()
: LLThread("Physics Decomp")
{
    mInited = false;
    mQuitting = false;
    mDone = false;

    mSignal = new LLCondition();
    mMutex = new LLMutex();
}

LLPhysicsDecomp::~LLPhysicsDecomp()
{
    shutdown();

    delete mSignal;
    mSignal = NULL;
    delete mMutex;
    mMutex = NULL;
}

void LLPhysicsDecomp::shutdown()
{
    if (mSignal)
    {
        mQuitting = true;
        // There is only one wait(), but just in case 'broadcast'
        mSignal->broadcast();

        while (!isStopped())
        {
            apr_sleep(10);
        }
    }
}

void LLPhysicsDecomp::submitRequest(LLPhysicsDecomp::Request* request)
{
    LLMutexLock lock(mMutex);
    mRequestQ.push(request);
    mSignal->signal();
}

//static
S32 LLPhysicsDecomp::llcdCallback(const char* status, S32 p1, S32 p2)
{
    if (gMeshRepo.mDecompThread && gMeshRepo.mDecompThread->mCurRequest.notNull())
    {
        return gMeshRepo.mDecompThread->mCurRequest->statusCallback(status, p1, p2);
    }

    return 1;
}

bool needTriangles( LLConvexDecomposition *aDC )
{
    if( !aDC )
        return false;

    LLCDParam const  *pParams(0);
    int nParams = aDC->getParameters( &pParams );

    if( nParams <= 0 )
        return false;

    for( int i = 0; i < nParams; ++i )
    {
        if( pParams[i].mName && strcmp( "nd_AlwaysNeedTriangles", pParams[i].mName ) == 0 )
        {
            if( LLCDParam::LLCD_BOOLEAN == pParams[i].mType && pParams[i].mDefault.mBool )
                return true;
            else
                return false;
        }
    }

    return false;
}

void LLPhysicsDecomp::setMeshData(LLCDMeshData& mesh, bool vertex_based)
{
    LLConvexDecomposition *pDeComp = LLConvexDecomposition::getInstance();

    if( !pDeComp )
        return;

    if( vertex_based )
        vertex_based = !needTriangles( pDeComp );

    mesh.mVertexBase = mCurRequest->mPositions[0].mV;
    mesh.mVertexStrideBytes = 12;
    mesh.mNumVertices = static_cast<int>(mCurRequest->mPositions.size());

    if(!vertex_based)
    {
        mesh.mIndexType = LLCDMeshData::INT_16;
        mesh.mIndexBase = &(mCurRequest->mIndices[0]);
        mesh.mIndexStrideBytes = 6;

        mesh.mNumTriangles = static_cast<int>(mCurRequest->mIndices.size())/3;
    }

    if ((vertex_based || mesh.mNumTriangles > 0) && mesh.mNumVertices > 2)
    {
        LLCDResult ret = LLCD_OK;
        ret  = LLConvexDecomposition::getInstance()->setMeshData(&mesh, vertex_based);

        if (ret)
            LL_ERRS(LOG_MESH) << "Convex Decomposition thread valid but could not set mesh data." << LL_ENDL;
    }
}

void LLPhysicsDecomp::doDecomposition()
{
    LLCDMeshData mesh;
    S32 stage = mStageID[mCurRequest->mStage];

    if (LLConvexDecomposition::getInstance() == NULL)
    {
        // stub library. do nothing.
        return;
    }

    //load data intoLLCD
    if (stage == 0)
    {
        setMeshData(mesh, false);
    }

    //build parameter map
    std::map<std::string, const LLCDParam*> param_map;

    static const LLCDParam* params = NULL;
    static S32 param_count = 0;
    if (!params)
    {
        param_count = LLConvexDecomposition::getInstance()->getParameters(&params);
    }

    for (S32 i = 0; i < param_count; ++i)
    {
        param_map[params[i].mName] = params+i;
    }

    U32 ret = LLCD_OK;
    //set parameter values
    for (decomp_params::iterator iter = mCurRequest->mParams.begin(); iter != mCurRequest->mParams.end(); ++iter)
    {
        const std::string& name = iter->first;
        const LLSD& value = iter->second;

        const LLCDParam* param = param_map[name];

        if (param == NULL)
        { //couldn't find valid parameter
            continue;
        }


        if (param->mType == LLCDParam::LLCD_FLOAT)
        {
            ret = LLConvexDecomposition::getInstance()->setParam(param->mName, (F32) value.asReal());
        }
        else if (param->mType == LLCDParam::LLCD_INTEGER ||
            param->mType == LLCDParam::LLCD_ENUM)
        {
            ret = LLConvexDecomposition::getInstance()->setParam(param->mName, value.asInteger());
        }
        else if (param->mType == LLCDParam::LLCD_BOOLEAN)
        {
            ret = LLConvexDecomposition::getInstance()->setParam(param->mName, value.asBoolean());
        }
    }

    mCurRequest->setStatusMessage("Executing.");

    if (LLConvexDecomposition::getInstance() != NULL)
    {
        ret = LLConvexDecomposition::getInstance()->executeStage(stage);
    }

    if (ret)
    {
        LL_WARNS(LOG_MESH) << "Convex Decomposition thread valid but could not execute stage " << stage << "."
                           << LL_ENDL;
        LLMutexLock lock(mMutex);

        mCurRequest->mHull.clear();
        mCurRequest->mHullMesh.clear();

        mCurRequest->setStatusMessage("FAIL");

        completeCurrent();
    }
    else
    {
        mCurRequest->setStatusMessage("Reading results");

        S32 num_hulls =0;
        if (LLConvexDecomposition::getInstance() != NULL)
        {
            num_hulls = LLConvexDecomposition::getInstance()->getNumHullsFromStage(stage);
        }

        {
            LLMutexLock lock(mMutex);
            mCurRequest->mHull.clear();
            mCurRequest->mHull.resize(num_hulls);

            mCurRequest->mHullMesh.clear();
            mCurRequest->mHullMesh.resize(num_hulls);
        }

        for (S32 i = 0; i < num_hulls; ++i)
        {
            std::vector<LLVector3> p;
            LLCDHull hull;
            // if LLConvexDecomposition is a stub, num_hulls should have been set to 0 above, and we should not reach this code
            LLConvexDecomposition::getInstance()->getHullFromStage(stage, i, &hull);

            const F32* v = hull.mVertexBase;

            for (S32 j = 0; j < hull.mNumVertices; ++j)
            {
                LLVector3 vert(v[0], v[1], v[2]);
                p.push_back(vert);
                v = (F32*) (((U8*) v) + hull.mVertexStrideBytes);
            }

            LLCDMeshData mesh;
            // if LLConvexDecomposition is a stub, num_hulls should have been set to 0 above, and we should not reach this code
            LLConvexDecomposition::getInstance()->getMeshFromStage(stage, i, &mesh);

            get_vertex_buffer_from_mesh(mesh, mCurRequest->mHullMesh[i]);

            {
                LLMutexLock lock(mMutex);
                mCurRequest->mHull[i] = p;
            }
        }

        {
            LLMutexLock lock(mMutex);
            mCurRequest->setStatusMessage("FAIL");
            completeCurrent();
        }
    }
}

void LLPhysicsDecomp::completeCurrent()
{
    LLMutexLock lock(mMutex);
    mCompletedQ.push(mCurRequest);
    mCurRequest = NULL;
}

void LLPhysicsDecomp::notifyCompleted()
{
    if (!mCompletedQ.empty())
    {
        LLMutexLock lock(mMutex);
        while (!mCompletedQ.empty())
        {
            Request* req = mCompletedQ.front();
            req->completed();
            mCompletedQ.pop();
        }
    }
}


void make_box(LLPhysicsDecomp::Request * request)
{
    LLVector3 min,max;
    min = request->mPositions[0];
    max = min;

    for (U32 i = 0; i < request->mPositions.size(); ++i)
    {
        update_min_max(min, max, request->mPositions[i]);
    }

    request->mHull.clear();

    LLModel::hull box;
    box.push_back(LLVector3(min[0],min[1],min[2]));
    box.push_back(LLVector3(max[0],min[1],min[2]));
    box.push_back(LLVector3(min[0],max[1],min[2]));
    box.push_back(LLVector3(max[0],max[1],min[2]));
    box.push_back(LLVector3(min[0],min[1],max[2]));
    box.push_back(LLVector3(max[0],min[1],max[2]));
    box.push_back(LLVector3(min[0],max[1],max[2]));
    box.push_back(LLVector3(max[0],max[1],max[2]));

    request->mHull.push_back(box);
}


void LLPhysicsDecomp::doDecompositionSingleHull()
{
    LLConvexDecomposition* decomp = LLConvexDecomposition::getInstance();

    if (decomp == NULL)
    {
        //stub. do nothing.
        return;
    }

    LLCDMeshData mesh;

    setMeshData(mesh, true);

    LLCDResult ret = decomp->buildSingleHull() ;
    if (ret)
    {
        LL_WARNS(LOG_MESH) << "Could not execute decomposition stage when attempting to create single hull." << LL_ENDL;
        make_box(mCurRequest);
    }
    else
    {
        {
            LLMutexLock lock(mMutex);
            mCurRequest->mHull.clear();
            mCurRequest->mHull.resize(1);
            mCurRequest->mHullMesh.clear();
        }

        std::vector<LLVector3> p;
        LLCDHull hull;

        // if LLConvexDecomposition is a stub, num_hulls should have been set to 0 above, and we should not reach this code
        decomp->getSingleHull(&hull);

        const F32* v = hull.mVertexBase;

        for (S32 j = 0; j < hull.mNumVertices; ++j)
        {
            LLVector3 vert(v[0], v[1], v[2]);
            p.push_back(vert);
            v = (F32*) (((U8*) v) + hull.mVertexStrideBytes);
        }

        {
            LLMutexLock lock(mMutex);
            mCurRequest->mHull[0] = p;
        }
    }

    {
        completeCurrent();

    }
}


void LLPhysicsDecomp::run()
{
    LLConvexDecomposition* decomp = LLConvexDecomposition::getInstance();
    if (decomp == NULL)
    {
        // stub library. Set init to true so the main thread
        // doesn't wait for this to finish.
        mInited = true;
        return;
    }

    decomp->initThread();
    mInited = true;

    static const LLCDStageData* stages = NULL;
    static S32 num_stages = 0;

    if (!stages)
    {
        num_stages = decomp->getStages(&stages);
    }

    for (S32 i = 0; i < num_stages; i++)
    {
        mStageID[stages[i].mName] = i;
    }

    while (!mQuitting)
    {
        mSignal->wait();
        while (!mQuitting && !mRequestQ.empty())
        {
            {
                LLMutexLock lock(mMutex);
                mCurRequest = mRequestQ.front();
                mRequestQ.pop();
            }

            S32& id = *(mCurRequest->mDecompID);
            if (id == -1)
            {
                decomp->genDecomposition(id);
            }
            decomp->bindDecomposition(id);

            if (mCurRequest->mStage == "single_hull")
            {
                doDecompositionSingleHull();
            }
            else
            {
                doDecomposition();
            }
        }
    }

    decomp->quitThread();

    if (mSignal->isLocked())
    { //let go of mSignal's associated mutex
        mSignal->unlock();
    }

    mDone = true;
}

void LLPhysicsDecomp::Request::assignData(LLModel* mdl)
{
    if (!mdl)
    {
        return;
    }

    U16 index_offset = 0;
    U16 tri[3]{};

    mPositions.clear();
    mIndices.clear();
    mBBox[1] = LLVector3(F32_MIN, F32_MIN, F32_MIN);
    mBBox[0] = LLVector3(F32_MAX, F32_MAX, F32_MAX);

    //queue up vertex positions and indices
    for (S32 i = 0; i < mdl->getNumVolumeFaces(); ++i)
    {
        const LLVolumeFace& face = mdl->getVolumeFace(i);
        if (mPositions.size() + face.mNumVertices > 65535)
        {
            continue;
        }

        for (S32 j = 0; j < face.mNumVertices; ++j)
        {
            mPositions.push_back(LLVector3(face.mPositions[j].getF32ptr()));
            for (U32 k = 0 ; k < 3 ; k++)
            {
                mBBox[0].mV[k] = llmin(mBBox[0].mV[k], mPositions[j].mV[k]);
                mBBox[1].mV[k] = llmax(mBBox[1].mV[k], mPositions[j].mV[k]);
            }
        }

        updateTriangleAreaThreshold();

        for (S32 j = 0; j+2 < face.mNumIndices; j += 3)
        {
            tri[0] = face.mIndices[j] + index_offset ;
            tri[1] = face.mIndices[j + 1] + index_offset;
            tri[2] = face.mIndices[j + 2] + index_offset;

            if (isValidTriangle(tri[0], tri[1], tri[2]))
            {
                mIndices.emplace_back(tri[0]);
                mIndices.emplace_back(tri[1]);
                mIndices.emplace_back(tri[2]);
            }
        }

        index_offset += face.mNumVertices;
    }
}

void LLPhysicsDecomp::Request::updateTriangleAreaThreshold()
{
    F32 range = mBBox[1].mV[0] - mBBox[0].mV[0] ;
    range = llmin(range, mBBox[1].mV[1] - mBBox[0].mV[1]) ;
    range = llmin(range, mBBox[1].mV[2] - mBBox[0].mV[2]) ;

    mTriangleAreaThreshold = llmin(0.0002f, range * 0.000002f) ;
}

//check if the triangle area is large enough to qualify for a valid triangle
bool LLPhysicsDecomp::Request::isValidTriangle(U16 idx1, U16 idx2, U16 idx3)
{
    LLVector3 a = mPositions[idx2] - mPositions[idx1] ;
    LLVector3 b = mPositions[idx3] - mPositions[idx1] ;
    F32 c = a * b ;

    return ((a*a) * (b*b) - c * c) > mTriangleAreaThreshold ;
}

void LLPhysicsDecomp::Request::setStatusMessage(const std::string& msg)
{
    mStatusMessage = msg;
}

void LLMeshRepository::buildPhysicsMesh(LLModel::Decomposition& decomp)
{
    decomp.mMesh.resize(decomp.mHull.size());

    for (size_t i = 0; i < decomp.mHull.size(); ++i)
    {
        LLCDHull hull;
        hull.mNumVertices = static_cast<int>(decomp.mHull[i].size());
        hull.mVertexBase = decomp.mHull[i][0].mV;
        hull.mVertexStrideBytes = 12;

        LLCDMeshData mesh;
        LLCDResult res = LLCD_OK;
        if (LLConvexDecomposition::getInstance() != NULL)
        {
            res = LLConvexDecomposition::getInstance()->getMeshFromHull(&hull, &mesh);
        }
        if (res == LLCD_OK)
        {
            get_vertex_buffer_from_mesh(mesh, decomp.mMesh[i]);
        }
    }

    if (!decomp.mBaseHull.empty() && decomp.mBaseHullMesh.empty())
    { //get mesh for base hull
        LLCDHull hull;
        hull.mNumVertices = static_cast<int>(decomp.mBaseHull.size());
        hull.mVertexBase = decomp.mBaseHull[0].mV;
        hull.mVertexStrideBytes = 12;

        LLCDMeshData mesh;
        LLCDResult res = LLCD_OK;
        if (LLConvexDecomposition::getInstance() != NULL)
        {
            res = LLConvexDecomposition::getInstance()->getMeshFromHull(&hull, &mesh);
        }
        if (res == LLCD_OK)
        {
            get_vertex_buffer_from_mesh(mesh, decomp.mBaseHullMesh);
        }
    }
}


bool LLMeshRepository::meshUploadEnabled()
{
    LLViewerRegion *region = gAgent.getRegion();
    // <FS:Ansariel> Use faster LLCachedControls for frequently visited locations
    //if(gSavedSettings.getBOOL("MeshEnabled") &&
    static LLCachedControl<bool> meshEnabled(gSavedSettings, "MeshEnabled");
    if(meshEnabled &&
    // </FS:Ansariel>
       region)
    {
        return region->meshUploadEnabled();
    }
    return false;
}

bool LLMeshRepository::meshRezEnabled()
{
    static LLCachedControl<bool> mesh_enabled(gSavedSettings, "MeshEnabled");
// <FS:Beq> FIRE-35602 etc - Mesh not appearing after TP/login (opensim only)
// For OpenSim there is still an outside chance that mesh rezzing is disabled on the sim/region
// restore the old behaviour but keep the bias to mesh_enabled == true in the underlying checks.
#ifdef OPENSIM
    if (LLGridManager::instance().isInOpenSim())
    {
        if (LLViewerRegion* region = gAgent.getRegion(); mesh_enabled && region)
        {
            return region->meshRezEnabled();
        }
    }
#endif // OPENSIM
// </FS:Beq>
    return mesh_enabled;
}

// Threading:  main thread only
// static
void LLMeshRepository::metricsStart()
{
    ++metrics_teleport_start_count;
    sQuiescentTimer.start(0);
}

// Threading:  main thread only
// static
void LLMeshRepository::metricsStop()
{
    sQuiescentTimer.stop(0);
}

// Threading:  main thread only
// static
void LLMeshRepository::metricsProgress(unsigned int this_count)
{
    static bool first_start(true);

    if (first_start)
    {
        metricsStart();
        first_start = false;
    }
    sQuiescentTimer.ringBell(0, this_count);
}

// Threading:  main thread only
// static
void LLMeshRepository::metricsUpdate()
{
    F64 started, stopped;
    U64 total_count(U64L(0)), user_cpu(U64L(0)), sys_cpu(U64L(0));

    if (sQuiescentTimer.isExpired(0, started, stopped, total_count, user_cpu, sys_cpu))
    {
        LLSD metrics;

        metrics["reason"] = "Mesh Download Quiescent";
        metrics["scope"] = metrics_teleport_start_count > 1 ? "Teleport" : "Login";
        metrics["start"] = started;
        metrics["stop"] = stopped;
        metrics["fetches"] = LLSD::Integer(total_count);
        metrics["teleports"] = LLSD::Integer(metrics_teleport_start_count);
        metrics["user_cpu"] = double(user_cpu) / 1.0e6;
        metrics["sys_cpu"] = double(sys_cpu) / 1.0e6;
        LL_INFOS(LOG_MESH) << "EventMarker " << metrics << LL_ENDL;
    }
}

// Threading:  main thread only
// static
void teleport_started()
{
    LLMeshRepository::metricsStart();
}


void on_new_single_inventory_upload_complete(
    LLAssetType::EType asset_type,
    LLInventoryType::EType inventory_type,
    const std::string inventory_type_string,
    const LLUUID& item_folder_id,
    const std::string& item_name,
    const std::string& item_description,
    const LLSD& server_response,
    S32 upload_price)
{
    bool success = false;

    if (upload_price > 0)
    {
        // this upload costed us L$, update our balance
        // and display something saying that it cost L$
        LLStatusBar::sendMoneyBalanceRequest();

        // <FS:Ansariel> FIRE-10628 - Option to supress upload cost notification
        if (gSavedSettings.getBOOL("FSShowUploadPaymentToast"))
        {
        LLSD args;
        args["AMOUNT"] = llformat("%d", upload_price);
        LLNotificationsUtil::add("UploadPayment", args);
        }
        // </FS:Ansariel>
    }

    if (item_folder_id.notNull())
    {
        U32 everyone_perms = PERM_NONE;
        U32 group_perms = PERM_NONE;
        U32 next_owner_perms = PERM_ALL;
        if (server_response.has("new_next_owner_mask"))
        {
            // The server provided creation perms so use them.
            // Do not assume we got the perms we asked for in
            // since the server may not have granted them all.
            everyone_perms = server_response["new_everyone_mask"].asInteger();
            group_perms = server_response["new_group_mask"].asInteger();
            next_owner_perms = server_response["new_next_owner_mask"].asInteger();
        }
        else
        {
            // The server doesn't provide creation perms
            // so use old assumption-based perms.
            if (inventory_type_string != "snapshot")
            {
                next_owner_perms = PERM_MOVE | PERM_TRANSFER;
            }
        }

        LLPermissions new_perms;
        new_perms.init(
            gAgent.getID(),
            gAgent.getID(),
            LLUUID::null,
            LLUUID::null);

        new_perms.initMasks(
            PERM_ALL,
            PERM_ALL,
            everyone_perms,
            group_perms,
            next_owner_perms);

        U32 inventory_item_flags = 0;
        if (server_response.has("inventory_flags"))
        {
            inventory_item_flags = (U32)server_response["inventory_flags"].asInteger();
            if (inventory_item_flags != 0)
            {
                LL_INFOS() << "inventory_item_flags " << inventory_item_flags << LL_ENDL;
            }
        }
        S32 creation_date_now = (S32)time_corrected();
        LLPointer<LLViewerInventoryItem> item = new LLViewerInventoryItem(
            server_response["new_inventory_item"].asUUID(),
            item_folder_id,
            new_perms,
            server_response["new_asset"].asUUID(),
            asset_type,
            inventory_type,
            item_name,
            item_description,
            LLSaleInfo::DEFAULT,
            inventory_item_flags,
            creation_date_now);

        gInventory.updateItem(item);
        gInventory.notifyObservers();
        success = true;

        LLFocusableElement* focus = gFocusMgr.getKeyboardFocus();

        // Show the preview panel for textures and sounds to let
        // user know that the image (or snapshot) arrived intact.
        LLInventoryPanel* panel = LLInventoryPanel::getActiveInventoryPanel(false);
        if (panel)
        {

            panel->setSelection(
                server_response["new_inventory_item"].asUUID(),
                TAKE_FOCUS_NO);
        }
        else
        {
            LLInventoryPanel::openInventoryPanelAndSetSelection(true, server_response["new_inventory_item"].asUUID(), true, false, true);
        }

        // restore keyboard focus
        gFocusMgr.setKeyboardFocus(focus);
    }
    else
    {
        LL_WARNS() << "Can't find a folder to put it in" << LL_ENDL;
    }

    // Todo: This is mesh repository code, is following code really needed?
    // remove the "Uploading..." message
    LLUploadDialog::modalUploadFinished();

    // Let the Snapshot floater know we have finished uploading a snapshot to inventory.
    LLFloater* floater_snapshot = LLFloaterReg::findInstance("snapshot");
    if (asset_type == LLAssetType::AT_TEXTURE && floater_snapshot)
    {
        floater_snapshot->notify(LLSD().with("set-finished", LLSD().with("ok", success).with("msg", "inventory")));
    }
}
