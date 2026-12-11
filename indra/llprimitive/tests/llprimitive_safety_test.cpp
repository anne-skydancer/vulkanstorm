/**
 * @file llprimitive_safety_test.cpp
 * @brief Tests for the bugs fixed in llprimitive cleanup, part 1 (see
 *        doc/clean/llprimitive-findings.md for the test numbers).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, version 3 of the License or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE and
 * NOTICE.md in the source tree.
 */

#include "linden_common.h"
#include "lltut.h"

// LLGLTFMaterial uses tinygltf, whose implementation the library leaves to its users
// (the same definitions as llgltfmaterial_test.cpp).
#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_USE_CPP14
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define TINYGLTF_NO_EXTERNAL_IMAGE 1
#include "tinygltf/tiny_gltf.h"

#include "llprimitive.h"
#include "llprimtexturelist.h"
#include "lltextureentry.h"
#include "lltextureanim.h"
#include "llmaterial.h"
#include "llmaterialid.h"
#include "llmaterialtable.h"
#include "llmediaentry.h"
#include "llgltfmaterial.h"
#include "llmodel.h"
#include "lldatapacker.h"
#include "llcontrol.h"

#include <algorithm>
#include <cstring>
#include <random>
#include <set>
#include <stdexcept>
#include <type_traits>

// llmodel.cpp needs this global; the tests below never use it.
LLControlGroup gSavedSettings("primitive_safety_test");

std::string stripSuffix(std::string)
{
    throw std::logic_error("The safety tests must not invoke model-name processing");
}

namespace tut
{
    struct primitive_safety_data
    {
        static LLMaterial makeMaterial()
        {
            LLMaterial mat;
            LLUUID normal;
            normal.generate();
            mat.setNormalID(normal);
            mat.setNormalOffset(0.25f, 0.5f);
            mat.setSpecularLightExponent(77);
            mat.setDiffuseAlphaMode(LLMaterial::DIFFUSE_ALPHA_MODE_MASK);
            return mat;
        }
    };

    typedef test_group<primitive_safety_data> primitive_safety_group;
    typedef primitive_safety_group::object primitive_safety_object;
    primitive_safety_group primitive_safety_tests("llprimitive_safety");

    // 1: shrinking a texture entry list to zero used to run the loop index below zero
    template<> template<>
    void primitive_safety_object::test<1>()
    {
        LLPrimTextureList list;
        list.setSize(3);
        ensure_equals("grown", list.size(), 3);
        list.setSize(1);
        ensure_equals("shrunk", list.size(), 1);
        list.setSize(0);
        ensure_equals("emptied", list.size(), 0);
        list.setSize(-4);
        ensure_equals("negative size means empty", list.size(), 0);
    }

    // 2: copying an entry onto itself used to delete it before the copy was made
    template<> template<>
    void primitive_safety_object::test<2>()
    {
        LLPrimTextureList list;
        list.setSize(2);
        LLUUID id;
        id.generate();
        list.getTexture(0)->setID(id);
        ensure_equals("self copy of an entry", list.copyTexture(0, *list.getTexture(0)), TEM_CHANGE_TEXTURE);
        ensure("entry kept", list.getTexture(0) != nullptr);
        ensure_equals("id kept", list.getTexture(0)->getID(), id);
    }

    // 3: copying a list onto itself used to delete the entries it was copying
    template<> template<>
    void primitive_safety_object::test<3>()
    {
        LLPrimTextureList list;
        list.setSize(3);
        LLUUID id;
        id.generate();
        list.getTexture(2)->setID(id);
        list.copy(list);
        ensure_equals("same size", list.size(), 3);
        ensure_equals("same id", list.getTexture(2)->getID(), id);
        list.take(list);
        ensure_equals("take from itself keeps the entries", list.size(), 3);
    }

    // 4: setTE copies the entry, also when the entry is the one being replaced (the bump map count it once kept is gone)
    template<> template<>
    void primitive_safety_object::test<4>()
    {
        LLPrimitive prim;
        prim.setNumTEs(2);
        LLTextureEntry bumpy;
        bumpy.setBumpmap(1);
        LLTextureEntry plain;
        for (int i = 0; i < 600; ++i)
        {
            prim.setTE(0, bumpy);
            prim.setTE(0, plain);
        }
        ensure_equals("plain entry after the last change", (S32)prim.getTE(0)->getBumpmap(), 0);
        prim.setTE(1, bumpy);
        ensure_equals("bump map set", (S32)prim.getTE(1)->getBumpmap(), 1);
        prim.setTE(1, *prim.getTE(1));
        ensure_equals("bump map kept when an entry is set from itself", (S32)prim.getTE(1)->getBumpmap(), 1);
        prim.setTE(1, plain);
        ensure_equals("bump map gone", (S32)prim.getTE(1)->getBumpmap(), 0);
    }

