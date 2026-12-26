// SPDX-License-Identifier: GPL-3.0-or-later
// The order in which worn meshes are asked for, and the detail of the first request: calculate_score() of
// llmeshrepository.cpp and LLVOVolume::skinPendingLOD() of llvovolume.cpp, taken from the source.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>

using F32 = float;
using S32 = int;
using LLUUID = int;
template<class T> T llmax(T a, T b) { return std::max(a, b); }
struct LLVector3
{
    F32 x = 0, y = 0, z = 0;
    LLVector3() = default;
    LLVector3(F32 a, F32 b, F32 c) : x(a), y(b), z(c) {}
    explicit LLVector3(const F32* v) : x(v[0]), y(v[1]), z(v[2]) {}
    LLVector3 operator-(const LLVector3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    F32 magVec() const { return std::sqrt(x * x + y * y + z * z); }
};
struct Position
{
    F32 v[3] = {0, 0, 0};
    const F32* getF32ptr() const { return v; }
};
struct LLViewerCamera
{
    static LLViewerCamera* getInstance() { static LLViewerCamera camera; return &camera; }
    LLVector3 getOrigin() const { return {}; }
};
struct LLDrawable
{
    enum { RIGGED = 1 };
    Position position;
    bool placed = true, rigged = false;
    F32 radius = 1, mDistanceWRTCamera = 0;
    bool isState(int) const { return rigged; }
    const void* getEntry() const { return placed ? this : nullptr; }
    const Position& getPositionGroup() const { return position; }
    F32 getRadius() const { return radius; }
};
struct DrawablePointer
{
    LLDrawable* value = nullptr;
    LLDrawable* get() const { return value; }
    operator LLDrawable*() const { return value; }
};
struct LLVOAvatar
{
    LLDrawable body;
    DrawablePointer mDrawable;
    LLVector3 box[2] = {{0, 0, 0}, {1, 1, 2}};
    bool self = false, control = false, ui = false, shown = false;
    LLVOAvatar* wearer = nullptr;
    explicit LLVOAvatar(F32 distance = 0) { body.position.v[0] = distance; mDrawable.value = &body; }
    LLVOAvatar(const LLVOAvatar&) = delete;
    bool isSelf() const { return self; }
    bool isControlAvatar() const { return control; }
    bool isUIAvatar() const { return ui; }
    bool isFullyLoaded() const { return shown; }
    LLVOAvatar* getAttachedAvatar() { return wearer; }
    const LLVector3* getLastAnimExtents() const { return box; }
};
struct Sculpt { LLUUID getSculptTexture() const { return 7; } };
struct Repository
{
    bool header = false, skin = false;
    bool hasHeader(LLUUID) const { return header; }
    bool hasSkinInfo(LLUUID) const { return skin; }
} gMeshRepo;
struct LLVOVolume
{
    DrawablePointer mDrawable;
    LLVOAvatar* avatar = nullptr;
    bool worn = true, hud = false, animated = false, mSkinInfo = false, mSkinInfoUnavaliable = false;
    explicit LLVOVolume(LLVOAvatar* wearer = nullptr) : avatar(wearer), worn(wearer != nullptr) {}
    LLVOAvatar* getAvatar() const { return avatar; }
    bool isAttachment() const { return worn; }
    bool isMesh() const { return true; }
    bool isHUDAttachment() const { return hud; }
    bool isAnimatedObject() const { return animated; }
    bool isNoLOD() const { return false; }
    const Sculpt* getSculptParams() const { static Sculpt sculpt; return &sculpt; }
    S32 firstWornLOD(LLVOAvatar&, bool as_rigged) const { return as_rigged ? 3 : 1; }
    S32 skinPendingLOD();
};
#include "score.inc"
#include "worn.inc"

static F32 score(LLVOAvatar& person)
{
    LLVOVolume piece(&person);
    return calculate_score(&piece);
}

int main()
{
    // the own avatar, then the others from the nearest to the farthest, whatever they wear or do
    LLVOAvatar own(200), near(3), middle(12), far(60);
    own.self = true;
    far.box[1] = {40, 40, 40};
    near.body.mDistanceWRTCamera = 500; // the last time in view: not used
    assert(score(own) > score(near) && score(near) > score(middle) && score(middle) > score(far) && score(far) > 0);
    own.body.placed = false;
    assert(score(own) > score(near));

    // a piece that is not placed itself is ranked by its wearer, one whose wearer is not known is not ranked
    LLVOVolume orphan;
    orphan.worn = true;
    LLDrawable place;
    orphan.mDrawable.value = &place;
    assert(calculate_score(&orphan) < 0 && calculate_score(nullptr) < 0);

    // a worn animated object goes with its wearer, a free-standing one by its size and distance
    LLVOAvatar pet(100);
    pet.control = true;
    const F32 alone = score(pet);
    assert(alone > 0 && alone < score(middle));
    pet.wearer = &near;
    assert(score(pet) == score(near));
    pet.wearer = &own;
    assert(score(pet) == score(own));

    // scenery by size and distance
    LLVOVolume wall;
    assert(calculate_score(&wall) < 0);
    LLDrawable wall_place;
    wall_place.radius = 20;
    wall_place.mDistanceWRTCamera = 10;
    wall.mDrawable.value = &wall_place;
    assert(calculate_score(&wall) == 2.f);

    // until its skin is known a worn mesh is asked for at the wearer's level, behind the cloud and after it
    LLVOVolume piece(&near);
    assert(piece.skinPendingLOD() == 3);
    near.shown = true;
    assert(piece.skinPendingLOD() == 3);
    gMeshRepo.header = true; // the header says: no skin
    assert(piece.skinPendingLOD() == -1);
    gMeshRepo.skin = true;
    assert(piece.skinPendingLOD() == 3);
    piece.mSkinInfo = true;
    assert(piece.skinPendingLOD() == -1);
    piece.mSkinInfo = false;
    piece.hud = true;
    assert(piece.skinPendingLOD() == -1 && wall.skinPendingLOD() == -1);
    std::puts("PASS mesh order: own avatar, nearest to farthest, wanted detail first");
}
