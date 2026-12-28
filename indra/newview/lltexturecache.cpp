/**
 * @file lltexturecache.cpp
 * @brief Object which handles local texture caching
 *
 * $LicenseInfo:firstyear=2000&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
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

#include "lltexturecache.h"
#include "lltexturecachefast.h"
#include "lltexturestore.h"

#include "llapr.h"
#include "lldir.h"
#include "llimage.h"
#include "llimagej2c.h" // for version control
#include "llmemory.h"

#ifdef LL_USESYSTEMLIBS
# include <zlib.h>
#else
# include "zlib-ng/zlib.h"
#endif

//note: there is no good to define 1024 for TEXTURE_CACHE_ENTRY_SIZE while FIRST_PACKET_SIZE is 600 on sim side.
const S32 TEXTURE_CACHE_ENTRY_SIZE = FIRST_PACKET_SIZE;//1024;

// <Vulkanstorm>
namespace
{
    enum { READ = 0, WRITE = 1 }; // the param of a request

    constexpr S32 SMALL_PICTURE_SIZE = 16 * 16 * 4;

    constexpr U64 TEXTURES_MAX_SIZE = 8ULL * 1024 * 1024 * 1024;
    constexpr U32 TEXTURES_LINES = 256 * 1024;                  // 16 MB of index
    constexpr U64 SCULPT_MAPS_MAX_SIZE = 128ULL * 1024 * 1024;  // about 10,000 maps of 64 x 64
    constexpr U32 SCULPT_MAPS_LINES = 16 * 1024;
    // A larger map stays in textures.store only: a few of them would push out all the others.
    constexpr U64 SCULPT_MAP_MAX_BYTES = 1024 * 1024;

    constexpr F32 FLUSH_INTERVAL = 60.f; // seconds

    const char* const CACHE_DIR = "texturecache";

    U32 checksum(U32 so_far, const void* data, size_t bytes)
    {
        return (U32)crc32(so_far, (const Bytef*)data, (uInt)bytes);
    }

    U32 now()
    {
        return (U32)time(NULL);
    }

    LLTextureStore::Id store_id(const LLUUID& id)
    {
        LLTextureStore::Id key;
        static_assert(sizeof(key) == sizeof(id.mData), "a UUID has 16 bytes");
        memcpy(key.data(), id.mData, sizeof(id.mData));
        return key;
    }

    bool open_store(LLTextureStore& store, ELLPath location, const char* file_name, U64 max_size, U32 lines, bool read_only)
    {
        const std::string name = gDirUtilp->getExpandedFilename(location, CACHE_DIR, file_name);
#if LL_WINDOWS
        const std::filesystem::path path(ll_convert<std::wstring>(name));
#else
        const std::filesystem::path path(name);
#endif
        // The small pictures are what this decoder made of each texture's first version.
        if (!store.open(path, max_size, lines, LLImageJ2C::getEngineInfo(), now(), read_only))
        {
            LL_WARNS("TextureCache") << "Cannot use " << name << ", nothing is kept in it" << LL_ENDL;
            return false;
        }
        LL_INFOS("TextureCache") << name << ": " << store.entries() << " entries, " << store.bytesUsed() / (1024 * 1024) << " of "
                                 << store.bytesLimit() / (1024 * 1024) << " MB" << LL_ENDL;
        return true;
    }

    // The picture shown while a texture that was seen before loads: its first version, 16 x 16 or less.
    // `pixels` holds SMALL_PICTURE_SIZE bytes.
    LLTextureStore::Picture make_small_picture(LLPointer<LLImageRaw> raw, S32 discardlevel, U8* pixels)
    {
        LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
        LLTextureStore::Picture picture;
        LLImageDataSharedLock lock(raw);

        S32 w = raw->getWidth();
        S32 h = raw->getHeight();
        const S32 c = raw->getComponents();

        // Search for a discard level that will fit
        S32 i = 0;
        while (((w >> i) * (h >> i) * c) > SMALL_PICTURE_SIZE)
        {
            ++i;
        }
        w >>= i;
        h >>= i;
        if (w <= 0 || h <= 0 || c <= 0)
        {
            return picture; // too narrow to be halved that often
        }
        const size_t bytes = (size_t)w * (size_t)h * (size_t)c;
        if (i)
        {
            // Make a duplicate to keep the original raw image untouched.
            raw = raw->duplicate();
            if (raw->isBufferInvalid())
            {
                LL_WARNS("TextureCache") << "Invalid image duplicate buffer" << LL_ENDL;
                return picture;
            }
            raw->scale(w, h);
        }

        memcpy(pixels, raw->getData(), bytes);
        picture.mWidth = (U16)w;
        picture.mHeight = (U16)h;
        picture.mComponents = (U8)c;
        picture.mLevel = (U8)(discardlevel + i);
        picture.mPixels = pixels;
        return picture;
    }
}
// </Vulkanstorm>

class LLTextureCacheWorker : public LLWorkerClass
{
    friend class LLTextureCache;

public:
    LLTextureCacheWorker(LLTextureCache* cache, const LLUUID& id,
                         const U8* data, S32 datasize, S32 offset,
                         S32 imagesize, // for writes
                         LLTextureCache::Responder* responder)
        : LLWorkerClass(cache, "LLTextureCacheWorker"),
          mID(id),
          mCache(cache),
          mReadData(NULL),
          mWriteData(data),
          mDataSize(datasize),
          mOffset(offset),
          mImageSize(imagesize),
          mImageFormat(IMG_CODEC_J2C),
          mImageLocal(false),
          mSuccess(false),
          mResponder(responder)
    {
    }
    ~LLTextureCacheWorker()
    {
        llassert_always(!haveWork());
        ll_aligned_free_16(mReadData);
    }

    // override this interface
    virtual bool doRead() = 0;
    virtual bool doWrite() = 0;

    virtual bool doWork(S32 param); // Called from LLWorkerThread::processRequest()

    handle_t read() { addWork(READ); return mRequestHandle; }
    handle_t write() { addWork(WRITE); return mRequestHandle; }
    bool complete() { return checkWork(); }

private:
    virtual void startWork(S32 param) {} // called from addWork() (MAIN THREAD)
    virtual void finishWork(S32 param, bool completed); // called from finishRequest() (WORK THREAD)
    virtual void endWork(S32 param, bool aborted) {} // called from doWork() (MAIN THREAD)

protected:
    LLTextureCache* mCache;
    LLUUID  mID;

    U8* mReadData;
    const U8* mWriteData;
    S32 mDataSize;
    S32 mOffset;
    S32 mImageSize;
    EImageCodec mImageFormat;
    bool mImageLocal;
    bool mSuccess;
    LLPointer<LLImageRaw> mRawImage; // to write, or a sculpt map that was read
    LLPointer<LLTextureCache::Responder> mResponder;
};

class LLTextureCacheLocalFileWorker : public LLTextureCacheWorker
{
public:
    LLTextureCacheLocalFileWorker(LLTextureCache* cache, const std::string& filename, const LLUUID& id,
                         U8* data, S32 datasize, S32 offset,
                         S32 imagesize, // for writes
                         LLTextureCache::Responder* responder)
            : LLTextureCacheWorker(cache, id, data, datasize, offset, imagesize, responder),
            mFileName(filename)

    {
    }

    virtual bool doRead();
    virtual bool doWrite();

private:
    std::string mFileName;
};

bool LLTextureCacheLocalFileWorker::doRead()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    S32 local_size = LLAPRFile::size(mFileName, mCache->getLocalAPRFilePool());

    if (local_size > 0 && mFileName.size() > 4)
    {
        mDataSize = local_size; // Only a complete file is valid

        std::string extension = mFileName.substr(mFileName.size() - 3, 3);

        mImageFormat = LLImageBase::getCodecFromExtension(extension);

        if (mImageFormat == IMG_CODEC_INVALID)
        {
//          LL_WARNS() << "Unrecognized file extension " << extension << " for local texture " << mFileName << LL_ENDL;
            mDataSize = 0; // no data
            return true;
        }
    }
    else
    {
        // file doesn't exist
        mDataSize = 0; // no data
        return true;
    }

    if (!mDataSize || mDataSize > local_size)
    {
        mDataSize = local_size;
    }
    mReadData = (U8*)ll_aligned_malloc_16(mDataSize);

    S32 bytes_read = LLAPRFile::readEx(mFileName, mReadData, mOffset, mDataSize, mCache->getLocalAPRFilePool());

    if (bytes_read != mDataSize)
    {
//      LL_WARNS() << "Error reading file from local cache: " << mFileName
//              << " Bytes: " << mDataSize << " Offset: " << mOffset
//              << " / " << mDataSize << LL_ENDL;
        mDataSize = 0;
        ll_aligned_free_16(mReadData);
        mReadData = NULL;
    }
    else
    {
        mImageSize = local_size;
        mImageLocal = true;
    }
    mSuccess = mDataSize > 0;
    return true;
}

bool LLTextureCacheLocalFileWorker::doWrite()
{
    // no writes for local files
    return true;
}

class LLTextureCacheRemoteWorker : public LLTextureCacheWorker
{
public:
    LLTextureCacheRemoteWorker(LLTextureCache* cache, const LLUUID& id,
                         const U8* data, S32 datasize, S32 offset,
                         S32 imagesize, // for writes
                         LLPointer<LLImageRaw> raw, S32 discardlevel,
                         LLTextureCache::Responder* responder, bool sculpt_map)
            : LLTextureCacheWorker(cache, id, data, datasize, offset, imagesize, responder),
            mRawDiscardLevel(discardlevel),
            mSculptMap(sculpt_map)
    {
        mRawImage = raw;
    }

    virtual bool doRead();
    virtual bool doWrite();

private:
    S32 mRawDiscardLevel;
    bool mSculptMap;
};

bool LLTextureCacheRemoteWorker::doRead()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    if (mSculptMap)
    {
        mRawImage = mCache->readSculptMap(mID);
    }
    if (mRawImage.isNull())
    {
        mReadData = mCache->readTexture(mID, mOffset, mDataSize, mImageSize);
    }
    mSuccess = mRawImage.notNull() || mReadData;
    return true;
}

// Current assumption are:
// - the whole data are in a raw form, starting at mWriteData
// - the code *does not* support offset writing so there are no difference between buffer addresses and start of data
bool LLTextureCacheRemoteWorker::doWrite()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    mSuccess = true;
    if (!mSculptMap || mDataSize)
    {
        // Check that what we're trying to cache is in an OK shape
        if ((mDataSize <= 0)
            || (mImageSize < mDataSize)
            || (mRawDiscardLevel < 0)
            || (mRawImage->isBufferInvalid())) // decode failed or malfunctioned, don't write
        {
            LL_WARNS() << "INIT state check failed for image: " << mID << " Size: " << mImageSize << " DataSize: " << mDataSize << " Discard:" << mRawDiscardLevel << LL_ENDL;
            mSuccess = false;
        }
        else
        {
            // mRawImage is not entirely safe here since it is a pointer to one owned by cache worker,
            // it could have been retrieved via getRequestFinished() and then modified.
            mSuccess = mCache->writeTexture(mID, mWriteData, mDataSize, mImageSize, mRawImage, mRawDiscardLevel);
        }
    }
    if (mSculptMap)
    {
        mSuccess = mCache->writeSculptMap(mID, mRawImage) && mSuccess;
    }
    mRawImage = NULL;
    return true;
}

//virtual
bool LLTextureCacheWorker::doWork(S32 param)
{
    LL_PROFILE_ZONE_SCOPED;
    return param == READ ? doRead() : doWrite();
}

//virtual (WORKER THREAD)
void LLTextureCacheWorker::finishWork(S32 param, bool completed)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    if (mResponder.notNull())
    {
        const bool success = completed && mSuccess;
        if (param == READ && success)
        {
            if (mRawImage.notNull())
            {
                mResponder->setSculptMap(mRawImage);
                mRawImage = NULL;
            }
            else
            {
                mResponder->setData(mReadData, mDataSize, mImageSize, mImageFormat, mImageLocal);
                mReadData = NULL; // responder owns data
            }
        }
        mWriteData = NULL; // we never owned data
        mCache->addCompleted(mResponder, success);
    }
}

//////////////////////////////////////////////////////////////////////////////

LLTextureCache::LLTextureCache(bool threaded)
    : LLWorkerThread("TextureCache", threaded),
      mReadOnly(true), //do not allow to change the texture cache until setReadOnly() is called.
      mTextures(std::make_unique<LLTextureStore>(checksum)),
      mSculptMaps(std::make_unique<LLTextureStore>(checksum))
{
}

LLTextureCache::~LLTextureCache()
{
    clearDeleteList() ;
    mTextures->flush();
    mSculptMaps->flush();
}

//////////////////////////////////////////////////////////////////////////////

//virtual
size_t LLTextureCache::update(F32 max_time_ms)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;

    size_t res;
    res = LLWorkerThread::update(max_time_ms);

    mListMutex.lock();
    responder_list_t completed_list = mCompletedList; // copy list
    mCompletedList.clear();
    mListMutex.unlock();

    // call 'completed' with workers list unlocked (may call readComplete() or writeComplete()
    for (responder_list_t::iterator iter1 = completed_list.begin();
         iter1 != completed_list.end(); ++iter1)
    {
        Responder *responder = iter1->first;
        bool success = iter1->second;
        responder->completed(success);
    }

    return res;
}

// <Vulkanstorm>
//virtual (WORKER THREAD, once for each update())
void LLTextureCache::threadedUpdate()
{
    if (mFlushTimer.getElapsedTimeF32() > FLUSH_INTERVAL)
    {
        LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
        mFlushTimer.reset();
        mTextures->flush();
        mSculptMaps->flush();
    }
}

//virtual
void LLTextureCache::queueRequest(QueuedRequest* req)
{
    {
        LLMutexLock lock(&mWaitingMutex);
        const bool read = static_cast<WorkRequest*>(req)->getParam() == READ;
        (read ? mWaitingReads : mWaitingWrites).push_back(req);
    }
    // One of these for each request, so there is always one to take.
    mRequestQueue.post([this]()
        {
            QueuedRequest* next;
            {
                LLMutexLock lock(&mWaitingMutex);
                std::deque<QueuedRequest*>& waiting = mWaitingReads.empty() ? mWaitingWrites : mWaitingReads;
                next = waiting.front();
                waiting.pop_front();
            }
            processRequest(next);
        });
}
// </Vulkanstorm>

//////////////////////////////////////////////////////////////////////////////

// At the start (before initCache) the folder goes, with whatever another version left there; later the two files are emptied.
void LLTextureCache::purgeCache(ELLPath location)
{
    if (mReadOnly)
    {
        return;
    }
    if (mTextures->isOpen() || mSculptMaps->isOpen())
    {
        mTextures->clear();
        mSculptMaps->clear();
        LL_INFOS("TextureCache") << "The entire texture cache is cleared." << LL_ENDL;
        return;
    }

    const std::string dir = gDirUtilp->getExpandedFilename(location, CACHE_DIR);
    if (!LLFile::isdir(dir))
    {
        return;
    }
#if LL_WINDOWS
    // <FS:ND> Windows can be really slow deleting a huge texture cache.
    // In case of a full purge rename the directory and then purge this using a low priority background thread.
    const std::string new_name = gDirUtilp->getExpandedFilename(location, LLUUID::generateNewID().asString() + ".old_texturecache");
    if (LLFile::rename(dir, new_name) == 0)
    {
        return;
    }
    LL_WARNS() << "Rename of " << dir << " to " << new_name << " failed" << LL_ENDL;
    // </FS:ND>
#endif
    gDirUtilp->deleteDirAndContents(dir);
}

//is called in the main thread before initCache(...) is called.
void LLTextureCache::setReadOnly(bool read_only)
{
    mReadOnly = read_only ;
}

// Called in the main thread.
void LLTextureCache::initCache(ELLPath location, S64 max_size, bool texture_cache_mismatch)
{
    LL_PROFILE_ZONE_SCOPED;

    llassert_always(getPending() == 0) ; //should not start accessing the texture cache before initialized.

    if (texture_cache_mismatch)
    {
        //if readonly, disable the texture cache,
        //otherwise wipe out the texture cache.
        if (mReadOnly)
        {
            return;
        }
        purgeCache(location);
    }

    if (!mReadOnly)
    {
        LLFile::mkdir(gDirUtilp->getExpandedFilename(location, ""));
        LLFile::mkdir(gDirUtilp->getExpandedFilename(location, CACHE_DIR));
    }
    open_store(*mTextures, location, "textures.store", llmin((U64)max_size, TEXTURES_MAX_SIZE), TEXTURES_LINES, mReadOnly);
    open_store(*mSculptMaps, location, "sculpts.store", SCULPT_MAPS_MAX_SIZE, SCULPT_MAPS_LINES, mReadOnly);
}

S64Bytes LLTextureCache::getUsage() { return S64Bytes(mTextures->bytesUsed()); }
S64Bytes LLTextureCache::getMaxUsage() { return S64Bytes(mTextures->bytesLimit()); }
U32 LLTextureCache::getEntries() { return mTextures->entries(); }

//////////////////////////////////////////////////////////////////////////////

// <Vulkanstorm>
// WORKER THREAD
// `size`: the bytes wanted, then the bytes got. What was downloaded of the texture is read and checked as a whole; the
// caller gets the part it asked for.
U8* LLTextureCache::readTexture(const LLUUID& id, S32 offset, S32& size, S32& imagesize)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    const S32 wanted = size;
    size = 0;
    LLTextureStore::Entry entry;
    if (!mTextures->find(store_id(id), now(), entry) || offset >= (S32)entry.mLength)
    {
        return NULL;
    }
    const std::unique_ptr<U8[]> whole = std::make_unique_for_overwrite<U8[]>(entry.mLength);
    if (!mTextures->readData(entry, whole.get()))
    {
        LL_INFOS("TextureCache") << id << " is damaged in the cache or was replaced by another viewer, it is downloaded again" << LL_ENDL;
        return NULL;
    }
    const S32 bytes = llmin(wanted, (S32)entry.mLength - offset);
    U8* data = (U8*)ll_aligned_malloc_16(bytes);
    if (data)
    {
        memcpy(data, whole.get() + offset, bytes);
        size = bytes;
        imagesize = (S32)entry.mWhole;
    }
    return data;
}

// WORKER THREAD
bool LLTextureCache::writeTexture(const LLUUID& id, const U8* data, S32 datasize, S32 imagesize, LLImageRaw* raw, S32 discardlevel)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    const LLTextureStore::Id key = store_id(id);
    U8 pixels[SMALL_PICTURE_SIZE];
    LLTextureStore::Picture picture;
    LLTextureStore::Entry had;
    // A texture that grew keeps its picture.
    if (mTextures->find(key, now(), had) && had.pictureBytes() <= SMALL_PICTURE_SIZE && mTextures->readPicture(had, pixels))
    {
        picture = { had.mWidth, had.mHeight, had.mComponents, had.mLevel, pixels };
    }
    else
    {
        picture = make_small_picture(raw, discardlevel, pixels);
    }
    if (!mTextures->put(key, picture, data, datasize, imagesize, now()))
    {
        LL_WARNS_ONCE("TextureCache") << "Cannot store " << id << ", " << datasize << " bytes" << LL_ENDL;
        return false;
    }
    return true;
}

// WORKER THREAD
LLPointer<LLImageRaw> LLTextureCache::readSculptMap(const LLUUID& id)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    LLTextureStore::Entry entry;
    if (!mSculptMaps->find(store_id(id), now(), entry) || !entry.pictureBytes() || entry.pictureBytes() > SCULPT_MAP_MAX_BYTES
        || entry.mComponents > 4)
    {
        return NULL;
    }
    LLPointer<LLImageRaw> raw = new LLImageRaw(entry.mWidth, entry.mHeight, (S8)entry.mComponents);
    if (raw->isBufferInvalid() || !mSculptMaps->readPicture(entry, raw->getData()))
    {
        return NULL;
    }
    return raw;
}

// WORKER THREAD
bool LLTextureCache::writeSculptMap(const LLUUID& id, LLImageRaw* raw)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    LLImageDataSharedLock lock(raw);
    if (raw->isBufferInvalid() || raw->getComponents() > 4 || (U64)raw->getDataSize() > SCULPT_MAP_MAX_BYTES)
    {
        return false;
    }
    const LLTextureStore::Picture map = { raw->getWidth(), raw->getHeight(), (U8)raw->getComponents(), 0, raw->getData() };
    return mSculptMaps->put(store_id(id), map, NULL, 0, 0, now());
}
// </Vulkanstorm>

//////////////////////////////////////////////////////////////////////////////

// Calls from texture pipeline thread (i.e. LLTextureFetch)

LLTextureCache::handle_t LLTextureCache::readFromCache(const std::string& filename, const LLUUID& id,
                                                       S32 offset, S32 size, ReadResponder* responder)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    // Note: checking to see if an entry exists can cause a stall,
    //  so let the thread handle it
    LLMutexLock lock(&mWorkersMutex);
    LLTextureCacheWorker* worker = new LLTextureCacheLocalFileWorker(this, filename, id,
                                                                     NULL, size, offset, 0,
                                                                     responder);
    handle_t handle = worker->read();
    mReaders[handle] = worker;
    return handle;
}

LLTextureCache::handle_t LLTextureCache::readFromCache(const LLUUID& id,
                                                       S32 offset, S32 size, ReadResponder* responder, bool sculpt_map)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    LLMutexLock lock(&mWorkersMutex);
    LLTextureCacheWorker* worker = new LLTextureCacheRemoteWorker(this, id,
                                                                  NULL, size, offset,
                                                                  0, NULL, 0, responder, sculpt_map);
    handle_t handle = worker->read();
    mReaders[handle] = worker;
    return handle;
}


bool LLTextureCache::readComplete(handle_t handle, bool abort)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    mWorkersMutex.lock();
    handle_map_t::iterator iter = mReaders.find(handle);
    LLTextureCacheWorker* worker = NULL;
    bool complete = false;
    if (iter != mReaders.end())
    {
        worker = iter->second;
        complete = worker->complete();

        if(!complete && abort)
        {
            abortRequest(handle, true) ;
        }
    }
    if (worker && (complete || abort))
    {
        mReaders.erase(iter);
        mWorkersMutex.unlock();
        worker->scheduleDelete();
    }
    else
    {
        mWorkersMutex.unlock();
    }
    return (complete || abort);
}

LLTextureCache::handle_t LLTextureCache::writeToCache(const LLUUID& id,
                                                      const U8* data, S32 datasize, S32 imagesize,
                                                      LLPointer<LLImageRaw> rawimage, S32 discardlevel,
                                                      WriteResponder* responder, bool sculpt_map)
{
    // <FS:ND> There seems to be an edge case of KDU failing to decode images and then we end with null data here.
    // This should be bettered handled up where it fails, but at least this stops the crashes.
    if (mReadOnly || rawimage.isNull() || !rawimage->getData())
    // </FS:ND>
    {
        delete responder;
        return LLWorkerThread::nullHandle();
    }

    LLMutexLock lock(&mWorkersMutex);
    LLTextureCacheWorker* worker = new LLTextureCacheRemoteWorker(this, id,
                                                                  data, datasize, 0,
                                                                  imagesize, rawimage, discardlevel, responder, sculpt_map);
    handle_t handle = worker->write();
    mWriters[handle] = worker;
    return handle;
}

//called in the main thread
LLPointer<LLImageRaw> LLTextureCache::readFromFastCache(const LLUUID& id, S32& discardlevel)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE;
    LLTextureStore::Entry entry;
    if (!mTextures->find(store_id(id), now(), entry))
    {
        return NULL; //not in the cache
    }

    // The sizes are file data: every field is checked before it is used.
    const S32 head[4] = { entry.mWidth, entry.mHeight, entry.mComponents, entry.mLevel };
    const S32 image_size = llTextureCacheFastPayloadSize(head, MAX_IMAGE_SIZE, SMALL_PICTURE_SIZE);
    if (image_size <= 0) //invalid
    {
        return NULL;
    }
    U8* data = (U8*)ll_aligned_malloc_16(image_size);
    if (!mTextures->readPicture(entry, data))
    {
        ll_aligned_free_16(data);
        return NULL;
    }
    discardlevel = head[3];

    // directly construct image from new buffer.
    LLPointer<LLImageRaw> raw = new LLImageRaw(data, head[0], head[1], head[2], true /*take ownership*/);

    // <FS:minerjr>
    // This fixes the invalid discard values from being created which cause the decoder code to fail when trying to handle 6 and 7's which are above the MAX_DISCARD_LEVEL of 5
    // especially on load
    // We will expand the 16x16 texture to the actual MAX_DISCARD_LEVEL texture size, it may be blurry until the user gets closer but 5 discard value should be objects far from the camera.
    // So a 1024x1024 texture with a dicard of 6 will become 32x32 and a 2048x2048 texture with a discard of 7 will become a 64x64 texture.
    if (discardlevel > MAX_DISCARD_LEVEL)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_TEXTURE("FixBadDiscardLevel");

        S32 w = head[0]; // Get the current width from the header (16)
        S32 h = head[1]; // Get the current height from the header (16)

        // Expand the width and height by teh difference between the discard and MAX_DISCARD_LEVEL bit shifted to the left. (Expand power of 2 textures)
        w <<= discardlevel - MAX_DISCARD_LEVEL;
        h <<= discardlevel - MAX_DISCARD_LEVEL;

        // Set the discard level to the MAX_DISCARD_LEVEL
        discardlevel = MAX_DISCARD_LEVEL;

        // Scale up the texture and scale the actual data, as we just created it above, it should be fine.
        raw->scale(w, h, true);
    }
    // </FS:minerjr>

    return raw;
}

