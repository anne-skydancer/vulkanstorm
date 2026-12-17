// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file llvolume_diff_corpus.h
 * @brief The corpus of the llvolume differential test, shared by two test programs.
 *
 * INTEGRATION_TEST_llvolume_diff includes this file against the llvolume.h/.cpp of the tree; INTEGRATION_TEST_llvolume_ref
 * includes it against tests/llvolume_ref/llvolume.h/.cpp, a verbatim copy of vkstorm-release's llvolume (Firestorm 7.2.5
 * plus the five mesh security fixes; its one change is the first #include in llvolume.cpp). Both run the same code
 * and write one record per case: every output of the volume code reduced to an MD5 per field, so that the two
 * programs can be compared bit for bit, and a difference names the case and the field.
 *
 * Nothing here may read memory the code under test did not write (padding, unused vector lanes), and nothing may
 * run the reference code on an input it handles with undefined behaviour (the empty vectors of cacheOptimize and
 * remap, a missing value in the legacy shape import): those inputs are the named bug fixes, tested in
 * llvolume_diff_test.cpp against the tree's code alone.
 */

#ifndef LL_LLVOLUME_DIFF_CORPUS_H
#define LL_LLVOLUME_DIFF_CORPUS_H

#include "linden_common.h"
#include "llvolume.h"
#include "llmd5.h"
#include "llsdserialize.h"
#include "llmatrix4a.h"
#include "m3math.h"
#include "m4math.h"

#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace llvolume_diff
{

// ---------------------------------------------------------------- records

class Field
{
public:
    template<class T> void pod(const T& value)
    {
        mMd5.update(reinterpret_cast<const uint8_t*>(&value), sizeof(T));
    }
    void bytes(const void* data, size_t size)
    {
        if (size)
        {
            mMd5.update(static_cast<const uint8_t*>(data), size);
        }
    }
    void s32(S32 v) { pod(v); }
    void u32(U32 v) { pod(v); }
    void f32(F32 v) { pod(v); }
    void flag(bool v) { pod(static_cast<U8>(v ? 1 : 0)); }
    void text(const std::string& s) { pod(static_cast<U32>(s.size())); bytes(s.data(), s.size()); }
    void v3(const LLVector4a& v) { const F32* p = v.getF32ptr(); f32(p[0]); f32(p[1]); f32(p[2]); }
    void v4(const LLVector4a& v) { const F32* p = v.getF32ptr(); f32(p[0]); f32(p[1]); f32(p[2]); f32(p[3]); }
    void v2(const LLVector2& v) { f32(v.mV[0]); f32(v.mV[1]); }
    void v3f(const LLVector3& v) { f32(v.mV[0]); f32(v.mV[1]); f32(v.mV[2]); }

    std::string digest()
    {
        mMd5.finalize();
        char hex[33];
        mMd5.hex_digest(hex);
        return std::string(hex);
    }

private:
    LLMD5 mMd5;
};

struct Rec
{
    std::string mName;
    std::vector<std::pair<std::string, std::string>> mFields;

    void add(const std::string& field, Field& f) { mFields.emplace_back(field, f.digest()); }
    void add(const std::string& field, const std::string& value) { mFields.emplace_back(field, value); }
};

using Recs = std::vector<Rec>;

inline void write_recs(const std::string& path, const Recs& recs)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    for (const Rec& r : recs)
    {
        out << r.mName;
        for (const auto& f : r.mFields)
        {
            out << '\t' << f.first << '=' << f.second;
        }
        out << '\n';
    }
}

// name -> the rest of the line
inline std::map<std::string, std::string> read_recs(const std::string& path)
{
    std::map<std::string, std::string> result;
    std::ifstream in(path, std::ios::binary);
    std::string line;
    while (std::getline(in, line))
    {
        size_t tab = line.find('\t');
        result[line.substr(0, tab)] = tab == std::string::npos ? std::string() : line.substr(tab + 1);
    }
    return result;
}

inline std::map<std::string, std::string> to_map(const Recs& recs)
{
    std::map<std::string, std::string> result;
    for (const Rec& r : recs)
    {
        std::string rest;
        for (size_t i = 0; i < r.mFields.size(); ++i)
        {
            rest += (i ? "\t" : "") + r.mFields[i].first + "=" + r.mFields[i].second;
        }
        result[r.mName] = rest;
    }
    return result;
}

// ---------------------------------------------------------------- deterministic data

struct Lcg
{
    U32 mState;
    explicit Lcg(U32 seed) : mState(seed) {}
    U32 next() { mState = mState * 1664525u + 1013904223u; return mState >> 8; }
};

// ---------------------------------------------------------------- dumps

// The release text leaves the weights of vertices that a short or malformed Weights blob does not reach unwritten
// (allocateWeights does not clear them); the tree gives them a fixed value (a named fix, asserted in the test on the tree
// alone). The mesh cases with such blobs do not compare the weights (0): unpacking ends with cacheOptimize, which reorders
// the vertices, so the unwritten lanes do not stay behind the reached ones. -1 compares all.
inline S32& weight_limit()
{
    static S32 limit = -1;
    return limit;
}

// the number of vertices the Weights loop of unpackVolumeFacesInternal gets through
inline S32 weights_reached(const LLSD::Binary& w, S32 num_verts)
{
    size_t idx = 0;
    S32 vertex = 0;
    while (idx < w.size() && vertex < num_verts)
    {
        U8 joint = w[idx++];
        U32 influences = 0;
        while (joint != 0xFF && idx < w.size())
        {
            if (idx + 1 >= w.size())
            {
                idx = w.size();
                break;
            }
            idx += 2;
            ++influences;
            if (influences >= 4)
            {
                joint = 0xFF;
            }
            else if (idx < w.size())
            {
                joint = w[idx++];
            }
            else
            {
                joint = 0xFF;
            }
        }
        ++vertex;
    }
    return vertex;
}

// Case problems found while building the corpus (an expectation the code under test must meet in every program).
inline std::vector<std::string>& problems()
{
    static std::vector<std::string> list;
    return list;
}

