// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llvoavatar.h"
#include "llavatarjoint.h"

#include <glm/glm.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <vector>

namespace llproxy
{
namespace person
{
using V = glm::dvec3;
using Axes = glm::dmat3;
using Vertices = std::vector<std::array<float,3>>;
using Indices = std::vector<U32>;
constexpr U32 vertexCount = 1910;
constexpr U32 indexCount = 3720*3;

// Partial bodies share the ring at the base of mTorso. Cap it only
// when one side is absent. A full torso remains one uninterrupted loft.
struct Sections
{
    bool head=true, upper=true, lower=true;
    // Parts whose skin is hidden while the rest of their section shows (an
    // alpha layer under shoes). Bits of the left side; the right side's follow,
    // then the two halves of the trunk.
    enum Limb : U32 { ARM=1, FOREARM=2, HAND=4, THIGH=8, SHIN=16, FOOT=32, CHEST=1<<12, HIPS=1<<13 };
    static constexpr U32 limbs=6;
    U32 gone=0;
    constexpr bool chest() const { return upper && !(gone & CHEST); }
    constexpr bool hips() const { return lower && !(gone & HIPS); }
    constexpr bool has(Limb limb,int side) const { return !(gone & (U32(limb)<<(side*limbs))); }
    // What the limbs that are gone would take: vertices, triangles
    constexpr std::array<U32,2> without() const
    {
        constexpr U32 size[limbs][2] = {{110,216},{86,168},{202,380},{110,216},{110,216},{110,216}};
        std::array<U32,2> sum{};
        for (int side=0;side<2;++side)
            for (U32 i=0;i<limbs;++i)
                if ((i<3 ? upper : lower) && !has(Limb(1u<<i),side))
                {
                    sum[0]+=size[i][0];
                    sum[1]+=size[i][1];
                }
        return sum;
    }
    constexpr U32 torsoRings() const
    {
        return chest() ? (hips() ? 16u : 11u) : (hips() ? 6u : 0u);
    }
    constexpr U32 vertices() const
    {
        return (torsoRings() ? 16u*torsoRings()+2u : 0u) +
            (head ? 196u : 0u) + (upper ? 796u : 0u) + (lower ? 660u : 0u) - without()[0];
    }
    constexpr U32 indices() const
    {
        return 3u*(32u*torsoRings() + (head ? 384u : 0u) +
            (upper ? 1528u : 0u) + (lower ? 1296u : 0u) - without()[1]);
    }
};
static_assert(Sections{}.vertices()==vertexCount && Sections{}.indices()==indexCount);

struct Joint
{
    V p, scale, end;
    Axes r;
};
using Pose = std::array<Joint,117>;

// Validate before doing arithmetic, including in fast-math builds.
inline bool bounded(float x)
{
    return (std::bit_cast<std::uint32_t>(x) & 0x7fffffffu) <= 0x49800000u;
}

template<class Vector>
inline bool vector3(const Vector& value, V& v)
{
    const auto& a = value.mV;
    if (!bounded(a[0]) || !bounded(a[1]) || !bounded(a[2])) return false;
    v = V(a[0],a[1],a[2]);
    return true;
}

template<class Quaternion>
inline bool rotation(const Quaternion& q, Axes& out)
{
    for (int i=0; i<4; ++i)
        if (!bounded(q.mQ[i])) return false;
    const double x=q.mQ[0], y=q.mQ[1], z=q.mQ[2], w=q.mQ[3];
    if (std::abs(x*x+y*y+z*z+w*w-1.) > .0001) return false;
    out = Axes(V(1-2*(y*y+z*z), 2*(x*y+w*z), 2*(x*z-w*y)),
               V(2*(x*y-w*z), 1-2*(x*x+z*z), 2*(y*z+w*x)),
               V(2*(x*z+w*y), 2*(y*z-w*x), 1-2*(x*x+y*y)));
    return true;
}

template<class Transform>
inline bool child(const Joint& parent, const Transform& local, Joint& out)
{
    V offset;
    Axes r;
    if (!vector3(local.getPosition(),offset) || !vector3(local.getScale(),out.scale) ||
        !rotation(local.getRotation(),r)) return false;
    if (glm::any(glm::lessThanEqual(out.scale,V(0))) ||
        glm::any(glm::greaterThan(out.scale,V(32)))) return false;
    if (local.getParent() && local.getParent()->getScaleChildOffset()) offset *= parent.scale;
    out.p = parent.p + parent.r*offset;
    out.r = parent.r*r;
    return true;
}

// Take local joint values once on the display thread. LLJoint's world
// accessors can update the live skeleton. Match LLXformMatrix::update in
// double precision instead, including the animated root and a seated parent.
inline bool readPose(LLVOAvatar& avatar, Pose& pose, Sections sections={})
{
    if (!sections.vertices() || avatar.isDead() || avatar.isControlAvatar() || avatar.isUIAvatar()) return false;
    auto* root = avatar.getRootJoint();
    const auto& bones = avatar.getSkeleton();
    if (!root) return false;
    Joint base{}, origin{};
    base.p = V(0);
    base.r = Axes(1.);
    base.scale = V(1.);
    auto* rootTransform = root->getXform();
    if (auto* seat = rootTransform->getParent())
    {
        if (!vector3(seat->getWorldPosition(),base.p) || !rotation(seat->getWorldRotation(),base.r) ||
            !vector3(seat->getScale(),base.scale)) return false;
    }
    if (!child(base,*rootTransform,origin)) return false;

    // Canonical animated indices in avatar_skeleton.xml. Verify names and
    // ancestry before indexing the pose. No joint pointers survive the call.
    struct Slot { int index, parent; std::string_view name; };
    static constexpr Slot slots[] = {
        {0,-1,"mPelvis"},
        {1,0,"mSpine1"},
        {2,1,"mSpine2"},
        {3,2,"mTorso"},
        {4,3,"mSpine3"},
        {5,4,"mSpine4"},
        {6,5,"mChest"},
        {7,6,"mNeck"},
        {8,7,"mHead"},
        {58,6,"mCollarLeft"},
        {59,58,"mShoulderLeft"},
        {60,59,"mElbowLeft"},
        {61,60,"mWristLeft"},
        {62,61,"mHandMiddle1Left"},
        {63,62,"mHandMiddle2Left"},
        {64,63,"mHandMiddle3Left"},
        {65,61,"mHandIndex1Left"},
        {66,65,"mHandIndex2Left"},
        {67,66,"mHandIndex3Left"},
        {68,61,"mHandRing1Left"},
        {69,68,"mHandRing2Left"},
        {70,69,"mHandRing3Left"},
        {71,61,"mHandPinky1Left"},
        {72,71,"mHandPinky2Left"},
        {73,72,"mHandPinky3Left"},
        {74,61,"mHandThumb1Left"},
        {75,74,"mHandThumb2Left"},
        {76,75,"mHandThumb3Left"},
        {77,6,"mCollarRight"},
        {78,77,"mShoulderRight"},
        {79,78,"mElbowRight"},
        {80,79,"mWristRight"},
        {81,80,"mHandMiddle1Right"},
        {82,81,"mHandMiddle2Right"},
        {83,82,"mHandMiddle3Right"},
        {84,80,"mHandIndex1Right"},
        {85,84,"mHandIndex2Right"},
        {86,85,"mHandIndex3Right"},
        {87,80,"mHandRing1Right"},
        {88,87,"mHandRing2Right"},
        {89,88,"mHandRing3Right"},
        {90,80,"mHandPinky1Right"},
        {91,90,"mHandPinky2Right"},
        {92,91,"mHandPinky3Right"},
        {93,80,"mHandThumb1Right"},
        {94,93,"mHandThumb2Right"},
        {95,94,"mHandThumb3Right"},
        {107,0,"mHipRight"},
        {108,107,"mKneeRight"},
        {109,108,"mAnkleRight"},
        {110,109,"mFootRight"},
        {111,110,"mToeRight"},
        {112,0,"mHipLeft"},
        {113,112,"mKneeLeft"},
        {114,113,"mAnkleLeft"},
        {115,114,"mFootLeft"},
        {116,115,"mToeLeft"},
    };
    for (const Slot& s : slots)
    {
        // All sections depend on the pelvis through mTorso. Head and arms
        // need the remaining spine. A hidden limb cannot veto a visible one.
        if (s.index>=107 ? !sections.lower :
            s.index>=58 ? !sections.upper :
            s.index>=7 ? !sections.head :
            s.index>=4 && !sections.upper && !sections.head) continue;
        if (size_t(s.index)>=bones.size()) return false;
        auto* bone = bones[s.index];
        auto* parent = s.parent<0 ? root : bones[s.parent];
        auto& dst = pose[s.index];
        V end;
        if (!bone || bone->getJointNum()!=s.index || bone->getName()!=s.name ||
            bone->getParent()!=parent || bone->getXform()->getParent()!=parent->getXform() ||
            !child(s.parent<0 ? origin : pose[s.parent], *bone->getXform(), dst) ||
            !vector3(bone->getEnd(),end)) return false;
        dst.end = dst.p + dst.r*(dst.scale*end);
        if (glm::length(dst.p-origin.p)>8. || glm::length(dst.end-dst.p)>4.) return false;
    }
    return true;
}

inline bool unit(V v, V& result)
{
    const double length = glm::length(v);
    if (length<=1.e-6) return false;
    result = v/length;
    return true;
}

// Closed shells mirror the coverage_person.py proof kept under the tag archive/llrender-redesign/2026-12-23.
// Keep winding and vertex order deterministic so every pose can share indices.
struct Shape
{
    Vertices& vertices;
    Indices& indices;
    struct Ring { V p, u, v; };
    struct Profile { double t, shift, depth, width; };