    // 5: packing more than 45 texture entries used to overflow the stack arrays
    template<> template<>
    void primitive_safety_object::test<5>()
    {
        LLPrimitive prim;
        prim.setNumTEs(100);
        prim.setTEColor(44, LLColor4(1.f, 0.f, 0.f, 1.f));    // the last entry that is sent
        prim.setTEColor(45, LLColor4(0.f, 1.f, 0.f, 1.f));    // the first that is not
        U8 buffer[8192];
        LLDataPackerBinaryBuffer dp(buffer, sizeof(buffer));
        ensure("packed", prim.packTEMessage(dp));
        LLDataPackerBinaryBuffer in(buffer, sizeof(buffer));
        LLPrimitive other;
        other.setNumTEs(100);
        // reads back (45 entries are sent)
        ensure("entries read", other.unpackTEMessage(in) > 0);
        ensure_equals("last sent entry arrived", other.getTE(44)->getColor(), LLColor4(1.f, 0.f, 0.f, 1.f));
        ensure_equals("first entry beyond the limit not sent", other.getTE(45)->getColor(), LLColor4::white);
    }

    // 6: the media version string parser used the wrong offset when the prefix was not first
    template<> template<>
    void primitive_safety_object::test<6>()
    {
        ensure_equals("prefix first", LLTextureEntry::getVersionFromMediaVersionString("x-mv:0000000012/abc"), U32(12));
        ensure_equals("prefix later", LLTextureEntry::getVersionFromMediaVersionString("zzx-mv:0000000012/abc"), U32(12));
        ensure_equals("no slash", LLTextureEntry::getVersionFromMediaVersionString("x-mv:0000000012"), U32(12));
        ensure_equals("no prefix", LLTextureEntry::getVersionFromMediaVersionString("12/abc"), U32(0));
        ensure_equals("empty", LLTextureEntry::getVersionFromMediaVersionString(""), U32(0));
    }

    // 7: a width of 65636 used to wrap to 100 before the bounds check
    template<> template<>
    void primitive_safety_object::test<7>()
    {
        LLMediaEntry entry;
        LLSD sd;
        sd[LLMediaEntry::WIDTH_PIXELS_KEY] = 65636;
        sd[LLMediaEntry::HEIGHT_PIXELS_KEY] = -3;
        entry.fromLLSD(sd);
        ensure("width refused", entry.getWidthPixels() != 100);
        ensure("negative height refused", entry.getHeightPixels() != 65533);
        LLSD good;
        good[LLMediaEntry::WIDTH_PIXELS_KEY] = 640;
        good[LLMediaEntry::HEIGHT_PIXELS_KEY] = 480;
        entry.fromLLSD(good);
        ensure_equals("good width", entry.getWidthPixels(), U16(640));
        ensure_equals("good height", entry.getHeightPixels(), U16(480));
    }

    // 8: runs of '*' in a whitelist pattern are one '*' and must not blow up the matcher
    template<> template<>
    void primitive_safety_object::test<8>()
    {
        std::vector<std::string> list = { "*****************.example.com" };
        ensure("matches", LLMediaEntry::checkUrlAgainstWhitelist("http://www.example.com/", list));
        ensure("does not match", !LLMediaEntry::checkUrlAgainstWhitelist("http://www.example.org/", list));
    }

    // 9: a short or empty binary material id used to be read past its end
    template<> template<>
    void primitive_safety_object::test<9>()
    {
        LLMaterialID from_empty{ LLSD::Binary() };
        ensure("empty is null", from_empty.isNull());
        LLMaterialID from_short{ LLSD::Binary(5, 0xAB) };
        ensure("short is null", from_short.isNull());
        LLSD::Binary good(16);
        for (size_t i = 0; i < good.size(); ++i)
        {
            good[i] = static_cast<U8>(i + 1);
        }
        LLMaterialID from_good{ good };
        ensure("good is not null", !from_good.isNull());
        ensure_equals("string", from_good.asString(), std::string("04030201-08070605-0c0b0a09-100f0e0d"));
        LLMaterialID other{ good };
        ensure("equal", from_good == other);
        ensure("ordering", from_empty < from_good);
    }

