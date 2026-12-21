// SPDX-License-Identifier: GPL-3.0-or-later
// material_readiness.py imports the viewer methods used in this fixture.
#include <cassert>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

using U8 = unsigned char;
using U32 = unsigned int;
using S32 = int;
constexpr int VALPHA = 3;
#define LL_PROFILE_ZONE_SCOPED ((void)0)
#define llassert assert
#define LL_WARNS_ONCE(name) std::cout
#define LL_ENDL '\n'

struct LLUUID
{
    int value = 0;
    bool notNull() const { return value != 0; }
    bool isNull() const { return !notNull(); }
};
namespace LLAvatarAppearanceDefines::LLAvatarAppearanceDictionary
{
bool isBakedImageId(LLUUID id) { return id.value == 99; }
}

struct LLGLTFMaterial
{
    static const LLGLTFMaterial sDefault;
    virtual ~LLGLTFMaterial() = default;
    LLUUID mTextureId[4]{};
    int tint = 0, offset = 0;
    bool isClearedForBaseMaterial() const { return tint == 0; }
    void applyOverride(const LLGLTFMaterial& o) { tint = o.tint; offset = o.offset; }
    void setBaseMaterial(const LLGLTFMaterial& o) { offset = o.offset; }
    bool operator==(const LLGLTFMaterial& other) const { return tint == other.tint && offset == other.offset; }
};
const LLGLTFMaterial LLGLTFMaterial::sDefault;

struct LLFetchedGLTFMaterial : LLGLTFMaterial
{
    struct RenderCopy {};
    LLFetchedGLTFMaterial() = default;
    LLFetchedGLTFMaterial(const LLFetchedGLTFMaterial&, RenderCopy);
    void materialBegin();
    void onMaterialComplete(std::function<void()>);
    void materialComplete(bool);
    bool isFetching() const { return mFetching; }
    bool isLoaded() const { return !mFetching && mFetchSuccess; }
    double mExpectedFlusTime = 0.;
    bool mFetching = false, mFetchSuccess = false;
    std::vector<std::function<void()>> materialCompleteCallbacks;
};

template<class T> struct LLPointer
{
    std::shared_ptr<T> data;
    void operator=(T* p) { data.reset(p); }
    T* operator->() const { return data.get(); }
    T& operator*() const { return *data; }
    operator T*() const { return data.get(); }
    bool notNull() const { return data != nullptr; }
};

struct LLTextureEntry
{
    struct Color { float mV[4]{}; } color;
    const Color& getColor() const { return color; }
    LLGLTFMaterial* base = nullptr;
    LLPointer<LLGLTFMaterial> overrides, mGLTFRenderMaterial;
    LLGLTFMaterial* getGLTFMaterial() const { return base; }
    LLGLTFMaterial* getGLTFMaterialOverride() const { return overrides; }
    LLGLTFMaterial* getGLTFRenderMaterial() const;
    void setGLTFMaterial(LLGLTFMaterial* p) { base = p; }
    void setGLTFMaterialOverride(const LLPointer<LLGLTFMaterial>& p) { overrides = p; }
    int setGLTFRenderMaterial(LLGLTFMaterial* p) { mGLTFRenderMaterial = p; return 1; }
    #include "ready.inc"
};

struct LLViewerObject
{
    LLUUID id{1};
    LLTextureEntry entries[2];
    LLFetchedGLTFMaterial* last = nullptr;
    bool dead = false;
    int faces = 2, updates = 0;
    bool isDead() const { return dead; }
    int getID() const { return 7; }
    int getNumTEs() const { return faces; }
    LLTextureEntry* getTE(U8 te) { assert(te < faces); return &entries[te]; }
    const LLTextureEntry* getTE(U8 te) const { assert(te < faces); return &entries[te]; }
    const LLUUID& getRenderMaterialID(U8) const { return id; }
    void markForUpdate() { ++updates; }
    S32 initRenderMaterial(U8 te);
    void updateTEMaterialTextures(U8 te);
};
using LLVOVolume = LLViewerObject;
struct Objects
{
    LLViewerObject* obj = nullptr;
    LLViewerObject* findObject(int id) { assert(id == 7); return obj; }
} gObjectList;
struct Assets
{
    LLFetchedGLTFMaterial asset;
    LLFetchedGLTFMaterial* getMaterial(LLUUID id) { assert(id.value == 1); return &asset; }
} gGLTFMaterialList;