    void point(const V& p)
    {
        vertices.push_back({float(p.x),float(p.y),float(p.z)});
    }

    void triangle(U32 a, U32 b, U32 c)
    {
        indices.push_back(a);
        indices.push_back(b);
        indices.push_back(c);
    }

    template<U32 sides>
    void loft(const Ring* rings, U32 count)
    {
        static const auto circle = [] {
            std::array<glm::dvec2,sides> table;
            for (U32 j=0; j<sides; ++j)
            {
                const double angle = 6.2831853071795864769*j/sides;
                table[j] = glm::dvec2(std::cos(angle),std::sin(angle));
            }
            return table;
        }();
        const auto first = U32(vertices.size());
        for (U32 i=0; i<count; ++i)
        {
            const Ring& ring = rings[i];
            for (const auto& t : circle) point(ring.p+t.x*ring.u+t.y*ring.v);
        }
        const auto cap = U32(vertices.size());
        point(rings[0].p);
        point(rings[count-1].p);
        for (U32 i=first; i<cap-sides; ++i)
            triangle(i,(i-first+1)%sides ? i+1 : i+1-sides,i+sides);
        for (U32 i=first; i<cap-sides; ++i)
        {
            const auto next = (i-first+1)%sides ? i+1 : i+1-sides;
            triangle(next,next+sides,i+sides);
        }
        for (U32 j=0; j<sides; ++j) triangle(first+(j+1)%sides,first+j,cap);
        for (U32 j=0; j<sides; ++j) triangle(cap-sides+j,cap-sides+(j+1)%sides,cap+1);
    }