inline void dump_face(Rec& r, const std::string& tag, const LLVolumeFace& face)
{
    const S32 nv = face.mNumVertices;
    const S32 ni = face.mNumIndices;
    Field head;
    head.s32(face.mID);
    head.u32(face.mTypeMask);
    head.s32(face.mBeginS);
    head.s32(face.mBeginT);
    head.s32(face.mNumS);
    head.s32(face.mNumT);
    head.s32(nv);
    head.s32(ni);
    head.flag(face.mOptimized);
    head.flag(face.mWeightsScrubbed);
    head.v2(face.mTexCoordExtents[0]);
    head.v2(face.mTexCoordExtents[1]);
    head.v3f(face.mNormalizedScale);
    head.flag(face.mExtents != nullptr);
    if (face.mExtents)
    {
        head.v3(face.mExtents[0]);
        head.v3(face.mExtents[1]);
    }
    head.flag(face.mCenter != nullptr);
    if (face.mCenter)
    {
        head.v3(*face.mCenter);
    }
    head.s32(static_cast<S32>(face.mJointRiggingInfoTab.size()));
    r.add(tag + ".head", head);

    if (nv > 0)
    {
        if (face.mPositions)
        {
            Field f;
            for (S32 i = 0; i < nv; ++i) { f.v3(face.mPositions[i]); }
            r.add(tag + ".pos", f);
        }
        if (face.mNormals)
        {
            Field f;
            for (S32 i = 0; i < nv; ++i) { f.v3(face.mNormals[i]); }
            r.add(tag + ".norm", f);
        }
        if (face.mTexCoords)
        {
            Field f;
            for (S32 i = 0; i < nv; ++i) { f.v2(face.mTexCoords[i]); }
            r.add(tag + ".tc", f);
        }
        if (face.mTangents)
        {
            Field f;
            for (S32 i = 0; i < nv; ++i) { f.v4(face.mTangents[i]); }
            r.add(tag + ".tan", f);
        }
        if (face.mWeights)
        {
            const S32 n = weight_limit() < 0 ? nv : std::min(nv, weight_limit());
            if (n > 0)
            {
                Field f;
                for (S32 i = 0; i < n; ++i) { f.v4(face.mWeights[i]); }
                r.add(tag + ".w", f);
            }
        }
    }
    if (ni > 0 && face.mIndices)
    {
        Field f;
        f.bytes(face.mIndices, sizeof(U16) * static_cast<size_t>(ni));
        r.add(tag + ".idx", f);
    }
}

inline void dump_params(Rec& r, const std::string& tag, const LLVolumeParams& p)
{
    Field a;
    a.f32(p.getBeginS());
    a.f32(p.getEndS());
    a.f32(p.getHollow());
    a.f32(p.getBeginT());
    a.f32(p.getEndT());
    a.f32(p.getRatioX());
    a.f32(p.getRatioY());
    a.f32(p.getShearX());
    a.f32(p.getShearY());
    a.f32(p.getTwist());
    a.f32(p.getTwistBegin());
    a.f32(p.getRadiusOffset());
    a.f32(p.getTaperX());
    a.f32(p.getTaperY());
    a.f32(p.getRevolutions());
    a.f32(p.getSkew());
    a.pod(p.getProfileParams().getCurveType());
    a.pod(p.getPathParams().getCurveType());
    a.pod(p.getSculptType());
    a.flag(p.isSculpt());
    a.flag(p.isMeshSculpt());
    a.flag(p.isConvex());
    r.add(tag + ".get", a);

    Field b;
    std::ostringstream s;
    s << p;
    b.text(s.str());
    r.add(tag + ".print", b);

    Field c;
    std::ostringstream l;
    p.exportLegacyStream(l);
    c.text(l.str());
    r.add(tag + ".legacy", c);

    Field d;
    std::ostringstream n;
    LLSDSerialize::toNotation(p.asLLSD(), n);
    d.text(n.str());
    r.add(tag + ".llsd", d);
}

inline void dump_volume_shape(Rec& r, LLVolume& v)
{
    Field vol;
    vol.s32(v.getNumFaces());
    vol.s32(v.getNumVolumeFaces());
    vol.f32(v.getDetail());
    vol.f32(v.getSurfaceArea());
    vol.u32(v.mFaceMask);
    vol.u32(v.generateFaceMask());
    vol.flag(v.isConvex());
    vol.pod(v.getProfileType());
    vol.pod(v.getPathType());
    vol.s32(v.getSculptLevel());
    vol.flag(v.isUnique());
    S32 vcount = 0;
    vol.s32(v.getNumTriangles(&vcount));
    vol.s32(vcount);
    for (S32 i = 0; i < v.getNumFaces(); ++i)
    {
        vol.flag(v.isCap(i));
        vol.flag(v.isFlat(i));
    }
    vol.v3f(v.mLODScaleBias);
    r.add("vol", vol);

    const LLProfile& profile = v.getProfile();
    Field pf;
    pf.s32(profile.getTotal());
    pf.s32(profile.getTotalOut());
    pf.flag(profile.isOpen());
    pf.flag(profile.isConcave());
    for (size_t i = 0; i < profile.mProfile.size(); ++i) { pf.v3(profile.mProfile[i]); }
    for (const LLProfile::Face& f : profile.mFaces)
    {
        pf.s32(f.mIndex);
        pf.s32(f.mCount);
        pf.f32(f.mScaleU);
        pf.flag(f.mCap);
        pf.flag(f.mFlat);
        pf.pod(f.mFaceID);
    }
    r.add("profile", pf);

    const LLPath& path = v.getPath();
    Field pa;
    pa.s32(path.getPathLength());
    pa.flag(path.isOpen());
    pa.f32(path.getStep());
    for (size_t i = 0; i < path.mPath.size(); ++i)
    {
        const LLPath::PathPt& pt = path.mPath[i];
        pa.v3(pt.mPos);
        pa.v3(pt.mScale);
        pa.f32(pt.mTexT);
        pa.v3(pt.mRot.mMatrix[0]);
        pa.v3(pt.mRot.mMatrix[1]);
        pa.v3(pt.mRot.mMatrix[2]);
    }
    r.add("path", pa);

    Field mesh;
    mesh.s32(static_cast<S32>(v.getMesh().size()));
    for (size_t i = 0; i < v.getMesh().size(); ++i) { mesh.v3(v.getMesh()[i]); }
    r.add("mesh", mesh);

    Field hull;
    hull.s32(v.mNumHullPoints);
    hull.s32(v.mNumHullIndices);
    for (S32 i = 0; i < v.mNumHullPoints && v.mHullPoints; ++i) { hull.v3(v.mHullPoints[i]); }
    if (v.mHullIndices)
    {
        hull.bytes(v.mHullIndices, sizeof(U16) * static_cast<size_t>(v.mNumHullIndices));
    }
    r.add("hull", hull);
}

inline bool face_usable(const LLVolumeFace& f)
{
    return f.mNumVertices > 0 && f.mNumIndices > 0 && f.mPositions && f.mIndices;
}

inline void dump_volume(Rec& r, LLVolume& v)
{
    dump_volume_shape(r, v);
    for (S32 i = 0; i < v.getNumVolumeFaces(); ++i)
    {
        dump_face(r, "f" + std::to_string(i), v.getVolumeFace(i));
    }
}

inline void dump_face_ops(Rec& r, const std::string& tag, const LLVolumeFace& base)
{
    {
        LLVolumeFace f(base);
        f.optimize(2.f);
        dump_face(r, tag + "opt2", f);
    }
    {
        LLVolumeFace f(base);
        f.optimize(0.5f);
        dump_face(r, tag + "opt05", f);
    }
    {
        LLVolumeFace f(base);
        f.remap();
        dump_face(r, tag + "remap", f);
    }
    {
        LLVolumeFace f(base);
        const bool ok = f.cacheOptimize(false);
        Field o;
        o.flag(ok);
        r.add(tag + "cache0.ret", o);
        dump_face(r, tag + "cache0", f);
    }
    {
        LLVolumeFace f(base);
        const bool ok = f.cacheOptimize(true);
        Field o;
        o.flag(ok);
        r.add(tag + "cache1.ret", o);
        dump_face(r, tag + "cache1", f);
    }
    if (base.mTexCoords)
    {
        LLVolumeFace f(base);
        f.createTangents();
        dump_face(r, tag + "tan", f);
    }
    {
        LLVolumeFace f(base);
        f.createOctree();
        Field o;
        o.flag(f.getOctree() != nullptr);
        r.add(tag + "octree", o);
    }
}

