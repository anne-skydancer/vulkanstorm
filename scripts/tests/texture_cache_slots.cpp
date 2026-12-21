// SPDX-License-Identifier: GPL-3.0-or-later
// Run the viewer's slot reservation, publication and read methods against a
// single reusable disk slot. A scripted APR file allows short and failed IO.
#include "../../indra/newview/lltexturecachefast.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#define LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE ((void)0)
#define LL_PROFILE_ZONE_NAMED(name) ((void)0)
#define LL_PROFILE_ZONE_NAMED_CATEGORY_TEXTURE(name) ((void)0)
#define LL_WARNS() std::cerr
#define LL_ERRS() std::cerr
#define LL_ENDL std::endl
using S32=std::int32_t;
using U32=std::uint32_t;
using U8=unsigned char;
using LLUUID=unsigned;
using LLMutex=std::recursive_mutex;
struct LLMutexLock : std::lock_guard<LLMutex>
{
    explicit LLMutexLock(LLMutex* m) : std::lock_guard<LLMutex>(*m) {}
};
struct LLMutexTrylock : std::unique_lock<LLMutex>
{
    explicit LLMutexTrylock(LLMutex* m) : std::unique_lock<LLMutex>(*m,std::try_to_lock) {}
    bool isLocked() const { return owns_lock(); }
};
const auto display=std::this_thread::get_id();
bool on_main_thread() { return std::this_thread::get_id()==display; }
constexpr S32 TEXTURE_CACHE_ENTRY_SIZE=600, TEXTURE_FAST_CACHE_ENTRY_OVERHEAD=16;
constexpr S32 TEXTURE_FAST_CACHE_DATA_SIZE=1024, TEXTURE_FAST_CACHE_ENTRY_SIZE=1040;
constexpr S32 MAX_IMAGE_SIZE=4096, MAX_DISCARD_LEVEL=5, APR_SET=0, APR_SUCCESS=0;
constexpr auto llmax=[](int a,int b) { return std::max(a,b); };
constexpr auto llmin=[](int a,int b) { return std::min(a,b); };
void* ll_aligned_malloc_16(S32 n) { return std::malloc(n); }
void ll_aligned_free_16(void* p) { std::free(p); }
template<class T> struct LLPointer : std::shared_ptr<T>
{
    LLPointer(T* ptr=nullptr) : std::shared_ptr<T>(ptr) {}
    bool isNull() const { return !*this; }
};
struct LLImageRaw
{
    S32 w,h,c;
    std::vector<U8> bytes;
    explicit LLImageRaw(U8 value) : w(16),h(16),c(4),bytes(1024,value) {}
    LLImageRaw(U8* source,S32 x,S32 y,S32 comps,bool)
        : w(x),h(y),c(comps),bytes(source,source+x*y*comps) { std::free(source); }
    LLImageRaw* duplicate() const { return new LLImageRaw(*this); }
    bool scale(S32 x,S32 y,bool=true) { w=x; h=y; bytes.resize(w*h*c); return true; }
    S32 getWidth() const { return w; }
    S32 getHeight() const { return h; }
    S32 getComponents() const { return c; }
    bool isBufferInvalid() const { return bytes.empty(); }
    U8* getData() { return bytes.data(); }
};
struct LLImageDataSharedLock { explicit LLImageDataSharedLock(const LLPointer<LLImageRaw>&) {} };
struct LLAPRFile
{
    std::array<U8,1040> bytes{};
    S32 pos=0;
    bool failSeek=false,shortWrite=false,failClose=false,shortRead=false;
    std::function<void()> afterData;
    S32 seek(S32, S32 offset) { return failSeek ? -1 : (pos=offset); }
    S32 write(const void* src,S32 size)
    {
        if (shortWrite) --size;
        assert(pos>=0 && pos+size<=S32(bytes.size()));
        std::memcpy(bytes.data()+pos,src,size);
        pos+=size;
        return size;
    }
    S32 read(void* dst,S32 size)
    {
        if (shortRead) --size;
        assert(pos>=0 && pos+size<=S32(bytes.size()));
        std::memcpy(dst,bytes.data()+pos,size);
        pos+=size;
        if (size==1024 && afterData) afterData();
        return size;
    }
    static S32 readEx(LLAPRFile* header,void* dst,S32 offset,S32 size,void*)
    {
        return header->seek(APR_SET,offset)==offset ? header->read(dst,size) : 0;
    }
    S32 close() { return failClose ? -1 : APR_SUCCESS; }
};
struct LLTextureCache
{
    struct EntriesInfo { unsigned count=1; } mHeaderEntriesInfo;
    struct Entry { LLUUID mID=0; S32 mImageSize=0,mBodySize=0; unsigned mTime=0; };
    LLMutex mFastCacheMutex,mHeaderIDMapMutex,mHeaderMutex;
    LLAPRFile header,file;
    LLAPRFile* mFastCachep=&file;
    LLAPRFile* mHeaderEntriesFileName=&header;
    void* mFastCachePoolp=nullptr;
    U8 mFastCachePadBuffer[1040]{};
    using id_map_t=std::map<LLUUID,S32>;
    id_map_t mHeaderIDMap;
    std::map<LLUUID,S32> mTexturesSizeMap;
    std::set<S32> mUpdatedEntryMap,mFreeList;
    bool mReadOnly=false,mDoPurge=false;
    int mTexturesSizeTotal=0,sCacheMaxTexturesSize=4096;
    void setReadOnly(bool b) { mReadOnly=b; }
    void lockHeaders() { mHeaderMutex.lock(); }
    void unlockHeaders() { mHeaderMutex.unlock(); }
    void clearCorruptedCache() { mHeaderIDMap.clear(); }
    void openFastCache() {}
    void closeFastCache(bool=false) {}
    void closeHeaderEntriesFile() {}
    LLAPRFile* openHeaderEntriesFile(bool,S32 offset) { header.pos=offset; return &header; }
    Entry diskEntry()
    {
        Entry entry;
        const auto n=LLAPRFile::readEx(&header,&entry,sizeof(EntriesInfo),sizeof(Entry),nullptr);
        assert(n==sizeof(Entry));
        return entry;
    }
    void readHeaderCache()
    {
        auto entry=diskEntry();
        mHeaderIDMap.clear();
        if (entry.mImageSize>entry.mBodySize) mHeaderIDMap[entry.mID]=0;
        else mFreeList.insert(0);
    }
    S32 getHeaderCacheEntry(LLUUID id,Entry& entry)
    {
        if (!mHeaderIDMap.count(id)) return -1;
        entry=diskEntry();
        return 0;
    }
    S32 openAndReadEntry(LLUUID id,Entry& entry,bool)
    {
        LLMutexLock lock(&mHeaderIDMapMutex);
        mHeaderIDMap.clear(); // evict previous owner
        mFreeList.clear();
        entry.mID=id;
        entry.mImageSize=-1;
        return 0;
    }
    void writeEntryToHeaderImmediately(S32&,Entry&,bool=false);
    bool updateEntry(S32&,Entry&,S32,S32);
    S32 reserveHeaderCacheEntry(const LLUUID&,Entry&);
    LLPointer<LLImageRaw> readFastCacheSlot(const LLUUID&,S32&);
    LLPointer<LLImageRaw> readFromFastCache(const LLUUID&,S32&);
    bool writeToFastCache(S32,LLPointer<LLImageRaw>,S32);
    bool store(LLUUID mID,U8 value)
    {
        LLTextureCache* mCache=this;
        S32 idx=-1,mImageSize=700,mDataSize=600,mRawDiscardLevel=3;
        LLPointer<LLImageRaw> mRawImage=new LLImageRaw(value);
        bool done=false;
#include "slot_worker.inc"
        return !done && idx>=0 && !alreadyCached;
    }
};
#include "slot.inc"