    bool shaft(const Joint& a, const Joint& b, std::initializer_list<Profile> profile)
    {
        V side, front;
        const V d = b.p-a.p;
        if (!unit(glm::cross(d,a.r[0]),side) || !unit(glm::cross(side,d),front)) return false;
        Ring rings[9];
        if (profile.size()<2 || profile.size()>9) return false;
        U32 n=0;
        for (const auto& p : profile)
            rings[n++] = {a.p+d*p.t+front*p.shift,front*p.depth,side*p.width};
        loft<12>(rings,n);
        return true;
    }

    bool hand(const Joint* wrist)
    {
        // Thumb, index, middle, ring and pinky relative to the wrist slot.
        constexpr int digit[] = {13,4,1,7,10};
        constexpr double radii[] = {.015,.011,.011,.010,.009};
        const V palm = (wrist[4].p+wrist[1].p+wrist[7].p+wrist[10].p)*.25;
        V across, normal;
        if (!unit(wrist[4].p-wrist[10].p,across) ||
            !unit(glm::cross(palm-wrist->p,across),normal)) return false;
        constexpr double shape[][3] = {
            {-.18,.020,.015},{.15,.032,.020},{.68,.043,.022},{1,.042,.016},{1.12,.032,.009}};
        Ring rings[5];
        U32 n=0;
        for (const auto& p : shape)
            rings[n++] = {wrist->p+p[0]*(palm-wrist->p),across*p[1],normal*p[2]};
        loft<10>(rings,n);
        for (int i=0;i<5;++i)
        {
            constexpr double scales[] = {1.15,.97,.87,.6};
            for (int j=0;j<4;++j)
            {
                const auto& bone = wrist[digit[i]+(j==3 ? 2 : j)];
                const double r = radii[i]*scales[j];
                V axis, v;
                if (!unit(bone.end-bone.p,axis) || !unit(glm::cross(axis,bone.r[0]),v)) return false;
                rings[j] = {j==3 ? bone.end : bone.p,bone.r[0]*r,v*r};
            }
            loft<7>(rings,4);
        }
        return true;
    }

