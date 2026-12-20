// SPDX-License-Identifier: GPL-3.0-or-later
// Compile the actual scheduling function with a deterministic target queue.
#include <cstdint>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <iostream>

#define LL_PROFILE_ZONE_SCOPED_CATEGORY_TEXTURE
using U8=unsigned char;
using S32=int;
#define llassert(value) require(value)
void require(bool ok) { if (!ok) throw std::logic_error("upload scheduling"); }

namespace LLThread { int currentID() { return 7; } }
namespace LLImageGLThread { bool sEnabledTextures; }
namespace render_extract
{
    void forgetSwatch(int) {}
    template<class T> void observeSwatchUpload(T&,bool ok) { require(ok); }
}
struct Queue
{
    bool accept=false, available=true;
    int posts=0;
    std::function<void()> pending;
    Queue* lock() { return available ? this : nullptr; }
    template<class Work,class Callback>
    bool postTo(int,Work work,Callback callback)
    {
        ++posts;
        if (accept) pending=[work,callback]() { callback(work()); };
        return accept;
    }
};
struct Image
{
    int mActiveThread=0;
    U8 bytes[2]{3,4};
    U8* getData() { return bytes; }
    S32 getDataSize() { return sizeof bytes; }
};
struct LLViewerFetchedTexture
{
    int mID=0,mImageQueue=0,refs=1,created=0,replied=0;
    bool mNeedsCreateTexture=false,mCreatePending=false;
    Image image;
    Image *mRawImage=&image,*mGLTexturep=&image;
    Queue mMainQueue;
    bool preCreateTexture() { return true; }
    bool createTexture() { ++created; return true; }
    void postCreateTexture() { ++replied; mNeedsCreateTexture=false; }
    void ref() { ++refs; }
    void unref() { require(refs>1); --refs; }
    void scheduleCreateTexture();
};
struct TextureList
{
    struct Display
    {
        int count=0;
        void push(LLViewerFetchedTexture* t) { require(t->mCreatePending); ++count; }
    } mCreateTextureList;
} gTextureList;
#include "schedule.inc"

int main()
{
    for (int i=0;i<4;++i)
    {
        LLViewerFetchedTexture t;
        LLImageGLThread::sEnabledTextures=i!=0;
        t.mMainQueue.available=i!=1;
        t.mMainQueue.accept=i==3;
        gTextureList.mCreateTextureList.count=0;
        t.scheduleCreateTexture();
        t.scheduleCreateTexture();
        require(t.mMainQueue.posts==(i>=2 ? 1 : 0));
        if (i==3)
        {
            require(t.refs==2 && !t.mCreatePending && !gTextureList.mCreateTextureList.count);
            t.mMainQueue.pending();
            require(t.created==1 && t.replied==1);
        }
        else
        {
            require(t.mCreatePending && t.mNeedsCreateTexture && gTextureList.mCreateTextureList.count==1);
            require(!t.created && !t.replied && !t.mMainQueue.pending);
        }
        require(t.refs==1);
    }
    std::cout<<"PASS upload post direct, expired main, rejected worker, accepted callback\n";
}
