// SPDX-License-Identifier: GPL-3.0-or-later
// Include the production tracker with a small scene and a deterministic clock.
#include <cassert>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <vector>
#include <map>
#include <unordered_map>

using U8 = uint8_t;
using U32 = uint32_t;
using S32 = int32_t;
using U64 = uint64_t;
using F64 = double;
struct LLUUID
{
    U32 id;
    LLUUID(U32 value = 0) : id(value) {}
    static const LLUUID null;
    bool isNull() const { return id == 0; }
    auto operator<=>(const LLUUID&) const = default;
};
const LLUUID LLUUID::null;
template<> struct std::hash<LLUUID>
{
    size_t operator()(const LLUUID& id) const { return id.id; }
};
static std::ostringstream loglines;
#define LL_INFOS(channel) loglines
#define LL_ENDL '\n'
#define LL_PROFILE_ZONE_SCOPED ((void)0)
static bool on_main_thread() { return true; }
struct LLFrameTimer
{
    static inline double now = 0;
    static double getElapsedSeconds() { return now; }
};
struct MeshRepo
{
    bool header = true, skin = false;
    bool hasHeader(LLUUID) const { return header; }
    bool hasSkinInfo(LLUUID) const { return skin; }
} gMeshRepo;

struct Part
{
    bool loaded = false, missing = false, mesh = true, terminal = true;
    S32 mNumVertices = 3, mNumIndices = 3;
    LLUUID asset = 333, mMeshID;
    std::vector<int> mJointNames{1}, mInvBindMatrix{1};
    const Part& getParams() const { return *this; }
    bool isMeshSculpt() const { return mesh; }
    const LLUUID& getSculptID() const { return asset; }
    bool isMeshAssetLoaded() const { return loaded; }
    bool isMeshAssetUnavaliable() const { return missing; }
    bool isSkinInfoUnavaliable() const { return terminal; }
    const Part* getSkinInfo() const { return mMeshID.isNull() ? nullptr : this; }
    int getNumVolumeFaces() const { return 1; }
    const Part& getVolumeFace(int) const { return *this; }
    Part* getVOVolume() { return this; }
};
struct Drawable
{
    Part* part = nullptr;
    Part* operator->() const { return part; }
    bool isNull() const { return !part; }
};
class LLViewerRegion {};
class LLVOAvatar;
class LLViewerObject
{
public:
    LLViewerRegion* region;
    LLUUID id;
    U32 local;
    LLViewerObject* parent = nullptr;
    std::vector<LLViewerObject*> children;
    bool dead = false, mesh = false;
    Drawable mDrawable;
    LLViewerObject(LLViewerRegion* r, U32 uuid, U32 slot) : region(r), id(uuid), local(slot) {}
    U32 getLocalID() const { return local; }
    const LLUUID& getID() const { return id; }
    LLViewerRegion* getRegion() const { return region; }
    bool isDead() const { return dead; }
    LLViewerObject* getParent() const { return parent; }
    auto& getChildren() { return children; }
    bool isMesh() const { return mesh; }
    Part* getVolume() { return mDrawable.part; }
    LLVOAvatar* asAvatar();
};
struct Joint
{
    LLViewerObject* root;
    bool isObjectAttached(LLViewerObject* obj) const { return root == obj; }
};
class LLVOAvatar : public LLViewerObject
{
public:
    using LLViewerObject::LLViewerObject;
    bool mIsDummy = false, self = false;
    std::map<int, Joint*> mAttachmentPoints;
    bool isSelf() const { return self; }
    bool isUIAvatar() const { return false; }
    bool isControlAvatar() const { return false; }
    size_t getAttachmentCount() const { return mAttachmentPoints.size(); }
};
LLVOAvatar* LLViewerObject::asAvatar() { return static_cast<LLVOAvatar*>(this); }
struct ObjectList
{
    std::unordered_map<LLUUID, LLViewerObject*> scene;
    LLViewerObject* findObject(LLUUID id) const
    {
        auto it = scene.find(id);
        return it == scene.end() ? nullptr : it->second;
    }
} gObjectList;

#include "delivery.inc"

