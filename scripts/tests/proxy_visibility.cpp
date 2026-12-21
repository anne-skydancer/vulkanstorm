// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the viewer's eligibility rules without a viewer, GL context or assets.
#include <iostream>
#include <stdexcept>

using U8=unsigned char;
namespace LLAvatarAppearanceDefines
{
enum EMeshIndex { MESH_ID_HAIR, MESH_ID_HEAD, MESH_ID_EYELASH, MESH_ID_UPPER_BODY,
                  MESH_ID_LOWER_BODY, MESH_ID_EYEBALL_LEFT, MESH_ID_EYEBALL_RIGHT,
                  MESH_ID_SKIRT, MESH_ID_NUM_INDICES };
enum ETextureIndex { TEX_HEAD_BAKED=8, TEX_UPPER_BAKED, TEX_LOWER_BAKED, TEX_EYES_BAKED,
                     TEX_SKIRT_BAKED=19, TEX_HAIR_BAKED };
}
namespace LLWearableType { enum EType { WT_SKIRT }; }
namespace llcomposite { namespace person { struct Sections { bool head,upper,lower; }; } }

constexpr int IMG_INVISIBLE=99;
struct Color { float mV[4]={1,1,1,1}; };
struct LLGLTFMaterial
{
    enum { GLTF_TEXTURE_INFO_BASE_COLOR=0 };
    enum Mode { ALPHA_MODE_OPAQUE, ALPHA_MODE_BLEND, ALPHA_MODE_MASK };
    Mode mAlphaMode=ALPHA_MODE_OPAQUE;
    float mAlphaCutoff=.5f;
    Color mBaseColor;
    int mTextureId[1]={0};
};
struct LLMaterial
{
    enum Mode { DIFFUSE_ALPHA_MODE_NONE, DIFFUSE_ALPHA_MODE_BLEND,
                DIFFUSE_ALPHA_MODE_MASK, DIFFUSE_ALPHA_MODE_EMISSIVE };
    Mode mode=DIFFUSE_ALPHA_MODE_NONE;
    U8 cutoff=0;
    Mode getDiffuseAlphaMode() const { return mode; }
    U8 getAlphaMaskCutoff() const { return cutoff; }
};

#include "../../indra/newview/llproxyvisibility.h"