bool LLTextureCache::writeComplete(handle_t handle, bool abort)
{
    mWorkersMutex.lock();
    handle_map_t::iterator iter = mWriters.find(handle);
    llassert(iter != mWriters.end());
    if (iter != mWriters.end())
    {
        LLTextureCacheWorker* worker = iter->second;
        if (worker->complete() || abort)
        {
            mWriters.erase(handle);
            mWorkersMutex.unlock();
            worker->scheduleDelete();
            return true;
        }
    }
    mWorkersMutex.unlock();
    return false;
}

void LLTextureCache::addCompleted(Responder* responder, bool success)
{
    LLMutexLock lock(&mListMutex);
    mCompletedList.push_back(std::make_pair(responder,success));
}

//////////////////////////////////////////////////////////////////////////////

// Any thread; the disk is not touched here.
bool LLTextureCache::removeFromCache(const LLUUID& id)
{
    if (mReadOnly)
    {
        return false;
    }
    mSculptMaps->remove(store_id(id));
    return mTextures->remove(store_id(id));
}

//////////////////////////////////////////////////////////////////////////////

LLTextureCache::ReadResponder::ReadResponder()
    : mImageSize(0),
      mImageLocal(false)
{
}

LLTextureCache::ReadResponder::~ReadResponder()
{
}

void LLTextureCache::ReadResponder::setSculptMap(LLImageRaw* raw)
{
    mSculptMap = raw;
}

void LLTextureCache::ReadResponder::setData(U8* data, S32 datasize, S32 imagesize, S32 imageformat, bool imagelocal)
{
    if (mFormattedImage.notNull())
    {
        llassert_always(mFormattedImage->getCodec() == imageformat);
        mFormattedImage->appendData(data, datasize);
    }
    else
    {
        mFormattedImage = LLImageFormatted::createFromType(imageformat);
        mFormattedImage->setData(data,datasize);
    }
    mImageSize = imagesize;
    mImageLocal = imagelocal;
}

//////////////////////////////////////////////////////////////////////////////