// What the viewer does with a volume's faces afterwards: picking, silhouettes, the vertex remap and cache passes.
// generated: the faces were built from the volume's own profile and path (the silhouette code relies on that)
inline void dump_volume_ops(Rec& r, LLVolume& v, bool generated, bool lod_counts = false)
{
    const LLVector4a segs[][2] = {
        { LLVector4a(-1.f, 0.f, 0.f), LLVector4a(1.f, 0.f, 0.f) },
        { LLVector4a(0.f, -1.f, 0.f), LLVector4a(0.f, 1.f, 0.f) },
        { LLVector4a(0.f, 0.f, -1.f), LLVector4a(0.f, 0.f, 1.f) },
        { LLVector4a(-1.f, -1.f, -1.f), LLVector4a(1.f, 1.f, 1.f) },
        { LLVector4a(-0.3f, 0.2f, 1.f), LLVector4a(0.2f, -0.1f, -1.f) },
    };
    Field hit;
    for (const auto& seg : segs)
    {
        LLVector4a end = seg[1];
        LLVector4a point, normal, tangent;
        point.clear(); normal.clear(); tangent.clear();
        LLVector2 tc(0.f, 0.f);
        S32 face = v.lineSegmentIntersect(seg[0], end, -1, &point, &tc, &normal, &tangent);
        hit.s32(face);
        if (face >= 0)
        {
            hit.v3(end);
            hit.v3(point);
            hit.v3(normal);
            hit.v2(tc);
        }
    }
    r.add("pick", hit);

    // the faces' silhouettes, one face mask at a time (bit i is face i) and all of them at once
    Field sil;
    for (S32 i = -1; generated && i < v.getNumVolumeFaces() && i < 31; ++i)
    {
        std::vector<LLVector3> verts, norms;
        v.generateSilhouetteVertices(verts, norms, LLVector3(0.3f, -0.5f, 0.8f), LLMatrix4(), LLMatrix3(), i < 0 ? -1 : (1 << i));
        sil.s32(static_cast<S32>(verts.size()));
        for (const LLVector3& p : verts) { sil.v3f(p); }
        for (const LLVector3& p : norms) { sil.v3f(p); }
        if (i < 0)
        {
            continue;
        }
        std::vector<S32> edge;
        v.getVolumeFace(i).generateSilhouetteEdge(&v, edge);
        sil.s32(static_cast<S32>(edge.size()));
        sil.bytes(edge.data(), edge.size() * sizeof(S32));
    }
    r.add("silhouette", sil);

    // the triangle counts of the four LODs, twice: the second call is answered from the volume's cache
    if (generated && lod_counts)
    {
        S32 first[4] = { 0, 0, 0, 0 }, second[4] = { 0, 0, 0, 0 };
        LLVolume::getLoDTriangleCounts(v.getParams(), first, &v);
        LLVolume::getLoDTriangleCounts(v.getParams(), second, &v);
        Field c;
        c.bytes(first, sizeof(first));
        c.bytes(second, sizeof(second));
        r.add("lodCounts", c);
        if (std::memcmp(first, second, sizeof(first)) != 0)
        {
            problems().push_back(r.mName + ": getLoDTriangleCounts differs between the first and the cached call");
        }
    }

    for (S32 i = 0; i < v.getNumVolumeFaces(); ++i)
    {
        const LLVolumeFace& base = v.getVolumeFace(i);
        if (!face_usable(base))
        {
            continue;
        }
        dump_face_ops(r, "g" + std::to_string(i), base);
    }

    // copies in and out, and the volume-level passes
    {
        LLVolume::face_list_t faces;
        v.copyFacesTo(faces);
        Field o;
        o.s32(static_cast<S32>(faces.size()));
        r.add("copyFacesTo", o);

        LLVolumeParams params;
        LLPointer<LLVolume> w = new LLVolume(params, 1.f);
        w->copyFacesFrom(faces);
        for (S32 i = 0; i < w->getNumVolumeFaces(); ++i)
        {
            dump_face(r, "cff" + std::to_string(i), w->getVolumeFace(i));
        }
    }
}

// ---------------------------------------------------------------- volume parameters

struct ShapeSet
{
    F32 mBeginS, mEndS, mHollow;
    F32 mBeginT, mEndT, mScaleX, mScaleY, mShearX, mShearY, mTwist, mTwistBegin, mRadius, mTaperX, mTaperY, mRevs, mSkew;
};

inline LLVolumeParams make_params(U8 profile, U8 hole, U8 path, const ShapeSet& s)
{
    LLVolumeParams p;
    p.setType(static_cast<U8>(profile | hole), path);
    p.setBeginAndEndS(s.mBeginS, s.mEndS);
    p.setBeginAndEndT(s.mBeginT, s.mEndT);
    p.setHollow(s.mHollow);
    p.setRatio(s.mScaleX, s.mScaleY);
    p.setShear(s.mShearX, s.mShearY);
    p.setTwistEnd(s.mTwist);
    p.setTwistBegin(s.mTwistBegin);
    p.setRadiusOffset(s.mRadius);
    p.setTaper(s.mTaperX, s.mTaperY);
    p.setRevolutions(s.mRevs);
    p.setSkew(s.mSkew);
    return p;
}

inline const std::vector<ShapeSet>& shape_sets()
{
    //             beginS endS  hollow beginT endT  scx   scy   shx    shy    twist  twb    rad    tpx    tpy   revs  skew
    static const std::vector<ShapeSet> sets = {
        { 0.f,   1.f,  0.f,  0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.2f,  0.7f, 0.f,  0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.f,   1.f,  0.f,  0.15f, 0.8f, 1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.f,   1.f,  0.3f, 0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.1f,  0.9f, 0.9f, 0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.f,   1.f,  0.f,  0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.5f,  -0.5f, 0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.f,   1.f,  0.25f, 0.f, 1.f,  0.4f, 0.7f, 0.f,   0.f,   -0.3f, 0.2f,  0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.f,   1.f,  0.f,  0.f,  1.f,  1.f,  1.f,  0.2f,  -0.1f, 0.f,   0.f,   0.f,   0.f,   0.f,  1.f,  0.f },
        { 0.f,   1.f,  0.f,  0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.4f, -0.3f, 1.f, 0.f },
        { 0.f,   1.f,  0.f,  0.f,  1.f,  1.f,  1.f,  0.f,   0.f,   0.f,   0.f,   -0.4f, 0.f,   0.f,  2.5f, 0.3f },
        { 0.05f, 0.95f, 0.4f, 0.1f, 0.9f, 0.6f, 0.8f, 0.1f,  0.1f,  0.25f, -0.25f, 0.3f, -0.2f, 0.2f, 3.f,  -0.2f },
        { 0.f,   1.f,  0.f,  0.f,  1.f,  0.f,  0.f,  0.f,   0.f,   0.f,   0.f,   0.f,   0.f,   0.f,  4.f,  0.f },
    };
    return sets;
}

inline const std::vector<F32>& details()
{
    static const std::vector<F32> d = { 1.f, 1.5f, 2.5f, 4.f };
    return d;
}