#include "material.inc"

int main()
{
    LLViewerObject object;
    gObjectList.obj = &object;
    auto& asset = gGLTFMaterialList.asset;
    asset.materialBegin();

    // Two newly split faces inherit a region override without render copies.
    LLPointer<LLGLTFMaterial> region;
    region = new LLGLTFMaterial;
    region->tint = 12;
    region->offset = 8;

    // Both faces have zero legacy alpha. A copied override on the second
    // face must keep the volume eligible without invoking the strict getter.
    LLVOVolume caster;
    assert(!volume_casts(&caster));
    caster.entries[1].setGLTFMaterialOverride(region);
    assert(!caster.entries[1].isGLTFRenderMaterialReady());
    assert(volume_casts(&caster));
    caster.entries[1].setGLTFRenderMaterial(new LLGLTFMaterial);
    assert(caster.entries[1].isGLTFRenderMaterialReady() && volume_casts(&caster));
    caster.entries[1].setGLTFRenderMaterial(nullptr);
    caster.entries[1].setGLTFMaterialOverride({});
    assert(!volume_casts(&caster));

    for (U8 te : {U8(0), U8(1)})
    {
        auto* face = object.getTE(te);
        face->setGLTFMaterialOverride(region);
        assert(!face->isGLTFRenderMaterialReady());
        object.updateTEMaterialTextures(te);
        assert(face->isGLTFRenderMaterialReady() && object.last && object.last != &asset);
        assert(object.last->tint == 12 && object.last->offset == 8);
        assert(!object.last->isFetching() && object.last->materialCompleteCallbacks.empty());
    }
    assert(object.entries[0].getGLTFRenderMaterial() != object.entries[1].getGLTFRenderMaterial());

    // A replacement assignment wins over the previous asset's completion.
    LLFetchedGLTFMaterial next;
    object.entries[1].setGLTFMaterial(&next);
    object.initRenderMaterial(1);
    auto* before = object.entries[1].getGLTFRenderMaterial();
    asset.mTextureId[0].value = 17;
    asset.materialComplete(true);
    assert(object.updates == 1 && object.entries[1].getGLTFRenderMaterial() == before);
    auto* active = static_cast<LLFetchedGLTFMaterial*>(object.entries[0].getGLTFRenderMaterial());
    assert(active->isLoaded() && active->tint == 12 && active->mTextureId[0].value == 17);
    assert(active->materialCompleteCallbacks.empty() && asset.materialCompleteCallbacks.empty());

    // Detaching preserves local transforms while leaving the region copy intact.
    object.id = {};
    object.updateTEMaterialTextures(0);
    assert(!object.entries[0].getGLTFRenderMaterial() && object.entries[0].isGLTFRenderMaterialReady());
    assert(object.entries[0].overrides->offset == 8 && object.entries[0].overrides->tint == 0);
    assert(region->tint == 12 && region->offset == 8);
    object.entries[0].setGLTFMaterialOverride(region);
    object.updateTEMaterialTextures(0);
    assert(!object.entries[0].getGLTFMaterialOverride() && object.entries[0].isGLTFRenderMaterialReady());

    // Removed face, dead object and deleted object, each before completion.
    for (int which = 0; which < 3; ++which)
    {
        object.faces = 2;
        object.dead = false;
        gObjectList.obj = &object;
        next.materialBegin();
        prepareFaceMaterial(object, 1, &next, true);
        if (which == 0) object.faces = 1;
        if (which == 1) object.dead = true;
        if (which == 2) gObjectList.obj = nullptr;
        next.materialComplete(true);
        assert(object.updates == 1 && next.materialCompleteCallbacks.empty());
    }
    std::cout << "PASS glTF publication, zero-alpha casters, distinct copies, completion, replacement, detach and stale events\n";
}