namespace
{
using namespace LLAvatarAppearanceDefines;
using llproxy::BodyVisibility;
using llproxy::faceVisible;

void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct Part
{
    int id;
    bool valid=true,visible=true,known=true,empty=false;
    int getMeshID() const { return id; }
    bool getValid() const { return valid; }
    bool isMeshVisible() const { return visible; }
    bool hasKnownAlphaCoverage() const { return known; }
    bool hasFullyTransparentTexture() const { return known && empty; }
};
struct Group
{
    bool visible=true;
    Part* mMeshParts[3]={};
    bool isMeshVisible() const { return visible; }
};
struct Avatar
{
    bool built=true,mTEImages=true,skirt=false,mIsDummy=false;
    Group groups[MESH_ID_NUM_INDICES];
    bool hidden[TEX_HAIR_BAKED+1]={};
    int count=TEX_HAIR_BAKED+1,missingGroup=-1,missingImage=-1;
    bool isBuilt() const { return built; }
    const Group* getMeshLODGroup(EMeshIndex id) const
    {
        return id==missingGroup ? nullptr : &groups[id];
    }
    int getNumTEs() const { return count; }
    bool getTEImage(U8 id) const
    {
        check(mTEImages && id<count,"out-of-range texture lookup");
        return id!=missingImage;
    }
    bool isTextureVisible(ETextureIndex id) const
    {
        check(getTEImage(U8(id)),"queried visibility of a missing bake");
        return !hidden[id];
    }
    bool isWearingWearableType(LLWearableType::EType) const { return skirt; }
};

void body()
{
    Avatar a;
    constexpr unsigned all=(1u<<MESH_ID_NUM_INDICES)-1u;
    constexpr unsigned ordinary=all^(1u<<MESH_ID_SKIRT);
    check(BodyVisibility::read(a).visible==ordinary,"ordinary body");
    // Independent controls for Bakes on Mesh group hiding and whole-bake alpha.
    // The eyes share a bake, as do the head and eyelashes.
    const ETextureIndex bakes[]={TEX_HEAD_BAKED,TEX_UPPER_BAKED,TEX_LOWER_BAKED,
                                 TEX_EYES_BAKED,TEX_SKIRT_BAKED,TEX_HAIR_BAKED};
    const unsigned owners[]={0x06,0x08,0x10,0x60,0x80,0x01};
    a.skirt=true;
    for (unsigned groups=0;groups<=all;++groups)
    {
        for (int j=0;j<MESH_ID_NUM_INDICES;++j) a.groups[j].visible=(groups&(1u<<j))!=0;
        for (unsigned hidden=0;hidden<64;++hidden)
        {
            unsigned expected=groups;
            for (unsigned j=0;j<6;++j)
            {
                a.hidden[bakes[j]]=(hidden&(1u<<j))!=0;
                if (a.hidden[bakes[j]]) expected&=~owners[j];
            }
            const auto body=BodyVisibility::read(a);
            const auto parts=body.sections();
            check(body.visible==expected,"mesh and bake intersection");
            check(parts.head==bool(expected&0x02) && parts.upper==bool(expected&0x08) &&
                  parts.lower==bool(expected&0x10),"articulated section selection");
            check(body.anatomy()==(expected&0x1a) && body.whole()==((expected&0x1a)==0x1a),
                  "accessory revived hidden body");
        }
    }
    a=Avatar{};
    a.built=false;
    check(!BodyVisibility::read(a).visible,"unbuilt avatar");
    a.built=true;
    a.mTEImages=false;
    check(!BodyVisibility::read(a).visible,"missing texture table");
    a.mTEImages=true;
    a.count=TEX_LOWER_BAKED;
    check(BodyVisibility::read(a).visible==0x0e,"short texture table");
    a.count=TEX_HAIR_BAKED+1;
    a.missingGroup=MESH_ID_LOWER_BODY;
    a.missingImage=TEX_HEAD_BAKED;
    check(BodyVisibility::read(a).visible==(ordinary&~0x16u),"missing joint or image");
    a.missingGroup=a.missingImage=-1;
    check(BodyVisibility::read(a).visible==ordinary,"reappearing body");
    a.skirt=true;
    for (int id=0;id<MESH_ID_NUM_INDICES;++id)
    {
        auto& lod=a.groups[id].mMeshParts;
        const unsigned bit=1u<<id;
        Part selected{id}, alternate{id};
        selected.empty=true;
        lod[1]=&selected;
        lod[2]=&alternate;
        auto state=BodyVisibility::read(a);
        check(state.visible==(all^bit) && state.transparent==bit && state.unverified==(all^bit),
              "zero alpha must suppress selected LOD including fallback");
        check(!(state.anatomy()&bit),"zero alpha revived anatomy");
        a.mIsDummy=true;
        check(BodyVisibility::read(a).visible==all,"dummy default material culled");
        a.mIsDummy=false;
        selected.known=false;
        state=BodyVisibility::read(a);
        check(state.visible==all && !state.transparent && state.unverified==all,"unknown replaced texture");
        selected.known=true;
        selected.valid=false;
        state=BodyVisibility::read(a);
        check(state.visible==all && !state.transparent && state.unverified==(all^bit),"stale LOD controlled alpha");
        alternate.visible=false;
        check(BodyVisibility::read(a).visible==(all^bit),"hidden mesh revived by fallback");
        lod[1]=lod[2]=nullptr;
    }
}

struct Entry
{
    const LLGLTFMaterial* pbr=nullptr;
    const LLMaterial* legacy=nullptr;
    Color color;
    int id=0;
    bool ready = true;
    bool isGLTFRenderMaterialReady() const { return ready; }
    const LLGLTFMaterial* getGLTFRenderMaterial() const
    {
        check(ready,"strict getter before material publication");
        return pbr;
    }
    const LLMaterial* getMaterialParams() const { return legacy; }
    const Color& getColor() const { return color; }
    int getID() const { return id; }
};

void attachments()
{
    Entry te;
    te.ready=false;
    check(faceVisible(te),"unresolved override was prematurely culled");
    check(llproxy::wornRule(te,true)==0.f,"unresolved override accessed");
    te.ready=true;
    check(faceVisible(te),"ordinary attachment");
    check(llproxy::wornRule(te,true)==.05f && llproxy::wornRule(te,false)==0.f,"pool blend rule");
    te.id=IMG_INVISIBLE;
    check(!faceVisible(te),"invisible legacy texture");
    LLMaterial mat;
    te.legacy=&mat;
    check(faceVisible(te),"legacy opaque");
    mat.mode=LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE;
    check(faceVisible(te),"legacy emissive");
    check(llproxy::wornRule(te,true)==0.f,"emissive cutout");
    mat.mode=LLMaterial::DIFFUSE_ALPHA_MODE_BLEND;
    check(!faceVisible(te),"legacy blend");
    mat.mode=LLMaterial::DIFFUSE_ALPHA_MODE_MASK;
    check(faceVisible(te),"legacy zero cutoff");
    mat.cutoff=1;
    check(llproxy::wornRule(te,true)==1.f/255.f,"authored cutoff");
    check(!faceVisible(te),"legacy positive cutoff");
    te.id=0;
    check(faceVisible(te),"unknown texture on legacy mask");
    te.color.mV[3]=0;
    check(!faceVisible(te),"legacy zero tint alpha");

    // PBR replaces the legacy controls even if the old tint is transparent.
    LLGLTFMaterial pbr;
    te.pbr=&pbr;
    pbr.mBaseColor.mV[3]=0;
    pbr.mTextureId[0]=IMG_INVISIBLE;
    check(faceVisible(te),"PBR opaque ignores alpha");
    check(llproxy::wornRule(te,true)==0.f,"opaque PBR ignores alpha");
    pbr.mAlphaMode=LLGLTFMaterial::ALPHA_MODE_MASK;
    pbr.mAlphaCutoff=0;
    check(faceVisible(te),"PBR zero cutoff");
    check(llproxy::wornRule(te,true)==0.f,"PBR zero cutoff ignores alpha");
    pbr.mAlphaCutoff=.5f;
    pbr.mBaseColor.mV[3]=1;
    check(!faceVisible(te),"PBR invisible masked texture");
    pbr.mTextureId[0]=0;
    pbr.mBaseColor.mV[3]=.49f;
    check(!faceVisible(te),"PBR uniformly below cutoff");
    pbr.mBaseColor.mV[3]=.5f;
    check(faceVisible(te),"PBR equality passes cutoff");
    check(llproxy::wornRule(te,false)==1.f,"PBR tint and cutoff");
    pbr.mAlphaMode=LLGLTFMaterial::ALPHA_MODE_BLEND;
    pbr.mBaseColor.mV[3]=0;
    check(!faceVisible(te),"PBR blend zero alpha");
    pbr.mBaseColor.mV[3]=.1f;
    check(faceVisible(te),"PBR partial blend");
    check(llproxy::wornRule(te,false)==.5f,"tinted PBR blend");
    pbr.mTextureId[0]=IMG_INVISIBLE;
    check(!faceVisible(te),"PBR invisible blended texture");
    pbr.mTextureId[0]=1;
    check(faceVisible(te),"attachment reappeared");
}
}

int main()
try
{
    body();
    attachments();
    std::cout<<"PASS proxy visibility, 16384 group and bake combinations, recovery, legacy and PBR\n";
    return 0;
}
catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
