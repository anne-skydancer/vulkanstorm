// SPDX-License-Identifier: GPL-3.0-or-later
// Feed the offline vertex comparison from LLVolume, before LLFace touches the data.
#include "llviewerprecompiledheaders.h"
#include "llsdserialize.h"
#include "llvolume.h"
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
void emit(std::ostream& out, const std::string& kind, LLVolume& volume)
{
    const S32 count = volume.getNumVolumeFaces();
    if (!count) throw std::runtime_error(kind + " has no faces");
    for (S32 i = 0; i < count; ++i)
    {
        const auto name = kind + "/" + std::to_string(i);
        const auto& face = volume.getVolumeFace(i);
        if (!face.mTangents) volume.genTangents(i);
        if (!face.mPositions || !face.mNormals || !face.mTangents || !face.mTexCoords || !face.mIndices)
            throw std::runtime_error(name + " is incomplete");

        const U32 header[] = {U32(name.size()), U32(face.mNumVertices), U32(face.mNumIndices)};
        out.write(reinterpret_cast<const char*>(header), sizeof(header));
        out.write(name.data(), name.size());
        // The extra SIMD lanes of positions and normals aren't part of the asset.
        // Keep only xyz, all four tangent components (including sign), and UV.
        for (S32 j = 0; j < face.mNumVertices; ++j)
        {
            out.write(reinterpret_cast<const char*>(face.mPositions[j].getF32ptr()), 3 * sizeof(F32));
            out.write(reinterpret_cast<const char*>(face.mNormals[j].getF32ptr()), 3 * sizeof(F32));
            out.write(reinterpret_cast<const char*>(face.mTangents[j].getF32ptr()), 4 * sizeof(F32));
            out.write(reinterpret_cast<const char*>(face.mTexCoords[j].mV), 2 * sizeof(F32));
        }
        out.write(reinterpret_cast<const char*>(face.mIndices), face.mNumIndices * sizeof(U16));
    }
}

void prims(std::ostream& out)
{
    LLVolumeParams params;
    LLPointer<LLVolume> box = new LLVolume(params, 3.f);
    emit(out, "prim/box", *box);
    params.setType(LL_PCODE_PROFILE_CIRCLE, LL_PCODE_PATH_LINE);
    params.setHollow(.6f);
    params.setTwistEnd(.32f);
    LLPointer<LLVolume> tube = new LLVolume(params, 2.f);
    emit(out, "prim/twisted-tube", *tube);
}

void sculpts(std::ostream& out)
{
    // A non-planar saddle, including the viewer's reverse-and-reflect path.
    std::array<U8, 16 * 16 * 3> rgb{};
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
        {
            auto* p = &rgb[(16 * y + x) * 3];
            p[0] = U8(x * 17);
            p[1] = U8(y * 17);
            p[2] = U8(128 + (x - 8) * (y - 8));
        }
    for (bool mirror : {false, true})
    {
        LLVolumeParams params;
        params.setType(LL_PCODE_PROFILE_CIRCLE, LL_PCODE_PATH_CIRCLE);
        params.setSculptID(LLUUID("00000000-0000-0000-0000-000000000001"),
                           LL_SCULPT_TYPE_PLANE | (mirror ? LL_SCULPT_FLAG_MIRROR : 0));
        LLPointer<LLVolume> plane = new LLVolume(params, 2.f);
        plane->sculpt(16, 16, 3, rgb.data(), 0, false);
        if (!(plane->getSurfaceArea() > .5f && plane->getSurfaceArea() < 2.f))
            throw std::runtime_error("invalid sculpt surface");
        emit(out, mirror ? "sculpt/mirrored" : "sculpt/saddle", *plane);
    }
}

void append(LLSD::Binary& bytes, U16 word)
{
    bytes.push_back(U8(word));
    bytes.push_back(U8(word >> 8));
}

void meshes(std::ostream& out)
{
    // Decode actual quantised mesh faces. Polygon fans leave 0, 1, 2 or 3 lanes
    // unused in the old four-vertex alignment. The pentagon reverses U.
    constexpr U16 xy[][2] = {{0, 0}, {40000, 0}, {65535, 31000},
                             {52000, 65535}, {18000, 65535}, {0, 55000}};
    LLSD model = LLSD::emptyArray();
    for (U16 n : {3, 4, 5, 6})
    {
        LLSD::Binary pos, normal, uv, indices;
        for (U16 i = 0; i < n; ++i)
        {
            append(pos, xy[i][0]);
            append(pos, xy[i][1]);
            append(pos, 32768);
            append(normal, 32768);
            append(normal, 32768);
            append(normal, 65535);
            append(uv, n == 5 ? 65535 - xy[i][0] : xy[i][0]);
            append(uv, xy[i][1]);
            if (i >= 2)
            {
                append(indices, 0);
                append(indices, i - 1);
                append(indices, i);
            }
        }
        LLSD face;
        face["PositionDomain"]["Min"] = LLVector3(-.5f, -.5f, -.5f).getValue();
        face["PositionDomain"]["Max"] = LLVector3(.5f, .5f, .5f).getValue();
        face["TexCoord0Domain"]["Min"] = LLVector2(-1.f, -.25f).getValue();
        face["TexCoord0Domain"]["Max"] = LLVector2(2.f, 1.5f).getValue();
        face["Position"] = pos;
        face["Normal"] = normal;
        face["TexCoord0"] = uv;
        face["TriangleList"] = indices;
        model.append(face);
    }
    auto encoded = zip_llsd(model);
    LLVolumeParams params;
    params.setSculptID(LLUUID("00000000-0000-0000-0000-000000000002"), LL_SCULPT_TYPE_MESH);
    LLPointer<LLVolume> mesh = new LLVolume(params, 2.f);
    if (!mesh->unpackVolumeFaces(reinterpret_cast<U8*>(encoded.data()), S32(encoded.size())))
        throw std::runtime_error("mesh decode failed");
    emit(out, "mesh/fan", *mesh);
}
}

int main()
{
    try
    {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open("fixtures.bin", std::ios::binary);
        prims(out);
        sculpts(out);
        meshes(out);
        out.close();
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