    bool shoe(const Joint& ankle, const Joint& foot, const Joint& toe)
    {
        const auto& r = ankle.r;
        const double length = glm::dot(toe.p-ankle.p,r[0]);
        const double depth = -glm::dot(foot.p-ankle.p,r[2]);
        if (length<=.05 || depth<=.02) return false;
        constexpr double shape[][4] = {
            {-.39,.015,-.20,-.77},{-.32,.036,-.02,-.94},{-.15,.045,.09,-.94},
            {.03,.046,.16,-.76},{.26,.052,.04,-.70},{.49,.062,-.25,-.87},
            {.72,.067,-.42,-.94},{.91,.055,-.52,-.94},{1,.025,-.60,-.86}};
        Ring rings[9];
        U32 n=0;
        for (const auto& p : shape)
            rings[n++] = {ankle.p+p[0]*length*r[0]+.5*(p[2]+p[3])*depth*r[2],
                          r[1]*p[1],r[2]*(.5*(p[2]-p[3])*depth)};
        loft<12>(rings,n);
        return true;
    }

    bool build(const Pose& pose, Sections sections={})
    {
        Ring rings[16];
        U32 n=0;
        auto section = [&](const Joint& bone, std::initializer_list<Profile> profile)
        {
            for (const auto& p : profile)
                rings[n++] = {bone.p+bone.r[2]*p.t+bone.r[0]*p.shift,
                              bone.r[0]*p.depth,bone.r[1]*p.width};
        };
        if (sections.hips())
            section(pose[0],{{-.195,-.009,.063,.113},{-.156,-.009,.103,.171},{-.101,-.010,.136,.198},
                             {-.042,-.010,.141,.201},{.021,.002,.122,.180}});
        if (sections.hips() || sections.chest())
            section(pose[3],{{-.020,.016,.115,.158}});
        if (sections.chest())
        {
            section(pose[3],{{.043,.023,.104,.133},{.104,.023,.102,.127}});
            section(pose[6],{{-.060,.019,.106,.133},{.004,.020,.116,.147},{.070,.032,.122,.162},
                             {.124,.021,.111,.168},{.169,.001,.097,.174},{.203,-.006,.082,.166},
                             {.229,-.008,.065,.114},{.252,-.006,.048,.061}});
        }
        if (n) loft<16>(rings,n);
        if (sections.head)
        {
            if (!shaft(pose[7],pose[8],{{-.30,0,.057,.063},{.10,0,.050,.053},
                                        {.8,0,.043,.049},{1.4,0,.054,.054}})) return false;
            n=0;
            section(pose[8],{{-.047,.080,.027,.030},{-.028,.054,.073,.054},{.003,.040,.093,.069},
                             {.038,.031,.111,.083},{.071,.026,.113,.091},{.103,.020,.106,.092},
                             {.143,.019,.092,.080},{.166,.015,.066,.059},{.181,.012,.030,.026}});
            loft<16>(rings,n);
        }
        for (int side=0;side<2;++side)
        {
            const Joint* arm = &pose[side ? 78 : 59];
            const Joint* leg = &pose[side ? 107 : 112];
            const auto has=[&](Sections::Limb limb) { return sections.has(limb,side); };
            if (sections.upper && ((has(Sections::ARM) && !shaft(arm[0],arm[1],{
                {-.22,.000,.023,.027},{-.16,.003,.055,.051},{.00,.007,.070,.066},
                {.20,.009,.067,.059},{.43,.012,.056,.052},{.69,.007,.050,.046},
                {.95,.000,.041,.039},{1.08,-.003,.034,.032},{1.14,0,.018,.018}})) ||
                (has(Sections::FOREARM) && !shaft(arm[1],arm[2],{
                {-.12,.000,.025,.024},{.02,.001,.043,.040},{.22,.003,.046,.045},
                {.42,.004,.042,.041},{.70,.004,.032,.034},{.97,.002,.025,.030},{1.06,0,.020,.024}})) ||
                (has(Sections::HAND) && !hand(arm+2)))) return false;
            if (sections.lower && ((has(Sections::THIGH) && !shaft(leg[0],leg[1],{
                {-.13,-.018,.068,.064},{.01,-.021,.096,.090},{.21,-.022,.109,.098},
                {.38,-.010,.101,.091},{.55,.000,.089,.082},{.77,.005,.073,.070},
                {.98,.000,.062,.060},{1.07,-.003,.049,.048},{1.12,0,.031,.030}})) ||
                (has(Sections::SHIN) && !shaft(leg[1],leg[2],{
                {-.10,-.005,.044,.043},{.02,-.007,.062,.059},{.16,-.016,.063,.058},
                {.32,-.026,.067,.063},{.48,-.028,.064,.060},{.66,-.018,.052,.047},
                {.88,-.012,.040,.036},{1,-.005,.039,.037},{1.08,0,.026,.026}})) ||
                (has(Sections::FOOT) && !shoe(leg[2],leg[3],leg[4])))) return false;
        }
        return true;
    }
};
} // namespace person

// Display-thread only. An empty selection or failure leaves both streams intact.
// The caller owns both streams and may append several avatars in one batch.
inline bool appendPerson(LLVOAvatar& avatar, std::vector<std::array<float,3>>& vertices,
                         std::vector<U32>& indices, person::Sections sections={})
{
    const auto v = vertices.size(), i = indices.size();
    constexpr auto limit = (std::numeric_limits<U32>::max)();
    const U32 nv=sections.vertices(), ni=sections.indices();
    if (!nv || v>limit-nv || i>limit-ni) return false;
    person::Pose pose;
    if (!person::readPose(avatar,pose,sections)) return false;
    // Reserve before writing. Retain geometric growth for crowd batches.
    if (vertices.capacity()<v+nv) vertices.reserve(v+v/2+nv);
    if (indices.capacity()<i+ni) indices.reserve(i+i/2+ni);
    if (person::Shape{vertices,indices}.build(pose,sections) &&
        vertices.size()==v+nv && indices.size()==i+ni) return true;
    vertices.resize(v);
    indices.resize(i);
    return false;
}
} // namespace llproxy
