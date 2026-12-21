// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual fetched-texture queue and display handoff. The GL
// context fixture tests real shared contexts. Here the fence is scripted
// so timeout, stale storage and failure can be forced deterministically.
#include "lltexturetransfer.h"
#include <atomic>
#include <cassert>
#include <cstring>
#include <functional>
#include <iostream>
#include <mutex>
#include <queue>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>

#define LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE ((void)0)
#define LL_PROFILER_GPU_COLLECT ((void)0)
#define llassert assert
using U8=unsigned char;
using S8=signed char;
using S32=int;
using U32=unsigned;
using U64=std::uint64_t;
using F32=float;
using LLUUID=U32;
using LLGLuint=U32;
using GLenum=U32;
using GLsizei=int;
using GLsync=void*;
using LLMutex=std::mutex;
struct LLMutexLock : std::lock_guard<LLMutex>
{
    explicit LLMutexLock(LLMutex* mutex) : std::lock_guard<LLMutex>(*mutex) {}
};
namespace LLThread { int currentID() { return 7; } }
namespace LLImageGLThread { bool sEnabledTextures=true; }
const auto display=std::this_thread::get_id();
bool on_main_thread() { return std::this_thread::get_id()==display; }
struct LLTimer
{
    float elapsed=0;
    float getElapsedTimeF32() { return elapsed+=0.0001f; }
};
template<class T> T llmin(T lhs,T rhs) { return lhs < rhs ? lhs : rhs; }
template<class T> struct LLPointer
{
    T* p{};
    LLPointer(T* t=nullptr) : p(t) {}
    T* get() const { return p; }
    const T* operator->() const { return p; }
    T* operator->() { return p; }
    bool operator<(const LLPointer& other) const { return std::less<T*>{}(p, other.p); }
    T& operator*() const { return *p; }
    operator T*() const { return p; }
};
struct Queue
{
    bool accept=true;
    std::deque<std::function<void()>> work;
    bool tryPost(std::function<void()> job)
    {
        if (accept) work.push_back(std::move(job));
        return accept;
    }
    void run()
    {
        std::thread worker([this] {
            for (auto& job : work) job();
            work.clear();
        });
        worker.join();
    }
};
struct LLImageRaw
{
    int width=4,height=4;
    int getWidth() const { return width; }
    int getHeight() const { return height; }
    int getDataSize() const { return width*height*4; }
    U8 bytes[64]{};
    U8* getData() { return bytes; }
};
struct LLImageDataSharedLock { explicit LLImageDataSharedLock(const LLImageRaw*) {} };
namespace LL
{
    std::shared_ptr<Queue> general;
    struct WorkQueue { static auto getInstance(const char*) { return general; } };
    struct ThreadPool { static int getWidth(const char*,int) { return 3; } };
}
bool cache_busy=false;
struct LLMutexTrylock
{
    explicit LLMutexTrylock(LLMutex*) {}
    bool isLocked() const { return !cache_busy; }
};
struct LLTextureCache
{
    LLImageRaw raw;
    LLMutex mutex;
    LLMutex* getFastCacheMutex() { return &mutex; }
    LLImageRaw* readFromFastCache(U32 id, S32& discard)
    {
        assert(!on_main_thread());
        discard=3;
        return id%2 ? &raw : nullptr;
    }
};
struct LLAppViewer
{
    static LLTextureCache* getTextureCache() { static LLTextureCache cache; return &cache; }
};
struct
{
    bool mInited=true,mIsNVIDIA=false,mIsDisabled=false;
    float mGLVersion=4.6f;
} gGLManager;
thread_local struct Unit
{
    U32 name{};
    U32 getCurrentTexUnitIndex() const { return 0; }
    Unit* getTexUnit(U32) { return this; }
    U32 getCurrTexture() const { return name; }
} gGL;
enum : U32 { GL_UNSIGNED_BYTE=1, GL_SYNC_GPU_COMMANDS_COMPLETE, GL_TIMEOUT_EXPIRED,
             GL_ALREADY_SIGNALED, GL_CONDITION_SATISFIED, GL_WAIT_FAILED };