int main()
{
    LLTextureCache cache;
    S32 discard=-1;
    assert(cache.store(1,11));
    auto old=cache.readFromFastCache(1,discard);
    assert(old && discard==3 && old->bytes.back()==11);
    LLTextureCache::Entry pending;
    S32 index=cache.reserveHeaderCacheEntry(2,pending);
    assert(index==0 && cache.diskEntry().mImageSize<0 && cache.diskEntry().mID==0);
    cache.readHeaderCache(); // concurrent lazy purge
    assert(!cache.readFromFastCache(1,discard) && !cache.readFromFastCache(2,discard));
    assert(cache.writeToFastCache(index,new LLImageRaw(22),3));
    assert(!cache.readFromFastCache(2,discard));
    cache.updateEntry(index,pending,700,600);
    assert(cache.mFreeList.empty() && cache.readFromFastCache(2,discard)->bytes.back()==22);
    assert(old->bytes.back()==11); // detached worker result
    for (bool* failure : {&cache.file.shortWrite,&cache.file.failSeek,&cache.file.failClose})
    {
        *failure=true;
        assert(!cache.store(3,33));
        *failure=false;
        cache.readHeaderCache();
        assert(cache.mFreeList.count(0) && !cache.readFromFastCache(2,discard) && !cache.readFromFastCache(3,discard));
        assert(cache.store(2,22));
    }
    for (bool* failure : {&cache.file.shortRead,&cache.file.failSeek})
    {
        *failure=true;
        assert(!cache.readFromFastCache(2,discard));
        *failure=false;
    }
    for (auto* mutex : {&cache.mFastCacheMutex,&cache.mHeaderIDMapMutex})
    {
        std::promise<void> locked,release;
        auto allow=release.get_future();
        std::thread worker([&] { LLMutexLock lock(mutex); locked.set_value(); allow.wait(); });
        locked.get_future().wait();
        assert(!cache.readFromFastCache(2,discard)); // a blocking read would hang
        release.set_value();
        worker.join();
    }
    auto read=std::async(std::launch::async,[&] { return cache.readFromFastCache(2,discard); });
    assert(read.get()->bytes.back()==22);
    cache.mReadOnly=true;
    assert(cache.readFromFastCache(2,discard));
    cache.file.afterData=[&] {
        auto entry=cache.diskEntry();
        entry.mID=3;
        cache.writeEntryToHeaderImmediately(index,entry);
    };
    assert(!cache.readFromFastCache(2,discard)); // owner changed during read
    assert(!cache.readFromFastCache(2,discard)); // stale second-viewer map
    std::cout << "PASS fast-cache slot reuse, reload, failed IO, display contention and shared ownership\n";
}
