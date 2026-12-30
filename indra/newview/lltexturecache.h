/**
 * @file lltexturecache.h
 * @brief Object for managing texture cachees.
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

#ifndef LL_LLTEXTURECACHE_H
#define LL_LLTEXTURECACHE_H

#include "lldir.h"
#include "llstl.h"
#include "llstring.h"
#include "lltimer.h"
#include "lluuid.h"

#include "llworkerthread.h"

#include <deque>
#include <memory>

class LLImageFormatted;
class LLTextureCacheWorker;
class LLTextureStore;
class LLImageRaw;

// <Vulkanstorm> The textures of earlier visits, in two files (lltexturestore.h):
//   textures.store  each texture as downloaded so far, with the small picture its first version was made into
//   sculpts.store   the plain pixels of complete sculpt maps
class LLTextureCache : public LLWorkerThread
{
    friend class LLTextureCacheWorker;
    friend class LLTextureCacheRemoteWorker;

public:

    class Responder : public LLResponder
    {
    public:
        virtual void setData(U8* data, S32 datasize, S32 imagesize, S32 imageformat, bool imagelocal) = 0;
        // A sculpt map from sculpts.store, in place of setData()
        virtual void setSculptMap(LLImageRaw* raw) {}
    };

    class ReadResponder : public Responder
    {
    public:
        ReadResponder();
        ~ReadResponder();
        void setData(U8* data, S32 datasize, S32 imagesize, S32 imageformat, bool imagelocal);
        void setSculptMap(LLImageRaw* raw);
        void setImage(LLImageFormatted* image) { mFormattedImage = image; }
    protected:
        LLPointer<LLImageFormatted> mFormattedImage;
        LLPointer<LLImageRaw> mSculptMap;
        S32 mImageSize;
        bool mImageLocal;
    };

    class WriteResponder : public Responder
    {
        void setData(U8* data, S32 datasize, S32 imagesize, S32 imageformat, bool imagelocal)
        {
            // not used
        }
    };

    LLTextureCache(bool threaded);
    ~LLTextureCache();

    /*virtual*/ size_t update(F32 max_time_ms) override;

    void purgeCache(ELLPath location);
    void setReadOnly(bool read_only) ;
    void initCache(ELLPath location, S64 maxsize, bool texture_cache_mismatch);

    handle_t readFromCache(const std::string& local_filename, const LLUUID& id, S32 offset, S32 size,
                           ReadResponder* responder);

    // `sculpt_map`: the responder gets the plain pixels when sculpts.store has them.
    handle_t readFromCache(const LLUUID& id, S32 offset, S32 size,
                           ReadResponder* responder, bool sculpt_map = false);
    bool readComplete(handle_t handle, bool abort);
    // `sculpt_map`: rawimage is a complete sculpt map and goes into sculpts.store too. With datasize 0 it goes only there.
    handle_t writeToCache(const LLUUID& id, const U8* data, S32 datasize, S32 imagesize, LLPointer<LLImageRaw> rawimage, S32 discardlevel,
                          WriteResponder* responder, bool sculpt_map = false);
    LLPointer<LLImageRaw> readFromFastCache(const LLUUID& id, S32& discardlevel);
    bool writeComplete(handle_t handle, bool abort = false);

    bool removeFromCache(const LLUUID& id);

    // debug
    S32 getNumReads() { return static_cast<S32>(mReaders.size()); }
    S32 getNumWrites() { return static_cast<S32>(mWriters.size()); }
    S64Bytes getUsage();
    S64Bytes getMaxUsage();
    U32 getEntries();

private:
    // Called on the cache thread
    void addCompleted(Responder* responder, bool success);
    U8* readTexture(const LLUUID& id, S32 offset, S32& size, S32& imagesize);
    bool writeTexture(const LLUUID& id, const U8* data, S32 datasize, S32 imagesize, LLImageRaw* raw, S32 discardlevel);
    LLPointer<LLImageRaw> readSculptMap(const LLUUID& id);
    bool writeSculptMap(const LLUUID& id, LLImageRaw* raw);

    void queueRequest(QueuedRequest* req) override;
    void threadedUpdate() override;

    // Internal
    LLMutex mWorkersMutex;
    LLMutex mListMutex;

    typedef std::map<handle_t, LLTextureCacheWorker*> handle_map_t;
    handle_map_t mReaders;
    handle_map_t mWriters;

    typedef std::vector<std::pair<LLPointer<Responder>, bool> > responder_list_t;
    responder_list_t mCompletedList;

    // The requests the cache thread has not begun yet: it takes the reads first.
    LLMutex mWaitingMutex;
    std::deque<QueuedRequest*> mWaitingReads;
    std::deque<QueuedRequest*> mWaitingWrites;

    bool mReadOnly;

    std::unique_ptr<LLTextureStore> mTextures;
    std::unique_ptr<LLTextureStore> mSculptMaps;
    LLTimer mFlushTimer;    // cache thread
};

extern const S32 TEXTURE_CACHE_ENTRY_SIZE;

#endif // LL_LLTEXTURECACHE_H