U32 waitResult=GL_TIMEOUT_EXPIRED;
std::atomic<int> fences{0},discarded{0};
void glFlush() { assert(!on_main_thread()); }
GLsync glFenceSync(U32,U32) { ++fences; return &fences; }
void glDeleteSync(GLsync) { assert(on_main_thread()); --fences; }
void glDeleteTextures(int,U32*) { assert(on_main_thread()); ++discarded; }
GLenum glClientWaitSync(GLsync sync,int flags,U64 timeout)
{
    assert(on_main_thread() && sync && !flags && !timeout);
    return waitResult;
}

class LLImageGL
{
public:
    struct TextureBytes { U64 estimated,exact; };
    static U64 dataFormatBytes(U32 format,U32 w,U32 h) { return U64(w)*h*format; }
    static TextureBytes getTextureBytes();
    static U64 getTextureBytesAllocated();
    static U64 getTextureBytesAllocatedExact();
    inline static U32 sFrameCount{};
    static void deleteTextures(int,const U32*);
    static void updateClass();
    enum class AlphaCoverage { Unknown, HasNonzero, AllZero };
    class Upload;
    struct Mask { std::unique_ptr<U8[]> mask; int width{},height{}; };
    std::shared_ptr<Mask> mPendingPickMask;
    U8* mPickMask=nullptr;
    U32 mTexName=17;
    Upload* mUpload=nullptr;
    bool mExternalTexture=false;
    int mActiveThread{},mPickMaskWidth{},mPickMaskHeight{},mAllowCompression{},mUseMipMaps=1;
    bool mNeedsAlphaAndPickMask=true,mGLTextureCreated=true,mHasExplicitFormat=false;
    int mTarget{},mBindTarget{},mAddressMode{},mFilterOption{},mFormatPrimary{},mFormatInternal{};
    int mFormatType=GL_UNSIGNED_BYTE,mFormatSwapBytes{},mCurrentDiscardLevel=3,mMaxDiscardLevel{};
    int mWidth=32,mHeight=32,mAlphaOffset=3,mAlphaStride=4,mIsMask{},mAutoGenMips{};
    int mHasMipMaps{},mMipLevels{},mTextureMemory{},mCategory{},mLastBindTime{},mTexOptionsDirty{};
    S8 mComponents=4;
    static constexpr int sLastFrameTime=42;
    std::atomic<U64> mContentRevision{0},mPublishedAlpha{0};
    LLImageGL()=default;
    LLImageGL(Upload* upload,const LLImageGL& original);
    ~LLImageGL() { freePickMask(); }
    void init(int mips,int compress) { mUseMipMaps=mips; mAllowCompression=compress; mTexName=0; }
    void setExplicitFormat(int,int,int,int) {}
    void freePickMask() { delete[] mPickMask; mPickMask=nullptr; }
    void invalidateAlphaCoverage() { ++mContentRevision; mPublishedAlpha=0; }
    U64 getContentRevision() const { return mContentRevision.load(std::memory_order_relaxed); }
    void syncTexName(U32 name);
    void publishAlphaCoverage(U32,AlphaCoverage);
    int getFormatType() const { return mFormatType; }
    bool getUseMipMaps() const { return mUseMipMaps!=0; }
    bool createGLTexture(S32,const LLImageRaw*,int,bool,S32);
};
#include "accounting.inc"
#include "retire.inc"
#include "storage.inc"
#include "handoff.inc"

bool LLImageGL::createGLTexture(S32 discard,const LLImageRaw*,int,bool,S32)
{
    assert(!on_main_thread());
    mCurrentDiscardLevel=discard;
    mTexName=81;
    mIsMask=1;
    mPendingPickMask=std::make_shared<Mask>();
    mPendingPickMask->mask=std::make_unique<U8[]>(1);
    mPendingPickMask->mask[0]=6;
    mUpload->mCoverage=AlphaCoverage::AllZero;
    return true;
}

