// SPDX-License-Identifier: GPL-3.0-or-later
// Sample complete render faces from the private November cache snapshot.
// The only asset key exported is the ordinal in this fixed corpus.
#include "llviewerprecompiledheaders.h"
#include "llsdserialize.h"
#include "llvolume.h"
#include "llvolumemgr.h"
#include <boost/iostreams/device/array.hpp>
#include <boost/iostreams/stream.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

namespace
{
namespace fs = std::filesystem;
constexpr U32 sampleSize = 2000, seed = 20261120;

struct Entry
{
    U32 asset, lod, face, offset, bytes;
    bool weighted;
};

struct Census
{
    U32 blocks[5]{}, slots{}, physics{}, empty{}, weighted{}, sparse{};
    std::vector<Entry> population;
};

void check(bool valid, const char* message, U32 asset = 0)
{
    if (!valid)
        throw std::runtime_error(std::string(message) + " at local ordinal " + std::to_string(asset));
}

void inventory(Census& c, const fs::path& path, U32 asset)
{
    // The local disk cache wraps a binary LLSD header in three 32-bit words.
    // Only the four visible LODs and physics_mesh belong to the November count.
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    check(in && in.tellg() > 12 && in.tellg() <= INT_MAX, "invalid asset size", asset);
    std::vector<U8> raw(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    check(bool(in.read(reinterpret_cast<char*>(raw.data()), raw.size())), "asset read", asset);
    U32 cache[3];
    std::memcpy(cache, raw.data(), sizeof cache);
    check(cache[0] == 1, "unsupported cache version", asset);
    llssize remaining = raw.size() - sizeof cache;
    auto* p = strip_deprecated_header(reinterpret_cast<char*>(raw.data()+sizeof cache), remaining);
    boost::iostreams::stream<boost::iostreams::array_source> stream(p, remaining);
    LLSD header;
    check(LLSDSerialize::fromBinary(header, stream, remaining, LLSD_UNTRUSTED_MAX_DEPTH) !=
          LLSDParser::PARSE_FAILURE && header.isMap() && stream.tellg() > 0, "invalid LLSD header", asset);
    const size_t start = raw.size() - remaining + static_cast<size_t>(stream.tellg());
    const char* keys[] = {"lowest_lod","low_lod","medium_lod","high_lod","physics_mesh"};
    for (U32 lod = 0; lod < 5; ++lod)
    {
        const U32 flag = 1u << (lod == 4 ? 7 : lod);
        if (!(cache[2] & flag) || !header.has(keys[lod])) continue;
        const auto& desc = header[keys[lod]];
        const S32 offset = desc["offset"].asInteger();
        const S32 size = desc["size"].asInteger();
        if (offset < 0 || size <= 0) continue;
        const size_t pos = start + offset;
        if (pos + size > raw.size() ||
            std::all_of(raw.begin()+pos,raw.begin()+pos+std::min(size,1024),[](U8 b){ return !b; }))
        {
            ++c.sparse;
            continue;
        }
        LLSD model;
        check(LLUZipHelper::unzip_llsd(model,raw.data()+pos,size,UNZIP_ASSET_MAX_OUT) ==
              LLUZipHelper::ZR_OK && model.isArray() && model.size(), "invalid mesh block", asset);
        ++c.blocks[lod];
        for (U32 face = 0; face < model.size(); ++face)
        {
            ++c.slots;
            if (lod == 4) { ++c.physics; continue; }
            const auto& item = model[face];
            if (item.has("NoGeometry")) { ++c.empty; continue; }
            check(item.has("Position") && item.has("TriangleList"), "missing face geometry", asset);
            const bool weighted = item.has("Weights");
            c.weighted += weighted;
            c.population.push_back({asset,lod,face,U32(pos),U32(size),weighted});
        }
    }
}

void sample(std::vector<Entry>& faces)
{
    // Partial Fisher-Yates. Rejection removes modulo bias. The engine is
    // specified by C++, whereas uniform_int_distribution varies by library.
    check(faces.size() >= sampleSize, "insufficient faces");
    std::mt19937_64 random(seed);
    for (size_t i = 0; i < sampleSize; ++i)
    {
        const uint64_t n = faces.size() - i;
        const uint64_t skip = (uint64_t(0) - n) % n;
        uint64_t r;
        do { r = random(); } while (r < skip);
        std::swap(faces[i],faces[i + r % n]);
    }
    faces.resize(sampleSize);
}

void emit(std::ofstream& out, const fs::path& path, const Entry& e)
{
    std::ifstream in(path, std::ios::binary);
    in.seekg(e.offset);
    std::vector<U8> block(e.bytes);
    check(bool(in.read(reinterpret_cast<char*>(block.data()), e.bytes)), "LOD read", e.asset);
    LLVolumeParams params;
    params.setType(LL_PCODE_PROFILE_SQUARE, LL_PCODE_PATH_LINE);
    params.setSculptID(LLUUID("00000000-0000-0000-0000-000000000003"), LL_SCULPT_TYPE_MESH);
    LLPointer<LLVolume> volume = new LLVolume(params,LLVolumeLODGroup::getVolumeScaleFromDetail(e.lod));
    check(volume->unpackVolumeFaces(block.data(),S32(e.bytes)) &&
          e.face < U32(volume->getNumVolumeFaces()), "native LOD decode", e.asset);
    const auto& f = volume->getVolumeFace(e.face);
    if (!f.mTangents) volume->genTangents(e.face);
    check(f.mPositions && f.mNormals && f.mTangents && f.mTexCoords && f.mIndices &&
          f.mNumVertices > 0 && f.mNumVertices <= 65535 && f.mNumIndices > 0 &&
          f.mNumIndices % 3 == 0 && bool(f.mWeights) == e.weighted, "invalid decoded face", e.asset);
    const U32 header[] = {e.asset,e.lod,e.face,U32(e.weighted),U32(f.mNumVertices),U32(f.mNumIndices)};
    out.write(reinterpret_cast<const char*>(header), sizeof header);
    // Positions/normals omit the scratch SIMD lane. Tangents and packed
    // influences preserve all four lanes from LLVolume's optimized ordering.
    for (S32 i=0; i<f.mNumVertices; ++i)
    {
        out.write(reinterpret_cast<const char*>(f.mPositions[i].getF32ptr()),3*sizeof(F32));
        out.write(reinterpret_cast<const char*>(f.mNormals[i].getF32ptr()),3*sizeof(F32));
        out.write(reinterpret_cast<const char*>(f.mTangents[i].getF32ptr()),4*sizeof(F32));
        out.write(reinterpret_cast<const char*>(f.mTexCoords[i].mV),2*sizeof(F32));
        if (f.mWeights)
            out.write(reinterpret_cast<const char*>(f.mWeights[i].getF32ptr()),4*sizeof(F32));
    }
    out.write(reinterpret_cast<const char*>(f.mIndices),f.mNumIndices*sizeof(U16));
}
}

int main(int argc, char** argv)
try
{
    check(argc == 2, "expected private corpus path");
    std::vector<fs::path> paths;
    for (const auto& file : fs::directory_iterator(argv[1]))
        if (file.is_regular_file() && file.path().extension() == ".asset") paths.push_back(file.path());
    std::sort(paths.begin(),paths.end());
    check(paths.size() == 10500,"unexpected November asset count");
    Census c;
    for (size_t i=0; i<paths.size(); ++i) inventory(c,paths[i],U32(i+1));
    const U32 total = c.blocks[0]+c.blocks[1]+c.blocks[2]+c.blocks[3]+c.blocks[4];
    std::cout << "November: " << total << " blocks, " << c.slots << " slots, "
              << c.population.size() << " render faces, " << c.weighted << " weighted" << std::endl;
    check(total == 36694 && c.slots == 125024,"November corpus size mismatch");
    const U32 header[] = {seed,sampleSize,U32(paths.size()),c.slots,c.physics,c.empty,c.weighted,c.sparse};
    sample(c.population);
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open("sample.tmp",std::ios::binary);
    out.write(reinterpret_cast<const char*>(header),sizeof header);
    out.write(reinterpret_cast<const char*>(c.blocks),sizeof c.blocks);
    for (const auto& entry : c.population) emit(out,paths[entry.asset-1],entry);
    out.close();
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << "November sample failed: " << e.what() << '\n';
    return 1;
}