    // 10: a malformed material definition used to stop the viewer; now it is refused
    template<> template<>
    void primitive_safety_object::test<10>()
    {
        LLMaterial good = makeMaterial();
        LLMaterial round(good.asLLSD());
        ensure("round trip", round == good);

        LLSD missing = good.asLLSD();
        missing.erase("NormMap");
        LLMaterial from_missing(missing);
        ensure("missing field gives the default material", from_missing.isNull());

        LLSD bad_mode = good.asLLSD();
        bad_mode["DiffuseAlphaMode"] = 300;
        LLMaterial from_bad_mode(bad_mode);
        ensure("alpha mode out of range gives the default material", from_bad_mode.isNull());

        LLSD bad_exp = good.asLLSD();
        bad_exp["SpecExp"] = 256;
        LLMaterial from_bad_exp(bad_exp);
        ensure("byte out of range gives the default material", from_bad_exp.isNull());

        LLSD mistyped = good.asLLSD();
        mistyped["NormOffsetX"] = "text";
        LLMaterial from_mistyped(mistyped);
        ensure("wrong type gives the default material", from_mistyped.isNull());
    }

    // 11: the material hash covers the fields, including the start of the normal id
    template<> template<>
    void primitive_safety_object::test<11>()
    {
        LLMaterial a = makeMaterial();
        LLMaterial b = makeMaterial();
        b.setNormalID(a.getNormalID());
        ensure("equal materials hash equal", a.getHash() == b.getHash());

        LLUUID changed = a.getNormalID();
        changed.mData[0] ^= 0x5A;
        b.setNormalID(changed);
        ensure("first byte of the normal id counts", a.getHash() != b.getHash());

        b.setNormalID(a.getNormalID());
        b.setSpecularLightExponent(a.getSpecularLightExponent() + 1);
        ensure("last fields count", a.getHash() != b.getHash());
    }

    // 12: the material table owns raw arrays and must not be copied; a table without
    // sound matrices answers instead of dereferencing null
    template<> template<>
    void primitive_safety_object::test<12>()
    {
        static_assert(!std::is_copy_constructible<LLMaterialTable>::value, "copy would double delete");
        static_assert(!std::is_copy_assignable<LLMaterialTable>::value, "copy would double delete");
        LLMaterialTable empty_table;
        LLUUID id;
        id.generate();
        ensure("no matrix, no collision sound", !empty_table.isCollisionSound(id));
    }