struct LLViewerFetchedTexture
{
    bool mNeedsCreateTexture=false,mCreatePending=false,missing=false,mIsRawImageValid=true;
    bool inCache=true;
    int callbacks=0,loads=0;
    int changes=0,post=0;
    LLUUID id=7;
    mutable LLImageGL image;
    LLImageGL* replacement=nullptr;
    LLImageRaw raw;
    std::weak_ptr<Queue> mMainQueue,mImageQueue;
    LLViewerFetchedTexture()=default;
    explicit LLViewerFetchedTexture(const std::shared_ptr<Queue>& queue)
        :mMainQueue(queue),mImageQueue(queue){}
    bool preCreateTexture() { return true; }
    void scheduleCreateTexture();
    LLImageGL* getGLTexture() const { return replacement ? replacement : &image; }
    LLImageRaw* getRawImage() { return &raw; }
    int getRawImageLevel() const { return 1; }
    int getBoostLevel() const { return 2; }
    S8 getComponents() const { return image.mComponents; }
    LLUUID getID() const { return id; }
    bool isInFastCacheList() const { return inCache; }
    void setInFastCacheList(bool value) { inCache=value; }
    void acceptFastCache(LLImageRaw* entry,S32 discard,float elapsed)
    {
        assert(on_main_thread() && entry && discard==3 && elapsed>0.f);
        if (inCache) { inCache=false; ++loads; }
    }
    void loadFromFastCache() { assert(on_main_thread()); inCache=false; ++loads; }
    std::string getUrl() const { return "local"; }
    bool doLoadedCallbacks() { ++callbacks; return true; }
    void destroyRawImage() { assert(on_main_thread()); }
    bool isMissingAsset() const { return missing; }
    void notifyTextureChange(bool changed)
    {
        assert(on_main_thread() && !changed && image.mTexName==81 && image.mIsMask);
        assert(image.mPickMask && image.mPickMask[0]==6 && image.mCurrentDiscardLevel==1);
        assert(image.mPublishedAlpha==((U64(81)<<8)|2));
        ++changes;
    }
    void postCreateTexture() { assert(changes==1); ++post; mNeedsCreateTexture=false; }
};
struct LLViewerTextureList
{
    struct Streaming;
    std::unique_ptr<Streaming> mStreaming;
    bool mInitialized=true;
    using image_list_t=std::set<LLPointer<LLViewerFetchedTexture>>;
    image_list_t mFastCacheList,mCallbackList;
    LLPointer<LLViewerFetchedTexture> mNextCallback;
    U32 sNumFastCacheReads{};
    F32 updateImagesLoadingFastCache(F32,bool);
    void eraseCallback(LLViewerFetchedTexture*);
    void updateLoadedCallbacks(F32);
    std::queue<LLViewerFetchedTexture*> mCreateTextureList;
    bool submitUpload(LLViewerFetchedTexture*);
    bool uploadBacklog() const;
    bool publishUpload();
};
#include "streaming.inc"
#include "cache.inc"
LLViewerTextureList gTextureList;
#include "schedule.inc"

static void accounting()
{
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        do
        {
            const auto used=LLImageGL::getTextureBytes();
            assert(used.estimated<=4*128 && used.exact<=4*256);
            assert(used.estimated%128==0 && used.exact%256==0);
        } while (!stop.load());
    });
    std::vector<std::thread> writers;
    for (U32 j=1;j<=4;++j)
        writers.emplace_back([j] {
            for (int i=0;i<10000;++i)
            {
                gGL.name=j;
                alloc_tex_image(4,8,4,1);
                gGL.name=j+4;
                alloc_tex_image_exact(4,8,4,2);
                free_tex_image(j);
                free_cur_tex_image();
            }
        });
    for (auto& writer : writers) writer.join();
    stop=true;
    reader.join();
    assert(!LLImageGL::getTextureBytesAllocated() && !LLImageGL::getTextureBytesAllocatedExact());
}