inline void corpus_shapes(Recs& out)
{
    const U8 profiles[] = { LL_PCODE_PROFILE_CIRCLE, LL_PCODE_PROFILE_SQUARE, LL_PCODE_PROFILE_ISOTRI,
                            LL_PCODE_PROFILE_EQUALTRI, LL_PCODE_PROFILE_RIGHTTRI, LL_PCODE_PROFILE_CIRCLE_HALF };
    const U8 holes[] = { LL_PCODE_HOLE_SAME, LL_PCODE_HOLE_CIRCLE, LL_PCODE_HOLE_SQUARE, LL_PCODE_HOLE_TRIANGLE };
    const U8 paths[] = { LL_PCODE_PATH_LINE, LL_PCODE_PATH_CIRCLE, LL_PCODE_PATH_CIRCLE2, LL_PCODE_PATH_TEST,
                         LL_PCODE_PATH_FLEXIBLE };
    const auto& sets = shape_sets();
    for (U8 profile : profiles)
    {
        for (U8 hole : holes)
        {
            for (U8 path : paths)
            {
                for (size_t si = 0; si < sets.size(); ++si)
                {
                    const LLVolumeParams params = make_params(profile, hole, path, sets[si]);
                    const std::string base = "shape/p" + std::to_string(profile) + "h" + std::to_string(hole >> 4) + "/path"
                                             + std::to_string(path) + "/s" + std::to_string(si);
                    Rec pr;
                    pr.mName = base + "/params";
                    dump_params(pr, "p", params);
                    out.push_back(std::move(pr));

                    for (size_t di = 0; di < details().size(); ++di)
                    {
                        for (int single = 0; single < 2; ++single)
                        {
                            // the single-face build only for the first set and the extreme details
                            if (single && (si != 0 || (di != 0 && di != 3)))
                            {
                                continue;
                            }
                            LLPointer<LLVolume> v = new LLVolume(params, details()[di], single != 0, (si & 1) != 0);
                            Rec r;
                            r.mName = base + "/d" + std::to_string(di) + (single ? "/single" : "");
                            dump_volume(r, *v);
                            // the face passes and picking only on a spread of shapes: they cost the most
                            if (si == 0 || si == 3 || si == 5 || si == 10)
                            {
                                dump_volume_ops(r, *v, true, di == 0 && !single);
                            }
                            out.push_back(std::move(r));
                        }
                    }
                }
            }
        }
    }
}

// setters at and beyond their limits, validate(), and the legacy import and export
inline void corpus_params(Recs& out)
{
    const F32 values[] = { -2.f, -1.f, -0.5f, -0.001f, 0.f, 0.001f, 0.1f, 0.5f, 0.99f, 1.f, 1.5f, 2.f, 4.5f, 5.f };
    const U8 prof_types[] = { LL_PCODE_PROFILE_CIRCLE, LL_PCODE_PROFILE_SQUARE, LL_PCODE_PROFILE_ISOTRI,
                              LL_PCODE_PROFILE_EQUALTRI, LL_PCODE_PROFILE_RIGHTTRI, LL_PCODE_PROFILE_CIRCLE_HALF,
                              static_cast<U8>(LL_PCODE_PROFILE_CIRCLE | LL_PCODE_HOLE_SQUARE),
                              static_cast<U8>(LL_PCODE_PROFILE_SQUARE | LL_PCODE_HOLE_TRIANGLE) };
    int n = 0;
    for (U8 prof : prof_types)
    {
        for (U8 path : { LL_PCODE_PATH_LINE, LL_PCODE_PATH_CIRCLE, LL_PCODE_PATH_CIRCLE2, LL_PCODE_PATH_TEST })
        {
            for (F32 a : values)
            {
                Rec r;
                r.mName = "setters/" + std::to_string(n++);
                LLVolumeParams p;
                p.setType(prof, path);
                Field ret;
                ret.flag(p.setHollow(a));
                ret.flag(p.setBeginAndEndS(a, 1.f));
                ret.flag(p.setBeginAndEndS(0.f, a));
                ret.flag(p.setBeginAndEndT(a, 1.f));
                ret.flag(p.setBeginAndEndT(0.f, a));
                ret.flag(p.setRatio(a));
                ret.flag(p.setRatio(a, 1.f));
                ret.flag(p.setShear(a));
                ret.flag(p.setShear(0.f, a));
                ret.flag(p.setTwistBegin(a));
                ret.flag(p.setTwistEnd(a));
                ret.flag(p.setTaperX(a));
                ret.flag(p.setTaperY(a));
                ret.flag(p.setRevolutions(a));
                ret.flag(p.setRadiusOffset(a));
                ret.flag(p.setSkew(a));
                r.add("returns", ret);
                dump_params(r, "p", p);
                out.push_back(std::move(r));
            }
        }
    }
    // setType with bad types (the corrected types and the return value)
    for (int pt = 0; pt < 256; pt += 5)
    {
        for (int pa : { 0, 1, 0x10, 0x20, 0x30, 0x40, 0x80, 0x90, 0xff })
        {
            Rec r;
            r.mName = "setType/" + std::to_string(pt) + "/" + std::to_string(pa);
            LLVolumeParams p;
            Field ret;
            ret.flag(p.setType(static_cast<U8>(pt), static_cast<U8>(pa)));
            r.add("returns", ret);
            dump_params(r, "p", p);
            out.push_back(std::move(r));
        }
    }
    for (U8 curve : { LL_PCODE_PATH_LINE, LL_PCODE_PATH_CIRCLE, LL_PCODE_PATH_CIRCLE2 })
    {
        for (F32 a : { 0.f, 0.3f, 1.f })
        {
            for (F32 b : { 0.f, 0.5f, 1.f })
            {
                for (F32 c : { -0.5f, 0.f, 0.5f })
                {
                    Rec r;
                    r.mName = "validate/" + std::to_string(curve) + "/" + std::to_string(a) + "/" + std::to_string(b) + "/"
                              + std::to_string(c);
                    Field ret;
                    ret.flag(LLVolumeParams::validate(LL_PCODE_PROFILE_CIRCLE, a, 1.f - b * 0.5f, b * 0.9f, curve, a, 1.f - b * 0.3f,
                                                      1.f - b, 1.f - a, c, c * 0.5f, c, -c, 0.f, b, c * 0.7f, 1.f + a, c * 0.5f));
                    r.add("returns", ret);
                    out.push_back(std::move(r));
                }
            }
        }
    }
    // reduceS and reduceT
    {
        int k = 0;
        for (F32 b : { 0.f, 0.25f, 0.5f })
        {
            for (F32 e : { 0.5f, 0.75f, 1.f })
            {
                Rec r;
                r.mName = "reduce/" + std::to_string(k++);
                LLVolumeParams p = make_params(LL_PCODE_PROFILE_CIRCLE, LL_PCODE_HOLE_SAME, LL_PCODE_PATH_CIRCLE, shape_sets()[10]);
                p.reduceS(b, e);
                p.reduceT(e - 0.5f, 1.f - b);
                dump_params(r, "p", p);
                out.push_back(std::move(r));
            }
        }
    }
}