    // 13: the override array from the region may hold more entries than texture slots
    template<> template<>
    void primitive_safety_object::test<13>()
    {
        LLGLTFMaterial mat;
        LLSD data;
        for (int i = 0; i < 12; ++i)
        {
            LLUUID id;
            id.generate();
            data["tex"][i] = id;
        }
        mat.applyOverrideLLSD(data);
        ensure_equals("first slot taken", mat.mTextureId[0], data["tex"][0].asUUID());
        ensure_equals("last slot taken", mat.mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_COUNT - 1],
                      data["tex"][LLGLTFMaterial::GLTF_TEXTURE_INFO_COUNT - 1].asUUID());
    }

    // 14: alpha mode out of range, and non finite factors, are not taken from an override
    template<> template<>
    void primitive_safety_object::test<14>()
    {
        LLGLTFMaterial mat;
        LLSD data;
        data["am"] = 77;
        data["mf"] = std::numeric_limits<double>::quiet_NaN();
        data["rf"] = std::numeric_limits<double>::infinity();
        data["ac"] = std::numeric_limits<double>::quiet_NaN();
        mat.applyOverrideLLSD(data);
        ensure_equals("alpha mode kept", (S32)mat.mAlphaMode, (S32)LLGLTFMaterial::ALPHA_MODE_OPAQUE);
        ensure("alpha mode override not set", !mat.mOverrideAlphaMode);
        data["am"] = (S32)LLGLTFMaterial::ALPHA_MODE_BLEND;
        mat.applyOverrideLLSD(data);
        ensure_equals("valid alpha mode taken", (S32)mat.mAlphaMode, (S32)LLGLTFMaterial::ALPHA_MODE_BLEND);
        ensure_equals("metallic kept", mat.mMetallicFactor, LLGLTFMaterial::getDefaultMetallicFactor());
        ensure_equals("roughness kept", mat.mRoughnessFactor, LLGLTFMaterial::getDefaultRoughnessFactor());
        ensure_equals("cutoff kept", mat.mAlphaCutoff, LLGLTFMaterial::getDefaultAlphaCutoff());
    }

    // 15: the texture animation from a data packer: size 0 and a short block
    template<> template<>
    void primitive_safety_object::test<15>()
    {
        U8 block[16] = {};
        block[0] = 1;   // mode ON, not smooth
        block[1] = 0;
        block[2] = 0;   // size X 0
        block[3] = 0;   // size Y 0
        U8 buffer[64];
        LLDataPackerBinaryBuffer out(buffer, sizeof(buffer));
        out.packBinaryData(block, sizeof(block), "TextureAnimation");

        LLTextureAnim anim;
        LLDataPackerBinaryBuffer in(buffer, sizeof(buffer));
        anim.unpackTAMessage(in);
        // the viewer treats size 0 as "no animation" (llviewertextureanim.cpp), so it must arrive unchanged
        ensure_equals("size X 0 kept", anim.mSizeX, U8(0));
        ensure_equals("size Y 0 kept", anim.mSizeY, U8(0));

        LLDataPackerBinaryBuffer out2(buffer, sizeof(buffer));
        out2.packBinaryData(block, 8, "TextureAnimation");
        LLTextureAnim anim2;
        anim2.mMode = 5;
        LLDataPackerBinaryBuffer in2(buffer, sizeof(buffer));
        anim2.unpackTAMessage(in2);
        ensure_equals("short block turns the animation off", anim2.mMode, U8(0));

        LLTextureAnim anim3;
        anim3.mMode = 5;
        LLDataPackerBinaryBuffer empty(buffer, 0);
        anim3.unpackTAMessage(empty);
        ensure_equals("empty buffer turns the animation off", anim3.mMode, U8(0));
    }

    // 16: truncated network parameters are refused and leave the object as it was
    template<> template<>
    void primitive_safety_object::test<16>()
    {
        U8 buffer[64];
        {
            LLDataPackerBinaryBuffer out(buffer, sizeof(buffer));
            out.packColor4U(LLColor4U(1, 2, 3, 4), "color");     // radius, cutoff, falloff missing
            LLDataPackerBinaryBuffer in(buffer, 4);
            LLLightParams light;
            const F32 radius = light.getRadius();
            ensure("light refused", !light.unpack(in));
            ensure_equals("light unchanged", light.getRadius(), radius);
            ensure_equals("light colour unchanged", light.getLinearColor(), LLLightParams().getLinearColor());
        }
        {
            LLDataPackerBinaryBuffer in(buffer, 2);
            LLFlexibleObjectData flex;
            const S32 flex_softness = flex.getSimulateLOD();
            ensure("flexible refused", !flex.unpack(in));
            ensure_equals("flexible unchanged", flex.getSimulateLOD(), flex_softness);
            LLSculptParams sculpt;
            LLDataPackerBinaryBuffer in2(buffer, 5);
            const U8 sculpt_type = sculpt.getSculptType();
            ensure("sculpt refused", !sculpt.unpack(in2));
            ensure_equals("sculpt unchanged", sculpt.getSculptType(), sculpt_type);
            LLLightImageParams image;
            LLDataPackerBinaryBuffer in3(buffer, 7);
            ensure("light image refused", !image.unpack(in3));
            LLReflectionProbeParams probe;
            LLDataPackerBinaryBuffer in4(buffer, 3);
            ensure("probe refused", !probe.unpack(in4));
            LLExtendedMeshParams mesh;
            LLDataPackerBinaryBuffer in5(buffer, 2);
            ensure("extended mesh refused", !mesh.unpack(in5));
        }
        {
            buffer[0] = 200;    // 200 entries announced, none present
            LLDataPackerBinaryBuffer in(buffer, 1);
            LLRenderMaterialParams params;
            ensure("render material refused", !params.unpack(in));
            ensure("render material still empty", params.isEmpty());
            LLRenderMaterialParams filled;
            filled.setMaterial(3, LLUUID::null);
            filled.setMaterial(5, LLUUID("11111111-1111-1111-1111-111111111111"));
            ensure("render material kept on refusal", !filled.unpack(in) && !filled.isEmpty());
        }
    }

    // 17: a sculpt type outside 0..255 used to wrap into a valid type
    template<> template<>
    void primitive_safety_object::test<17>()
    {
        LLUUID id;
        id.generate();
        LLSD sd;
        sd["texture"] = id;
        sd["type"] = 256 + LL_SCULPT_TYPE_SPHERE;
        LLSculptParams sculpt;
        ensure("type out of range refused", !sculpt.fromLLSD(sd));
        sd["type"] = LL_SCULPT_TYPE_SPHERE;
        ensure("good type taken", sculpt.fromLLSD(sd));
    }

    // 18: physics decomposition whose first hull has no points, and one with no points at all;
    // the empty hull is left out of what is written, so reading it back gives the same hulls
    template<> template<>
    void primitive_safety_object::test<18>()
    {
        LLModel::Decomposition decomp;
        decomp.mHull.resize(3);
        decomp.mHull[1].push_back(LLVector3(0.f, 0.f, 0.f));
        decomp.mHull[1].push_back(LLVector3(1.f, 0.f, 0.f));
        decomp.mHull[1].push_back(LLVector3(0.f, 1.f, 0.f));
        decomp.mHull[1].push_back(LLVector3(0.f, 0.f, 1.f));
        decomp.mHull[2].push_back(LLVector3(1.f, 1.f, 1.f));
        decomp.mHull[2].push_back(LLVector3(0.f, 1.f, 1.f));
        decomp.mHull[2].push_back(LLVector3(1.f, 0.f, 1.f));
        LLSD with_points = decomp.asLLSD();
        ensure("written despite the empty first hull", with_points.has("Min"));
        ensure_equals("empty hull not in the list", with_points["HullList"].asBinary().size(), size_t(2));
        ensure_equals("positions of the two hulls", with_points["Positions"].asBinary().size(), size_t(7 * 3 * 2));

        LLModel::Decomposition back;
        back.fromLLSD(with_points);
        ensure_equals("two hulls read back", back.mHull.size(), size_t(2));
        ensure_equals("first hull size", back.mHull[0].size(), size_t(4));
        ensure_equals("second hull size", back.mHull[1].size(), size_t(3));
        for (size_t h = 0; h < 2; ++h)
        {
            const std::vector<LLVector3>& src = decomp.mHull[h + 1];
            for (size_t v = 0; v < src.size(); ++v)
            {
                ensure("position kept", (back.mHull[h][v] - src[v]).length() < 0.001f);
            }
        }

        LLModel::Decomposition none;
        none.mHull.resize(1);
        ensure("nothing to write", none.asLLSD().isUndefined());
    }

    // 19: an empty face or a ninth face is refused instead of stopping the viewer; addFace reports it
    template<> template<>
    void primitive_safety_object::test<19>()
    {
        LLModel model(LLVolumeParams(), 0.f);
        model.ClearFacesAndMaterials();
        ensure("empty face refused", !model.addFace(LLVolumeFace()));
        ensure_equals("no face added", model.getNumVolumeFaces(), S32(0));

        LLVolumeFace face;
        face.resizeVertices(3);
        face.resizeIndices(3);
        for (S32 i = 0; i < MAX_MODEL_FACES; ++i)
        {
            ensure("valid face taken", model.addFace(face));
        }
        ensure("ninth face refused", !model.addFace(face));
        ensure_equals("faces kept", model.getNumVolumeFaces(), S32(MAX_MODEL_FACES));
    }

    // 20: a render material that tracks its texture entries (as LLFetchedGLTFMaterial does) holds exactly the live
    // entries whose render material it is: set, replaced, cleared through setGLTFMaterial(nullptr), and destroyed.
    struct tracking_material : public LLGLTFMaterial
    {
        std::set<LLTextureEntry*> entries;
        void addTextureEntry(LLTextureEntry* te) override { entries.insert(te); }
        void removeTextureEntry(LLTextureEntry* te) override { entries.erase(te); }
    };

    template<> template<>
    void primitive_safety_object::test<20>()
    {
        LLPointer<tracking_material> render_a = new tracking_material();
        LLPointer<tracking_material> render_b = new tracking_material();
        LLPointer<LLGLTFMaterial> base = new LLGLTFMaterial();

        LLTextureEntry* first = new LLTextureEntry();
        LLTextureEntry* second = new LLTextureEntry();
        first->setGLTFMaterial(base);
        second->setGLTFMaterial(base);

        first->setGLTFRenderMaterial(render_a);
        second->setGLTFRenderMaterial(render_a);
        ensure_equals("both entries tracked", render_a->entries.size(), size_t(2));

        first->setGLTFRenderMaterial(render_b);
        ensure_equals("moved off the old material", render_a->entries.size(), size_t(1));
        ensure_equals("added to the new one", render_b->entries.size(), size_t(1));

        // copying an entry leaves its render material, and so the sets, alone
        *first = *second;
        ensure_equals("assignment keeps the sets (a)", render_a->entries.size(), size_t(1));
        ensure_equals("assignment keeps the sets (b)", render_b->entries.size(), size_t(1));

        second->setGLTFMaterial(nullptr);
        ensure("clearing the base material clears the render material", render_a->entries.empty());

        delete first;
        ensure("a destroyed entry leaves the set", render_b->entries.empty());
        delete second;
    }

    // The DAE loader's model order: submodel ID first, then the label without regard to case.
    template<> template<>
    void primitive_safety_object::test<21>()
    {
        auto make = [](const char* label, int submodel)
        {
            LLPointer<LLModel> model = new LLModel(LLVolumeParams(), 0.f);
            model->mLabel = label;
            model->mSubmodelID = submodel;
            return model;
        };
        LLModelSort less;

        // The pair the old rule ordered both ways is now ordered one way only.
        LLPointer<LLModel> chair = make("Chair", 0);
        LLPointer<LLModel> benchb = make("Benchb", 1);
        ensure("submodel 0 before submodel 1", less(chair, benchb));
        ensure("asymmetric", !less(benchb, chair));
        ensure("irreflexive (a)", !less(chair, chair));
        ensure("irreflexive (b)", !less(benchb, benchb));

        // The old rule, as an oracle: it orders this pair both ways, which is the bug.
        auto old_rule = [](const LLPointer<LLModel>& a, const LLPointer<LLModel>& b)
        {
            return a->mSubmodelID < b->mSubmodelID || LLStringUtil::compareInsensitive(a->mLabel, b->mLabel) < 0;
        };
        ensure("old rule: Chair < Benchb", old_rule(chair, benchb));
        ensure("old rule: Benchb < Chair", old_rule(benchb, chair));

        // Labels that differ only in case, with the same submodel, are equivalent.
        LLPointer<LLModel> chair_lower = make("chair", 0);
        ensure("case-equal pair: not less", !less(chair, chair_lower));
        ensure("case-equal pair: not greater", !less(chair_lower, chair));

        // Several objects, some split into submodels (base, 'b', 'c'). The labels are all distinct
        // without regard to case, so the sorted order is unique.
        struct entry { const char* label; int submodel; };
        constexpr entry expected[] = {
            {"apple", 0}, {"Bench", 0}, {"chair", 0}, {"Table", 0},
            {"Benchb", 1}, {"chairb", 1}, {"Tableb", 1},
            {"Benchc", 2}, {"Tablec", 2},
        };
        constexpr size_t count = std::size(expected);
        model_list models;
        for (const auto& e : expected)
        {
            models.push_back(make(e.label, e.submodel));
        }

        // Every shuffled input order gives the same result.
        std::mt19937 rng(12345);
        for (int round = 0; round < 50; ++round)
        {
            model_list shuffled = models;
            std::shuffle(shuffled.begin(), shuffled.end(), rng);
            std::ranges::sort(shuffled, LLModelSort());
            for (size_t i = 0; i < count; ++i)
            {
                ensure_equals("sorted order", shuffled[i]->mLabel, std::string(expected[i].label));
            }
        }

        // The test set: the list above plus the pairs from the cases before it.
        model_list all = models;
        all.push_back(chair);
        all.push_back(chair_lower);
        all.push_back(benchb);

        // Every pair the old rule ordered consistently (not both ways) is ordered as before.
        for (const auto& a : all)
        {
            for (const auto& b : all)
            {
                if (!(old_rule(a, b) && old_rule(b, a)))
                {
                    ensure("consistent pair keeps the old order", less(a, b) == old_rule(a, b));
                }
            }
        }

        // Strict weak ordering: irreflexive, asymmetric, transitive, equivalence transitive.
        auto equivalent = [&less](const LLPointer<LLModel>& a, const LLPointer<LLModel>& b)
        {
            return !less(a, b) && !less(b, a);
        };
        for (const auto& a : all)
        {
            ensure("irreflexive", !less(a, a));
            for (const auto& b : all)
            {
                ensure("asymmetric", !(less(a, b) && less(b, a)));
                for (const auto& c : all)
                {
                    if (less(a, b) && less(b, c))
                    {
                        ensure("transitive", less(a, c));
                    }
                    if (equivalent(a, b) && equivalent(b, c))
                    {
                        ensure("equivalence transitive", equivalent(a, c));
                    }
                }
            }
        }
    }
}