int main()
{
    accounting();
    auto queue=std::make_shared<Queue>();
    auto& owner=gTextureList;
    owner.mStreaming=std::make_unique<LLViewerTextureList::Streaming>();
    auto& jobs=owner.mStreaming->uploads;
    auto clear=[&] {
        assert(fences==0 && !jobs.size() && !jobs.reserved().cpu && !jobs.reserved().gpu);
        while (!owner.mCreateTextureList.empty()) owner.mCreateTextureList.pop();
        owner.mStreaming->deferred=false;
    };
    for (int i=0;i<4;++i)
    {
        LLViewerFetchedTexture t(queue);
        LLImageGLThread::sEnabledTextures=i!=0;
        if (i==1) t.mMainQueue.reset();
        queue->accept=i!=2;
        t.scheduleCreateTexture();
        t.scheduleCreateTexture();
        if (i<3)
        {
            assert(t.mCreatePending && t.mNeedsCreateTexture && owner.mCreateTextureList.size()==1);
            assert(queue->work.empty());
        }
        else
        {
            assert(jobs.size()==1 && !t.mCreatePending && !owner.publishUpload());
            queue->run();
            assert(!owner.publishUpload() && fences==1);
            assert(t.image.mCurrentDiscardLevel==3 && t.image.mTexName==17 && !t.image.mPickMask);
            assert(jobs.reserved().gpu==84 && jobs.reserved().cpu>=64);
            waitResult=GL_CONDITION_SATISFIED;
            assert(owner.publishUpload() && sPendingDeletes.size()==1 && t.post==1 && t.changes==1);
            assert(!owner.publishUpload() && !t.mNeedsCreateTexture);
        }
        clear();
    }
    {
        LLViewerFetchedTexture stale(queue),failed(queue),dropped(queue);
        stale.scheduleCreateTexture();
        failed.scheduleCreateTexture();
        queue->run();
        stale.image.syncTexName(47);
        stale.image.publishAlphaCoverage(47,LLImageGL::AlphaCoverage::HasNonzero);
        assert(owner.publishUpload() && !stale.post && stale.image.mTexName==47 && !stale.mIsRawImageValid);
        assert(stale.image.mPublishedAlpha==((U64(47)<<8)|1) && !stale.image.mPickMask);
        waitResult=GL_WAIT_FAILED;
        assert(owner.publishUpload() && failed.mCreatePending && failed.image.mTexName==17);
        dropped.scheduleCreateTexture();
        queue->work.clear(); // target shut down without running an accepted job
        assert(owner.publishUpload() && dropped.mCreatePending);
        LLViewerFetchedTexture superseded(queue);
        superseded.scheduleCreateTexture();
        queue->work.clear();
        superseded.image.syncTexName(48);
        assert(owner.publishUpload() && !superseded.mCreatePending && !superseded.mNeedsCreateTexture);
        assert(discarded==2);
        clear();
    }
    {
        std::deque<LLViewerFetchedTexture> images;
        for (int i=0;i<129;++i)
            images.emplace_back(queue).scheduleCreateTexture();
        assert(owner.uploadBacklog() && jobs.size()==128 && queue->work.size()==128);
        assert(images.back().mCreatePending && owner.mCreateTextureList.size()==1);
        queue->run();
        waitResult=GL_ALREADY_SIGNALED;
        for (int i=0;i<128;++i) assert(owner.publishUpload());
        clear();
    }
    {
        LLViewerFetchedTexture large(queue),second(queue);
        assert(jobs.submit(queue.get(), {32ull<<20, 85ull<<20}, &large)==render::texture::Admission::submitted);
        assert(jobs.submit(queue.get(), {32ull<<20, 16ull<<20}, &second)==render::texture::Admission::busy);
        assert(jobs.submit(queue.get(), {65ull<<20, 1}, &second)==render::texture::Admission::busy);
        assert(jobs.submit(queue.get(), {128ull<<20, 1}, &second)==render::texture::Admission::fallback);
        std::thread late([&] { queue->run(); });
        jobs.shutdown();
        late.join();
        assert(large.image.mTexName==17 && !large.post);
        clear();
    }
    const render::texture::Slice slice(0.005f);
    assert(slice.remaining(0.006f)==0.f && slice.remaining(0.004f,0.65f)==0.f);
    assert(slice.remaining(0.003f)>0.f && slice.reclaimMinimum(99999)==32);
    {
        LL::general=std::make_shared<Queue>();
        std::vector<LLViewerFetchedTexture> images(129);
        for (auto& image : images)
        {
            owner.mFastCacheList.insert(&image);
            owner.mCallbackList.insert(&image);
        }
        owner.updateImagesLoadingFastCache(1.f,true);
        assert(owner.mFastCacheList.size()==1 && LL::general->work.size()==1);
        owner.updateImagesLoadingFastCache(1.f,true);
        assert(!owner.sNumFastCacheReads);
        images.front().loadFromFastCache(); // inspector wins the race
        LL::general->run();
        owner.updateImagesLoadingFastCache(0.f,true);
        assert(owner.sNumFastCacheReads==1 && owner.mStreaming->cache.size()==1);
        LL::general->accept=false;
        cache_busy=true;
        owner.updateImagesLoadingFastCache(1.f,true);
        assert(owner.sNumFastCacheReads==128 && owner.mFastCacheList.empty());
        assert(!images.back().inCache && !images.back().loads); // rejected job skips display IO
        images.back().setInFastCacheList(true);
        owner.mFastCacheList.insert(&images.back());
        owner.updateImagesLoadingFastCache(1.f,false);
        assert(owner.mFastCacheList.size()==1); // explicit startup fallback skips a busy file
        cache_busy=false;
        owner.updateImagesLoadingFastCache(1.f,false);
        assert(owner.sNumFastCacheReads==129 && owner.mFastCacheList.empty());
        assert(owner.mStreaming->cache.reserved().cpu==0);
        for (size_t i=0;i<images.size();++i) owner.updateLoadedCallbacks(0.f);
        for (auto& image : images)
        {
            assert(image.loads==1 && image.callbacks==1);
            owner.eraseCallback(&image);
        }
        assert(!owner.mNextCallback);
    }
    {
        LL::general->accept=true;
        LLViewerFetchedTexture updated,replaced,renamed,fresh;
        LLImageGL replacement;
        owner.mFastCacheList={&updated,&replaced,&renamed,&fresh};
        owner.updateImagesLoadingFastCache(1.f,true);
        LL::general->run();
        updated.image.syncTexName(49);
        replaced.replacement=&replacement;
        renamed.id=9;
        owner.updateImagesLoadingFastCache(1.f,true);
        assert(!updated.loads && !replaced.loads && !renamed.loads && fresh.loads==1);
        assert(!updated.inCache && !replaced.inCache && !renamed.inCache && !fresh.inCache);
    }
    releaseTextureDeletes();
    alloc_named_tex_image(77, 4, 8, 4, 1);
    const U32 name=77;
    LLImageGL::deleteTextures(1,&name);
    waitResult=GL_TIMEOUT_EXPIRED;
    for (int i=0;i<9;++i) LLImageGL::updateClass();
    assert(fences==1 && LLImageGL::getTextureBytesAllocated()==128);
    waitResult=GL_ALREADY_SIGNALED;
    LLImageGL::updateClass();
    assert(!fences && !LLImageGL::getTextureBytesAllocated());
    waitResult=GL_TIMEOUT_EXPIRED;
    for (U32 n=1024;n<1056;++n)
    {
        alloc_named_tex_image(n, 4, 8, 4, 1);
        LLImageGL::deleteTextures(1,&n);
        LLImageGL::updateClass();
        assert(fences<=4);
    }
    releaseTextureDeletes();
    assert(!fences && !LLImageGL::getTextureBytesAllocated());
    std::cout << "PASS 40k concurrent allocation pairs, private alpha/pick publication, late/stale fences, "
                 "128 upload slots, CPU/GPU overflow, fallback and shutdown\n";
}
