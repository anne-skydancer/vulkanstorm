// SPDX-License-Identifier: GPL-3.0-or-later

// A mesh is rigged or not for good. A worn rigged one is never drawn unrigged when its skin fails, and what asks for the
// skin again. skin.inc and retry.inc are the viewer's own code (llvovolume.cpp, llmeshrepository.cpp, llvoavatar.cpp).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <map>
#include <vector>
#include "llmeshretry.h"

using S32 = int;
using U8 = unsigned char;
using LLUUID = int;
template<class T> struct LLPointer
{
    T* value = nullptr;
    LLPointer(T* object = nullptr) : value(object) {}
    T* get() const { return value; }
    T* operator->() const { return value; }
    explicit operator bool() const { return value; }
};
struct LLVolumeParams { LLUUID id = 0; LLUUID getSculptID() const { return id; } };
struct LLVolumeLODGroup { static constexpr S32 NUM_LODS = 4; };
struct LLVolume
{
    LLVolumeParams params;
    const LLVolumeParams& getParams() const { return params; }
    void setMeshAssetUnavaliable(bool) {}
    bool isMeshAssetLoaded() const { return true; }
};
struct LLPrimitive
{
    LLVolume volume;
    static LLPrimitive* getVolumeManager() { static LLPrimitive manager; return &manager; }
    LLVolume* refVolume(const LLVolumeParams&, S32) { return &volume; }
    void unrefVolume(LLVolume*) {}
};
struct LLMeshSkinInfo {};
enum { LL_PCODE_VOLUME = 9 };
struct LLViewerObject
{
    std::vector<LLPointer<LLViewerObject>> children;
    bool isDead() const { return false; }
    int getPCode() const { return LL_PCODE_VOLUME; }
    const std::vector<LLPointer<LLViewerObject>>& getChildren() const { return children; }
};
struct LLVOVolume : LLViewerObject
{
    LLVolume volume;
    bool worn = true, animated = false, mSkinInfoUnavaliable = false;
    const LLMeshSkinInfo* mSkinInfo = nullptr;
    explicit LLVOVolume(LLUUID mesh) { volume.params.id = mesh; }
    LLVolume* getVolume() { return &volume; }
    const LLVolume* getVolume() const { return &volume; }
    LLUUID getMeshID() const { return volume.params.id; }
    bool isMesh() const { return true; }
    bool isAttachment() const { return worn; }
    bool isAnimatedObject() const { return animated; }
    S32 getLOD() const { return 3; }
    const LLMeshSkinInfo* getSkinInfo() const { return mSkinInfo; }
    void notifySkinInfoLoaded(const LLMeshSkinInfo* skin) { mSkinInfoUnavaliable = false; mSkinInfo = skin; }
    void retrySkinInfo();
    void notifySkinInfoUnavailable();
    bool skinFailed() const;
    bool lacksSkin() const;
};
struct Thread
{
    std::map<LLUUID, U8> record;
    U8 restartGivenUp(LLUUID id) { return record.count(id) ? record[id] : U8(0); }
};
enum { RIGGED = 1, PLAIN = 2, UNKNOWN = 3 }; // UNKNOWN: its header never came
struct LLMeshRepository
{
    Thread thread;
    Thread* mThread = &thread;
    int asked = 0;
    const LLMeshSkinInfo* cached = nullptr;
    bool hasHeader(LLUUID id) const { return id != UNKNOWN; }
    bool hasSkinInfo(LLUUID id) const { return id == RIGGED; }
    const LLMeshSkinInfo* getSkinInfo(LLUUID, LLVOVolume*) { ++asked; return cached; }
    S32 getActualMeshLOD(const LLVolumeParams&, S32 lod) const { return lod; }
    void loadMesh(LLVOVolume*, const LLVolumeParams&, S32) {}
    void retryGivenUp(LLVOVolume*);
} gMeshRepo;
struct LLViewerJointAttachment { std::vector<LLPointer<LLViewerObject>> mAttachedObjects; };
struct LLVOAvatar
{
    std::map<int, LLViewerJointAttachment*> mAttachmentPoints;
    void retryGivenUpMeshes(bool reset = false);
};
#include "skin.inc"
#include "retry.inc"

int main()
{
    // still to come: not drawn, worn or not
    LLVOVolume body(RIGGED), hat(PLAIN), lost(UNKNOWN), rezzed(RIGGED), pet(RIGGED);
    rezzed.worn = false;
    pet.animated = true;
    for (LLVOVolume* piece : {&body, &hat, &lost, &rezzed, &pet})
    {
        assert(piece->lacksSkin() && !piece->skinFailed());
        piece->notifySkinInfoUnavailable();
    }
    // failed: only what is worn and has a skin stays undrawn
    assert(body.lacksSkin() && body.skinFailed());
    assert(!hat.lacksSkin() && !hat.skinFailed());
    assert(!lost.lacksSkin() && !lost.skinFailed());
    assert(!rezzed.lacksSkin() && !pet.lacksSkin());

    // the body is a linked part; the hat is its root
    hat.children.push_back(&body);
    LLViewerJointAttachment chest{{&hat}};
    LLVOAvatar wearer;
    wearer.mAttachmentPoints[1] = &chest;
    wearer.mAttachmentPoints[2] = nullptr;

    // a final or damaged answer is asked again by Reset Mesh LOD alone, and once
    wearer.retryGivenUpMeshes();
    assert(gMeshRepo.asked == 0 && body.skinFailed());
    wearer.retryGivenUpMeshes(true);
    assert(gMeshRepo.asked == 1 && !body.skinFailed() && body.lacksSkin());
    wearer.retryGivenUpMeshes(true); // still on its way
    assert(gMeshRepo.asked == 1);

    // a passing failure is asked again by the others too, and not twice by Reset Mesh LOD
    body.notifySkinInfoUnavailable();
    gMeshRepo.thread.record[RIGGED] = LLMeshRetry::GAVE_UP_SKIN;
    wearer.retryGivenUpMeshes();
    assert(gMeshRepo.asked == 2 && body.lacksSkin() && !body.skinFailed());
    body.notifySkinInfoUnavailable();
    wearer.retryGivenUpMeshes(true);
    assert(gMeshRepo.asked == 3);

    // it arrives: drawn, and nothing more is asked
    const LLMeshSkinInfo skin;
    body.notifySkinInfoUnavailable();
    gMeshRepo.cached = &skin;
    wearer.retryGivenUpMeshes(true);
    assert(gMeshRepo.asked == 4 && body.getSkinInfo() == &skin && !body.lacksSkin());
    wearer.retryGivenUpMeshes(true);
    assert(gMeshRepo.asked == 4 && !hat.lacksSkin());
    std::puts("PASS worn skin: never drawn unrigged, asked again, Reset Mesh LOD after a final answer");
}