// the LLSD forms of the parameters (whole and in parts, well-formed and not), and their ordering
inline void dump_profile_params(Field& f, const LLProfileParams& p)
{
    f.pod(p.getCurveType());
    f.f32(p.getBegin());
    f.f32(p.getEnd());
    f.f32(p.getHollow());
}

inline void dump_path_params(Field& f, const LLPathParams& p)
{
    f.pod(p.getCurveType());
    f.f32(p.getBegin());
    f.f32(p.getEnd());
    f.f32(p.getScaleX());
    f.f32(p.getScaleY());
    f.f32(p.getShearX());
    f.f32(p.getShearY());
    f.f32(p.getTwist());
    f.f32(p.getTwistBegin());
    f.f32(p.getRadiusOffset());
    f.f32(p.getTaperX());
    f.f32(p.getTaperY());
    f.f32(p.getRevolutions());
    f.f32(p.getSkew());
}

inline void corpus_llsd(Recs& out)
{
    std::vector<LLVolumeParams> list;
    const auto& sets = shape_sets();
    for (U8 profile : { LL_PCODE_PROFILE_CIRCLE, LL_PCODE_PROFILE_SQUARE, LL_PCODE_PROFILE_ISOTRI, LL_PCODE_PROFILE_CIRCLE_HALF })
    {
        for (U8 path : { LL_PCODE_PATH_LINE, LL_PCODE_PATH_CIRCLE, LL_PCODE_PATH_TEST })
        {
            for (size_t si = 0; si < sets.size(); si += 2)
            {
                list.push_back(make_params(profile, LL_PCODE_HOLE_SAME, path, sets[si]));
            }
        }
    }
    int k = 0;
    for (const LLVolumeParams& p : list)
    {
        Rec r;
        r.mName = "llsd/" + std::to_string(k++);
        LLSD whole = p.asLLSD();
        LLVolumeParams q;
        Field ret;
        ret.flag(q.fromLLSD(whole));
        r.add("whole.ret", ret);
        dump_params(r, "whole", q);

        LLSD psd = p.getProfileParams().asLLSD();
        LLProfileParams pp;
        Field pf;
        pf.flag(pp.fromLLSD(psd));
        dump_profile_params(pf, pp);
        r.add("profile", pf);

        LLSD asd = p.getPathParams().asLLSD();
        LLPathParams pa;
        Field pt;
        pt.flag(pa.fromLLSD(asd));
        dump_path_params(pt, pa);
        r.add("path", pt);

        // not well-formed: empty, one part missing, a part of the wrong type
        LLSD empty;
        LLVolumeParams q2;
        LLProfileParams pp2;
        LLPathParams pa2;
        Field bad;
        bad.flag(q2.fromLLSD(empty));
        bad.flag(pp2.fromLLSD(empty));
        bad.flag(pa2.fromLLSD(empty));
        dump_params(r, "empty", q2);
        LLSD partial = p.asLLSD();
        partial.erase("path");
        LLVolumeParams q3;
        bad.flag(q3.fromLLSD(partial));
        dump_params(r, "nopath", q3);
        LLSD wrong = p.asLLSD();
        wrong["profile"] = "not a map";
        LLVolumeParams q4;
        bad.flag(q4.fromLLSD(wrong));
        dump_params(r, "wrongprofile", q4);
        r.add("bad", bad);
        out.push_back(std::move(r));
    }
    Rec order;
    order.mName = "llsd/order";
    Field f;
    for (const LLVolumeParams& a : list)
    {
        for (const LLVolumeParams& b : list)
        {
            f.flag(a < b);
            f.flag(a == b);
        }
    }
    order.add("matrix", f);
    out.push_back(std::move(order));
}

// faces built by hand: pushVertex, pushIndex, fillFromLegacyData, swapData, the passes on the result
inline void corpus_faces(Recs& out)
{
    Lcg rng(4242u);
    for (S32 verts : { 3, 4, 40, 300 })
    {
        {
            Rec r;
            r.mName = "face/push/" + std::to_string(verts);
            LLVolumeFace f;
            f.mCenter->clear();   // the constructor leaves the centre unset
            auto frac = [&rng]() { return static_cast<F32>(rng.next() % 2000) / 1000.f - 1.f; };
            for (S32 i = 0; i < verts; ++i)
            {
                LLVector4a pos(frac(), frac(), frac()), norm(frac(), frac(), 1.f);
                norm.normalize3();
                f.pushVertex(pos, norm, LLVector2(frac(), frac()));
            }
            for (S32 i = 0; i < (verts / 3) * 3; ++i)
            {
                f.pushIndex(static_cast<U16>(rng.next() % verts));
            }
            dump_face(r, "pushed", f);
            dump_face_ops(r, "pushed", f);

            // the legacy vertex-data route
            std::vector<LLVolumeFace::VertexData> vd;
            std::vector<U16> idx;
            for (S32 i = 0; i < f.mNumVertices; ++i)
            {
                LLVolumeFace::VertexData d;
                d.setPosition(f.mPositions[i]);
                d.setNormal(f.mNormals[i]);
                d.mTexCoord = f.mTexCoords[i];
                vd.push_back(d);
            }
            for (S32 i = 0; i < f.mNumIndices; ++i)
            {
                idx.push_back(f.mIndices[i]);
            }
            LLVolumeFace g;
            g.mCenter->clear();
            g.fillFromLegacyData(vd, idx);
            dump_face(r, "legacy", g);
            LLVolumeFace h;
            h.mCenter->clear();
            h.swapData(g);
            dump_face(r, "swapped", h);
            dump_face(r, "swappedFrom", g);
            out.push_back(std::move(r));
        }
    }
}

// text for the legacy import: a shape exported by exportLegacyStream, and variants of it that the importer must read
inline std::string legacy_text(size_t shape)
{
    const LLVolumeParams p = make_params(static_cast<U8>(shape % 6), LL_PCODE_HOLE_SAME,
                                         (shape & 1) ? LL_PCODE_PATH_CIRCLE : LL_PCODE_PATH_LINE, shape_sets()[(shape * 5) % shape_sets().size()]);
    std::ostringstream s;
    p.exportLegacyStream(s);
    return s.str();
}

inline std::string with_blank_lines(const std::string& text, int mode)
{
    std::string out;
    std::istringstream in(text);
    std::string line;
    int i = 0;
    if (mode == 1)
    {
        out += "\n";                    // before the first keyword
    }
    while (std::getline(in, line))
    {
        out += line + "\n";
        if (mode == 2 || (mode == 3 && (i % 3) == 0) || (mode == 4 && i == 3))
        {
            out += "\n";
        }
        if (mode == 5)
        {
            out += "   \t \n";          // blanks only
        }
        ++i;
    }
    return out;
}

inline std::string temp_dir()
{
    for (const char* name : { "TMPDIR", "TEMP", "TMP" })
    {
        const char* v = std::getenv(name);
        if (v && *v)
        {
            return v;
        }
    }
    return ".";
}