int main()
{
    using namespace LLAttachmentDelivery;
    start();
    LLViewerRegion a, b;
    LLVOAvatar av(&a, 1, 21);
    gObjectList.scene[av.id] = &av;
    av.self = true;
    arrive(av);
    assert(session->people.empty());
    av.self = false;
    arrive(av);
    auto* wearer = lookup(av);
    assert(wearer && !wearer->revision);
    appearance(av, {});
    assert(wearer->revision == 1 && !wearer->outfit.size());
    appearance(av, {{{2, U8{0}}, {3, U8{5}}, {4, U8{5}}}, {7, 6, 6}});
    appearance(av, {{{4, U8{5}}, {2, U8{0}}, {3, U8{5}}}, {6, 7, 6}});
    assert(wearer->revision == 2 && wearer->outfit.size() == 6);
    assert(wearer->counts[static_cast<size_t>(Stage::Provisional)] == 4);
    appearance(av, {{{2, U8{5}}, {3, U8{5}}, {4, U8{5}}}, {6, 7, 6}});
    assert(wearer->revision == 3);
    appearance(av, {{{2, U8{5}}}, {}});
    auto expect = [&](Stage stage) {
        checkpoint(av, "test");
        assert(wearer->roots.at(2).stage == stage);
    };
    expect(Stage::Unobserved);
    receipt(&b, 22, 2, 21, 100, Route::Cached);
    expect(Stage::Unobserved);
    receipt(&a, 22, 2, 0, 0, Route::Filtered);
    expect(Stage::Filtered);
    receipt(&a, 22, 2, 21, 101, Route::Compressed);
    receipt(&a, 22, 2, 21, 102, Route::Cached);
    expect(Stage::Received);
    LLViewerObject root(&a, 2, 22);
    gObjectList.scene[root.id] = &root;
    wait(&root, 21);
    expect(Stage::Waiting);
    resolved(&root, &av);
    expect(Stage::Parent);
    root.parent = &av;
    expect(Stage::Joint);
    Joint joint{&root};
    av.mAttachmentPoints[6] = &joint;
    expect(Stage::Point);
    av.mAttachmentPoints.clear();
    av.mAttachmentPoints[5] = &joint;
    expect(Stage::NoMesh);
    LLViewerObject child(&a, 19, 39);
    child.mesh = true;
    child.parent = &root;
    root.children.push_back(&child);
    expect(Stage::Drawable);
    Part p;
    child.mDrawable.part = &p;
    expect(Stage::Demand);
    request(child, p.asset, 2);
    expect(Stage::Geometry);
    p.asset = 334;
    expect(Stage::Demand);
    p.loaded = true;
    p.mNumVertices = 1;
    expect(Stage::Placeholder);
    p.mNumVertices = 3;
    expect(Stage::Usable);
    gMeshRepo.header = false;
    expect(Stage::Skin);
    gMeshRepo.header = true;
    gMeshRepo.skin = true;
    expect(Stage::FailedSkin);
    p.terminal = false;
    expect(Stage::Skin);
    p.mMeshID = 333;
    expect(Stage::Skin);
    p.mMeshID = 334;
    p.mJointNames.clear();
    expect(Stage::Skin);
    p.mJointNames.push_back(1);
    expect(Stage::Usable);
    p.missing = true;
    expect(Stage::Unavailable);
    p.missing = false;
    p.mesh = false;
    expect(Stage::Unavailable);
    p.mesh = true;
    root.mesh = true;
    expect(Stage::Drawable); // a usable child cannot conceal a missing root mesh
    root.mesh = false;
    const auto changes = session->transitions;
    LLFrameTimer::now += 3;
    tick();
    assert(session->transitions == changes + 1);
    expect(Stage::Usable);
    assert(session->transitions == changes + 1);
    assert(wearer->roots.at(2).routes == 6);
    receipt(&a, 32, 12, 21, 103, Route::Ordinary);
    appearance(av, {{{12, U8{5}}}, {}}); // same number, new identity, object before appearance
    assert(wearer->revision == 5 && !wearer->roots.contains(2));
    assert(wearer->roots.at(12).stage == Stage::Received);
    receipt(&a, 32, 13, 21, 104, Route::Ordinary);
    retire(&a, 32, 12);
    assert(!session->find(12) && session->find(13));
    receipt(&b, 32, 14, 21, 105, Route::Cached);
    leaveRegion(&a);
    assert(!session->find(13) && session->find(14));
    retire(&b, 32, LLUUID::null);
    assert(session->objects.empty() && session->slots.empty() && session->byID.empty());
    LLVOAvatar replacement(&a, 1, 21);
    arrive(replacement);
    depart(av);
    assert(lookup(replacement) && !lookup(av));
    depart(replacement);
    assert(session->people.empty());

    for (U32 i = 1; i <= MAX_RECEIPTS + 4; ++i) receipt(&a, i, i, 21, i, Route::Compressed);
    assert(session->objects.size() == MAX_RECEIPTS && session->evictions == 4);
    assert(!session->find(4) && session->find(5));
    leaveRegion(&a);
    std::vector<LLVOAvatar> crowd;
    crowd.reserve(84);
    for (U32 i = 0; i < 84; ++i)
    {
        auto& person = crowd.emplace_back(&a, 100 + i, 21 + i);
        gObjectList.scene[person.id] = &person;
        appearance(person, {{{500 + i, U8{5}}}, {}});
        receipt(&a, 500 + i, 500 + i, 21 + i, 4, Route::Cached);
    }
    LLFrameTimer::now += 5;
    for (int i = 0; i < 84; ++i) tick();
    for (auto& person : crowd)
    {
        assert(lookup(person)->roots.begin()->second.stage == Stage::Received);
        depart(person);
    }
    for (U32 i = 0; i < 1100; ++i)
    {
        arrive(av);
        appearance(av, {{{2, U8{5}}, {3, U8{7}}}, {}});
        depart(av);
    }
    assert(session->people.empty() && session->transitions > MAX_TRANSITIONS);
    assert(session->entered == session->departed);
    finish();
    finish();
    assert(!session);
    std::cout << "Attachment delivery: identity, cache, adoption, geometry, skin, lifecycle and pressure passed\n";
}