// Imports a text through importLegacyStream and, from a file in the temp folder, through importFile.
inline void import_case(Rec& r, const std::string& text, const std::string& file_tag)
{
    {
        LLVolumeParams p;
        std::istringstream in(text);
        Field ret;
        ret.flag(p.importLegacyStream(in));
        r.add("stream.ret", ret);
        dump_params(r, "stream", p);
    }
    {
        const std::string path = temp_dir() + "/llvolume_diff_" + file_tag + ".txt";
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            f << text;
        }
        LLFILE* fp = LLFile::fopen(path, "rb");
        if (fp)
        {
            LLVolumeParams p;
            Field ret;
            ret.flag(p.importFile(fp));
            r.add("file.ret", ret);
            dump_params(r, "file", p);
            LLFile::close(fp);
        }
        LLFile::remove(path);
    }
}

// the case names that hold a named bug fix's trigger input, compared against the plain case rather than the reference
inline void corpus_import(Recs& out, std::vector<std::pair<std::string, std::string>>* blank_pairs)
{
    for (size_t shape = 0; shape < 12; ++shape)
    {
        const std::string text = legacy_text(shape);
        Rec plain;
        plain.mName = "import/plain/" + std::to_string(shape);
        import_case(plain, text, "plain" + std::to_string(shape));
        out.push_back(std::move(plain));

        // the exporter's own output, written to a file and back
        {
            Rec r;
            r.mName = "export/" + std::to_string(shape);
            const LLVolumeParams p = make_params(static_cast<U8>(shape % 6), LL_PCODE_HOLE_SAME, LL_PCODE_PATH_CIRCLE,
                                                 shape_sets()[shape % shape_sets().size()]);
            const std::string path = temp_dir() + "/llvolume_diff_export" + std::to_string(shape) + ".txt";
            LLFILE* fp = LLFile::fopen(path, "wb");
            if (fp)
            {
                Field ret;
                ret.flag(p.exportFile(fp));
                LLFile::close(fp);
                r.add("ret", ret);
                std::ifstream in(path, std::ios::binary);
                std::stringstream buf;
                buf << in.rdbuf();
                Field t;
                t.text(buf.str());
                r.add("text", t);
                LLFile::remove(path);
            }
            out.push_back(std::move(r));
        }

        // text variants the importer reads the same way: other whitespace, unknown keywords
        std::string spaced = text;
        for (size_t i = 0; i < spaced.size(); ++i)
        {
            if (spaced[i] == '\t')
            {
                spaced.replace(i, 1, "  \t ");
                i += 3;
            }
        }
        Rec rs;
        rs.mName = "import/spaced/" + std::to_string(shape);
        import_case(rs, spaced, "spaced" + std::to_string(shape));
        out.push_back(std::move(rs));

        std::string extra = text;
        const size_t brace = extra.find("{");
        if (brace != std::string::npos)
        {
            extra.insert(brace + 2, "\t\tnonsense\t42\n");
        }
        Rec re;
        re.mName = "import/unknown/" + std::to_string(shape);
        import_case(re, extra, "unknown" + std::to_string(shape));
        out.push_back(std::move(re));

        // the named fix: blank lines. The tree's result must equal the plain case; the reference may differ.
        for (int mode = 1; mode <= 5; ++mode)
        {
            Rec r;
            r.mName = "fix/blank/" + std::to_string(shape) + "/" + std::to_string(mode);
            import_case(r, with_blank_lines(text, mode), "blank" + std::to_string(shape) + "_" + std::to_string(mode));
            if (blank_pairs)
            {
                blank_pairs->emplace_back(r.mName, "import/plain/" + std::to_string(shape));
            }
            out.push_back(std::move(r));
        }
    }
}

// ---------------------------------------------------------------- sculpts

inline std::vector<U8> sculpt_bitmap(U16 w, U16 h, S32 comps, int pattern)
{
    std::vector<U8> data(static_cast<size_t>(w) * h * static_cast<size_t>(comps));
    Lcg rng(1234u + static_cast<U32>(w) * 31u + h);
    for (U16 y = 0; y < h; ++y)
    {
        for (U16 x = 0; x < w; ++x)
        {
            U8* px = &data[(static_cast<size_t>(y) * w + x) * static_cast<size_t>(comps)];
            switch (pattern)
            {
            case 0:     // a smooth ramp
                px[0] = static_cast<U8>(w > 1 ? x * 255 / (w - 1) : 0);
                px[1] = static_cast<U8>(h > 1 ? y * 255 / (h - 1) : 0);
                px[2] = static_cast<U8>((x + y) & 255);
                break;
            case 1:     // noise
                px[0] = static_cast<U8>(rng.next());
                px[1] = static_cast<U8>(rng.next());
                px[2] = static_cast<U8>(rng.next());
                break;
            case 2:     // all zero
                px[0] = px[1] = px[2] = 0;
                break;
            case 3:     // all full
                px[0] = px[1] = px[2] = 255;
                break;
            default:    // a bump
                px[0] = static_cast<U8>(128 + ((x * 7 + y * 3) % 100) - 50);
                px[1] = static_cast<U8>(128 + ((x * 5 + y * 11) % 90) - 45);
                px[2] = static_cast<U8>(128 + ((x * 3 + y * 5) % 80) - 40);
                break;
            }
            for (S32 c = 3; c < comps; ++c)
            {
                px[c] = 255;
            }
        }
    }
    return data;
}

inline void corpus_sculpts(Recs& out)
{
    const U8 types[] = { LL_SCULPT_TYPE_SPHERE, LL_SCULPT_TYPE_TORUS, LL_SCULPT_TYPE_PLANE, LL_SCULPT_TYPE_CYLINDER };
    const U8 flags[] = { 0, LL_SCULPT_FLAG_INVERT, LL_SCULPT_FLAG_MIRROR, LL_SCULPT_FLAG_INVERT | LL_SCULPT_FLAG_MIRROR };
    const std::pair<U16, U16> sizes[] = { { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 32 }, { 33, 17 }, { 2, 2 }, { 1, 1 } };
    const LLUUID sculpt_id("11111111-2222-3333-4444-555555555555");
    int n = 0;
    for (U8 type : types)
    {
        for (U8 flag : flags)
        {
            LLVolumeParams params;
            params.setType(LL_PCODE_PROFILE_CIRCLE, LL_PCODE_PATH_CIRCLE);
            params.setSculptID(sculpt_id, static_cast<U8>(type | flag));
            for (const auto& size : sizes)
            {
                for (int pattern = 0; pattern < 5; ++pattern)
                {
                    for (F32 detail : { 1.5f, 4.f })
                    {
                        for (S32 comps : { 3, 4 })
                        {
                            // 4 components only for the ramp: the alpha channel is not read
                            if (comps == 4 && pattern != 0)
                            {
                                continue;
                            }
                            const std::vector<U8> bitmap = sculpt_bitmap(size.first, size.second, comps, pattern);
                            for (S32 level : { 0, 1 })
                            {
                                if (level == 1 && (pattern != 0 || comps != 3))
                                {
                                    continue;
                                }
                                LLPointer<LLVolume> v = new LLVolume(params, detail);
                                v->sculpt(size.first, size.second, static_cast<S8>(comps), bitmap.data(), level, (n & 1) != 0);
                                Rec r;
                                r.mName = "sculpt/" + std::to_string(n++) + "/t" + std::to_string(type | flag) + "/"
                                          + std::to_string(size.first) + "x" + std::to_string(size.second) + "/pat"
                                          + std::to_string(pattern) + "/c" + std::to_string(comps) + "/d"
                                          + std::to_string(static_cast<int>(detail * 10)) + "/l" + std::to_string(level);
                                dump_volume(r, *v);
                                out.push_back(std::move(r));
                            }
                        }
                    }
                }
            }
            // no usable data: the placeholders, visible and not
            for (int visible = 0; visible < 2; ++visible)
            {
                for (F32 detail : { 1.f, 2.5f })
                {
                    struct Empty { U16 w, h; S8 comps; bool null_data; };
                    for (const Empty& e : { Empty{ 0, 0, 0, true }, Empty{ 8, 8, 3, true }, Empty{ 0, 8, 3, false },
                                            Empty{ 8, 0, 3, false }, Empty{ 8, 8, 2, false } })
                    {
                        const std::vector<U8> bitmap = sculpt_bitmap(8, 8, 3, 0);
                        LLPointer<LLVolume> v = new LLVolume(params, detail);
                        v->sculpt(e.w, e.h, e.comps, e.null_data ? nullptr : bitmap.data(), 0, visible != 0);
                        Rec r;
                        r.mName = "sculpt/empty/" + std::to_string(n++) + "/t" + std::to_string(type | flag) + "/v"
                                  + std::to_string(visible);
                        dump_volume(r, *v);
                        out.push_back(std::move(r));
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------- mesh assets

inline LLSD::Binary lcg_bytes(Lcg& rng, size_t n)
{
    LLSD::Binary b(n);
    for (size_t i = 0; i < n; ++i)
    {
        b[i] = static_cast<U8>(rng.next());
    }
    return b;
}

inline LLSD mesh_face(Lcg& rng, size_t verts, bool normals, bool texcoords, int weights_mode, int index_mode,
                      size_t index_count)
{
    LLSD f;
    f["PositionDomain"]["Min"] = LLSD::emptyArray();
    f["PositionDomain"]["Max"] = LLSD::emptyArray();
    f["TexCoord0Domain"]["Min"] = LLSD::emptyArray();
    f["TexCoord0Domain"]["Max"] = LLSD::emptyArray();
    for (int i = 0; i < 3; ++i)
    {
        f["PositionDomain"]["Min"].append(-0.5 - 0.25 * i);
        f["PositionDomain"]["Max"].append(0.5 + 0.125 * i);
    }
    for (int i = 0; i < 2; ++i)
    {
        f["TexCoord0Domain"]["Min"].append(0.0);
        f["TexCoord0Domain"]["Max"].append(1.0 + i);
    }
    f["Position"] = lcg_bytes(rng, verts * 6);
    if (normals)
    {
        f["Normal"] = lcg_bytes(rng, verts * 6);
    }
    if (texcoords)
    {
        f["TexCoord0"] = lcg_bytes(rng, verts * 4);
    }
    LLSD::Binary idx;
    for (size_t i = 0; i < index_count; ++i)
    {
        U16 v = 0;
        switch (index_mode)
        {
        case 0: v = static_cast<U16>(i % verts); break;                          // sequential
        case 1: v = static_cast<U16>(rng.next() % verts); break;                 // random
        case 2: v = static_cast<U16>((i / 3 * 2 + i % 3) % verts); break;        // overlapping strips
        default: v = static_cast<U16>(verts - 1 - (i % verts)); break;           // reversed
        }
        idx.push_back(static_cast<U8>(v & 0xff));
        idx.push_back(static_cast<U8>(v >> 8));
    }
    f["TriangleList"] = idx;
    if (weights_mode == 1)
    {
        // valid blob: one to three influences per vertex, then the end marker
        LLSD::Binary w;
        for (size_t i = 0; i < verts; ++i)
        {
            const U32 k = 1 + rng.next() % 3;
            for (U32 j = 0; j < k; ++j)
            {
                w.push_back(static_cast<U8>(rng.next() % 40));
                const U16 influence = static_cast<U16>(rng.next());
                w.push_back(static_cast<U8>(influence & 0xff));
                w.push_back(static_cast<U8>(influence >> 8));
            }
            w.push_back(0xff);
        }
        f["Weights"] = w;
    }
    else if (weights_mode == 2)
    {
        f["Weights"] = lcg_bytes(rng, verts * 3 + rng.next() % 17);   // arbitrary bytes
    }
    else if (weights_mode == 3)
    {
        f["Weights"] = lcg_bytes(rng, rng.next() % 9);                // far too short
    }
    return f;
}

// sculpt_flag >= 0: the volume's parameters are those of a mesh (sculpt type MESH or'ed with the flag), as in the viewer
inline void unpack_case(Rec& r, LLSD& mdl, bool optimise, int sculpt_flag = -1)
{
    std::string z = zip_llsd(mdl);
    LLVolumeParams params;
    if (sculpt_flag >= 0)
    {
        params.setSculptID(LLUUID("22222222-3333-4444-5555-666666666666"), static_cast<U8>(LL_SCULPT_TYPE_MESH | sculpt_flag));
    }
    LLPointer<LLVolume> v = new LLVolume(params, 1.f);
    Field ret;
    const bool ok = v->unpackVolumeFaces(reinterpret_cast<U8*>(z.data()), static_cast<S32>(z.size()));
    ret.flag(ok);
    r.add("unpack.ret", ret);
    dump_volume(r, *v);

    // the stream overload
    {
        LLPointer<LLVolume> vs = new LLVolume(params, 1.f);
        std::istringstream in(z, std::ios::binary);
        Field o;
        o.flag(vs->unpackVolumeFaces(in, static_cast<S32>(z.size())));
        r.add("unpackStream.ret", o);
        for (S32 i = 0; i < vs->getNumVolumeFaces(); ++i)
        {
            dump_face(r, "s" + std::to_string(i), vs->getVolumeFace(i));
        }
    }

    // a mesh has no silhouette
    if (sculpt_flag >= 0)
    {
        std::vector<LLVector3> verts, norms;
        v->generateSilhouetteVertices(verts, norms, LLVector3(0.3f, -0.5f, 0.8f), LLMatrix4(), LLMatrix3(), -1);
        if (!verts.empty() || !norms.empty())
        {
            problems().push_back(r.mName + ": generateSilhouetteVertices of a mesh volume returned vertices");
        }
    }

    bool all_usable = v->getNumVolumeFaces() > 0;
    for (S32 i = 0; i < v->getNumVolumeFaces(); ++i)
    {
        all_usable = all_usable && face_usable(v->getVolumeFace(i));
    }
    if (optimise && ok && all_usable)
    {
        for (bool tangents : { false, true })
        {
            LLPointer<LLVolume> v2 = new LLVolume(params, 1.f);
            std::string z2 = z;
            v2->unpackVolumeFaces(reinterpret_cast<U8*>(z2.data()), static_cast<S32>(z2.size()));
            Field o;
            o.flag(v2->cacheOptimize(tangents));
            r.add(tangents ? "volcache1.ret" : "volcache0.ret", o);
            for (S32 i = 0; i < v2->getNumVolumeFaces(); ++i)
            {
                dump_face(r, std::string(tangents ? "c1f" : "c0f") + std::to_string(i), v2->getVolumeFace(i));
            }
        }
        dump_volume_ops(r, *v, false);
    }
}

inline void corpus_meshes(Recs& out)
{
    Lcg rng(777u);
    int n = 0;
    const size_t vertex_counts[] = { 3, 4, 5, 17, 100, 1001, 4096, 20000 };
    for (size_t verts : vertex_counts)
    {
        for (int nt = 0; nt < 4; ++nt)               // normals, texcoords
        {
            for (int weights = 0; weights < 4; ++weights)
            {
                for (int index_mode = 0; index_mode < 4; ++index_mode)
                {
                    // the big ones only in the plain variants, they cost the most
                    if (verts >= 4096 && (weights > 1 || index_mode > 1 || nt != 3))
                    {
                        continue;
                    }
                    LLSD mdl = LLSD::emptyArray();
                    mdl.append(mesh_face(rng, verts, (nt & 1) != 0, (nt & 2) != 0, weights, index_mode, verts >= 3 ? (verts / 3) * 3 : 3));
                    if (verts < 1000)
                    {
                        mdl.append(mesh_face(rng, verts / 2 + 3, true, true, weights == 1 ? 1 : 0, 1, 12));
                    }
                    Rec r;
                    r.mName = "mesh/" + std::to_string(n++) + "/v" + std::to_string(verts) + "/nt" + std::to_string(nt) + "/w"
                              + std::to_string(weights) + "/i" + std::to_string(index_mode);
                    weight_limit() = (weights < 2 || weights_reached(mdl[0]["Weights"].asBinary(), static_cast<S32>(verts)) >= static_cast<S32>(verts)) ? -1 : 0;
                    unpack_case(r, mdl, verts <= 1001);
                    weight_limit() = -1;
                    out.push_back(std::move(r));
                }
            }
        }
    }
    // meshes with the parameters of a mesh asset, every flag
    for (int flag : { 0, static_cast<int>(LL_SCULPT_FLAG_INVERT), static_cast<int>(LL_SCULPT_FLAG_MIRROR),
                      static_cast<int>(LL_SCULPT_FLAG_INVERT | LL_SCULPT_FLAG_MIRROR) })
    {
        for (size_t verts : { size_t(17), size_t(100) })
        {
            LLSD mdl = LLSD::emptyArray();
            mdl.append(mesh_face(rng, verts, true, true, 1, 1, (verts / 3) * 3));
            mdl.append(mesh_face(rng, verts / 2 + 3, true, true, 0, 0, 12));
            Rec r;
            r.mName = "mesh/sculpt/" + std::to_string(n++) + "/v" + std::to_string(verts) + "/f" + std::to_string(flag);
            unpack_case(r, mdl, true, flag);
            out.push_back(std::move(r));
        }
    }
    // malformed blobs, as in llvolume_test.cpp, and a face without geometry
    {
        struct Bad { size_t pos, norm, tc; std::vector<U16> idx; };
        const Bad bad[] = {
            { 1000 * 6, 6, 1000 * 4, { 0, 1, 2 } }, { 1000 * 6, 1000 * 6 - 1, 1000 * 4, { 0, 1, 2 } },
            { 1000 * 6, 1000 * 6, 4, { 0, 1, 2 } }, { 1001 * 6, 1001 * 6, 1001 * 4 - 1, { 0, 1, 2 } },
            { 1001 * 6, 1001 * 6, 1001 * 4, { 0, 1, 2 } }, { 65536 * 6, 0, 0, { 0, 1, 2 } }, { 65535 * 6, 0, 0, { 0, 1, 2 } },
            { 3 * 6, 3 * 6, 3 * 4, { 0, 1, 3 } }, { 3 * 6, 3 * 6, 3 * 4, { 0, 1, 65535 } }, { 3 * 6, 3 * 6, 3 * 4, { 2, 1, 0 } },
            { 3 * 6, 3 * 6, 3 * 4, { 0, 1 } }, { 3 * 6, 3 * 6, 3 * 4, {} }, { 0, 0, 0, { 0, 1, 2 } }, { 5, 0, 0, { 0, 1, 2 } },
        };
        for (const Bad& b : bad)
        {
            LLSD f = mesh_face(rng, 3, false, false, 0, 0, 3);
            f["Position"] = lcg_bytes(rng, b.pos);
            if (b.norm) { f["Normal"] = lcg_bytes(rng, b.norm); }
            if (b.tc) { f["TexCoord0"] = lcg_bytes(rng, b.tc); }
            LLSD::Binary idx;
            for (U16 v : b.idx)
            {
                idx.push_back(static_cast<U8>(v & 0xff));
                idx.push_back(static_cast<U8>(v >> 8));
            }
            f["TriangleList"] = idx;
            LLSD mdl = LLSD::emptyArray();
            mdl.append(f);
            Rec r;
            r.mName = "mesh/bad/" + std::to_string(n++);
            unpack_case(r, mdl, false);
            out.push_back(std::move(r));
        }
        // the truncated Weights blobs of the security fix
        const U8 truncated_influence[] = { 1, 0x00, 0x80, 0xff, 2, 0x00 };
        const U8 no_next_joint[] = { 1, 0x00, 0x80, 0xff, 2, 0x00, 0x80 };
        const U8 long_blob[] = { 1, 0x00, 0x80, 0xff, 2, 0x00, 0x80, 0xff, 3, 4, 5 };
        for (const auto& blob : { LLSD::Binary(truncated_influence, truncated_influence + sizeof(truncated_influence)),
                                  LLSD::Binary(no_next_joint, no_next_joint + sizeof(no_next_joint)),
                                  LLSD::Binary(long_blob, long_blob + sizeof(long_blob)), LLSD::Binary() })
        {
            LLSD f = mesh_face(rng, 2, true, true, 0, 0, 3);
            f["Weights"] = blob;
            LLSD mdl = LLSD::emptyArray();
            mdl.append(f);
            Rec r;
            r.mName = "mesh/weights/" + std::to_string(n++);
            weight_limit() = weights_reached(blob, 2) >= 2 ? -1 : 0;
            unpack_case(r, mdl, false);
            weight_limit() = -1;
            out.push_back(std::move(r));
        }
        {
            LLSD ng;
            ng["NoGeometry"] = true;
            LLSD mdl = LLSD::emptyArray();
            mdl.append(ng);
            mdl.append(mesh_face(rng, 6, true, true, 1, 0, 6));
            Rec r;
            r.mName = "mesh/nogeometry";
            unpack_case(r, mdl, false);
            out.push_back(std::move(r));
        }
        {
            LLSD mdl = LLSD::emptyArray();
            Rec r;
            r.mName = "mesh/nofaces";
            unpack_case(r, mdl, false);
            out.push_back(std::move(r));
        }
    }
}

// ---------------------------------------------------------------- everything

// blank_pairs, when given, receives (blank-line case, plain case) name pairs the tree must agree on.
inline void run_corpus(Recs& out, std::vector<std::pair<std::string, std::string>>* blank_pairs = nullptr)
{
    corpus_shapes(out);
    corpus_params(out);
    corpus_llsd(out);
    corpus_faces(out);
    corpus_import(out, blank_pairs);
    corpus_sculpts(out);
    corpus_meshes(out);
}

} // namespace llvolume_diff

#endif // LL_LLVOLUME_DIFF_CORPUS_H
