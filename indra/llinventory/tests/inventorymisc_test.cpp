/**
 * @file inventory.cpp
 * @author Phoenix
 * @date 2005-11-15
 * @brief Functions for inventory test framework
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "linden_common.h"
#include "llsd.h"
#include "llsdserialize.h"
#include "llsdutil.h"

#include "../llcategory.h"
#include "../llinventory.h"
#include "../lllandmark.h"
#include "../lllegacyparse.h"
#include "../llparcel.h"
#include "../llnotecard.h"
#include "../llsettingsbase.h"
#include "../llsettingsdaycycle.h"
#include "../llsettingssky.h"
#include "../llsettingswater.h"
#include "../test/lltut.h"

#include <functional>
#include <limits>
#include <memory>
#include <string_view>


#if LL_WINDOWS
// disable unreachable code warnings
#pragma warning(disable: 4702)
#endif

void set_random_inventory_metadata(LLInventoryObject* obj)
{
    S32 extra = rand() % 4;
    switch (extra)
    {
    case 0:
    {
        LLUUID thumbnail_id;
        thumbnail_id.generate();
        obj->setThumbnailUUID(thumbnail_id);
        break;
    }
    case 1:
        obj->setFavorite(true);
        break;
    case 2:
    {
        LLUUID thumbnail_id;
        thumbnail_id.generate();
        obj->setThumbnailUUID(thumbnail_id);
        obj->setFavorite(true);
        break;
    }
    default:
        break;
    }
}

LLPointer<LLInventoryItem> create_random_inventory_item()
{
    LLUUID item_id;
    item_id.generate();
    LLUUID parent_id;
    parent_id.generate();
    LLPermissions perm;
    LLUUID creator_id;
    creator_id.generate();
    LLUUID owner_id;
    owner_id.generate();
    LLUUID last_owner_id;
    last_owner_id.generate();
    LLUUID group_id;
    group_id.generate();
    perm.init(creator_id, owner_id, last_owner_id, group_id);
    perm.initMasks(PERM_ALL, PERM_ALL, PERM_COPY, PERM_COPY, PERM_MODIFY | PERM_COPY);
    LLUUID asset_id;
    asset_id.generate();
    S32 price = rand();
    LLSaleInfo sale_info(LLSaleInfo::FS_COPY, price);
    U32 flags = rand();
    S32 creation = (S32)time(NULL);

    LLPointer<LLInventoryItem> item = new LLInventoryItem(
        item_id,
        parent_id,
        perm,
        asset_id,
        LLAssetType::AT_OBJECT,
        LLInventoryType::IT_ATTACHMENT,
        std::string("Sample Object"),
        std::string("Used for Testing"),
        sale_info,
        flags,
        creation);
    set_random_inventory_metadata(item);
    return item;
}

// Fill the stack below the caller with a pattern, so that a reader which
// reads an uninitialised local sees the pattern rather than a lucky zero.
// Called through a volatile pointer so that it is never inlined.
void fill_stack(U8 pattern)
{
    volatile U8 area[64 * 1024];
    for (size_t i = 0; i < sizeof(area); ++i)
    {
        area[i] = pattern;
    }
}
void (*volatile poison_stack)(U8) = fill_stack;

LLPointer<LLInventoryCategory> create_random_inventory_cat()
{
    LLUUID item_id;
    item_id.generate();
    LLUUID parent_id;
    parent_id.generate();

    LLPointer<LLInventoryCategory> cat = new LLInventoryCategory(
        item_id,
        parent_id,
        LLFolderType::FT_NONE,
        std::string("Sample category"));
    set_random_inventory_metadata(cat);
    return cat;
}

namespace tut
{
    struct inventory_data
    {
    };
    typedef test_group<inventory_data, 100> inventory_test;
    typedef inventory_test::object inventory_object;
    tut::inventory_test inv("LLInventory");

//***class LLInventoryType***//


    template<> template<>
    void inventory_object::test<1>()
    {
        LLInventoryType::EType retType =  LLInventoryType::lookup(std::string("sound"));
        ensure("1.LLInventoryType::lookup(char*) failed", retType == LLInventoryType::IT_SOUND);

        retType = LLInventoryType::lookup(std::string("snapshot"));
        ensure("2.LLInventoryType::lookup(char*) failed", retType == LLInventoryType::IT_SNAPSHOT);
    }

    template<> template<>
    void inventory_object::test<2>()
    {
        static std::string retType =  LLInventoryType::lookup(LLInventoryType::IT_CALLINGCARD);
        ensure("1.LLInventoryType::lookup(EType) failed", (retType == "callcard"));

        retType = LLInventoryType::lookup(LLInventoryType::IT_LANDMARK);
        ensure("2.LLInventoryType::lookup(EType) failed", (retType == "landmark"));

    }

    template<> template<>
    void inventory_object::test<3>()
    {
        static std::string retType =  LLInventoryType::lookupHumanReadable(LLInventoryType::IT_CALLINGCARD);
        ensure("1.LLInventoryType::lookupHumanReadable(EType) failed", (retType == "calling card"));

        retType =  LLInventoryType::lookupHumanReadable(LLInventoryType::IT_LANDMARK);
        ensure("2.LLInventoryType::lookupHumanReadable(EType) failed", (retType == "landmark"));
    }

    template<> template<>
    void inventory_object::test<4>()
    {
        static LLInventoryType::EType retType =  LLInventoryType::defaultForAssetType(LLAssetType::AT_TEXTURE);
        ensure("1.LLInventoryType::defaultForAssetType(LLAssetType EType) failed", retType == LLInventoryType::IT_TEXTURE);

        retType =  LLInventoryType::defaultForAssetType(LLAssetType::AT_LANDMARK);
        ensure("2.LLInventoryType::defaultForAssetType(LLAssetType EType) failed", retType == LLInventoryType::IT_LANDMARK);
    }

//*****class LLInventoryItem*****//

    template<> template<>
    void inventory_object::test<5>()
    {
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        LLSD sd = ll_create_sd_from_inventory_item(src);
        //LL_INFOS() << "sd: " << *sd << LL_ENDL;
        LLPointer<LLInventoryItem> dst = new LLInventoryItem;
        bool successful_parse = dst->fromLLSD(sd);
        ensure_equals("0.LLInventoryItem::fromLLSD()", successful_parse, true);
        ensure_equals("1.item id::getUUID() failed", dst->getUUID(), src->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", dst->getParentUUID(), src->getParentUUID());
        ensure_equals("3.name::getName() failed", dst->getName(), src->getName());
        ensure_equals("4.type::getType() failed", dst->getType(), src->getType());

        ensure_equals("5.permissions::getPermissions() failed", dst->getPermissions(), src->getPermissions());
        ensure_equals("6.description::getDescription() failed", dst->getDescription(), src->getDescription());
        ensure_equals("7.sale type::getSaleType() failed", dst->getSaleInfo().getSaleType(), src->getSaleInfo().getSaleType());
        ensure_equals("8.sale price::getSalePrice() failed", dst->getSaleInfo().getSalePrice(), src->getSaleInfo().getSalePrice());
        ensure_equals("9.asset id::getAssetUUID() failed", dst->getAssetUUID(), src->getAssetUUID());
        ensure_equals("10.inventory type::getInventoryType() failed", dst->getInventoryType(), src->getInventoryType());
        ensure_equals("11.flags::getFlags() failed", dst->getFlags(), src->getFlags());
        ensure_equals("12.creation::getCreationDate() failed", dst->getCreationDate(), src->getCreationDate());

        LLUUID new_item_id, new_parent_id;
        new_item_id.generate();
        src->setUUID(new_item_id);

        new_parent_id.generate();
        src->setParent(new_parent_id);

        std::string new_name = "LindenLab";
        src->rename(new_name);

        src->setType(LLAssetType::AT_SOUND);

        LLUUID new_asset_id;
        new_asset_id.generate();

        src->setAssetUUID(new_asset_id);
        std::string new_desc = "SecondLife Testing";
        src->setDescription(new_desc);

        S32 new_price = rand();
        LLSaleInfo new_sale_info(LLSaleInfo::FS_COPY, new_price);
        src->setSaleInfo(new_sale_info);

        U32 new_flags = rand();
        S32 new_creation = (S32)time(NULL);

        LLPermissions new_perm;

        LLUUID new_creator_id;
        new_creator_id.generate();

        LLUUID new_owner_id;
        new_owner_id.generate();

        LLUUID last_owner_id;
        last_owner_id.generate();

        LLUUID new_group_id;
        new_group_id.generate();
        new_perm.init(new_creator_id, new_owner_id, last_owner_id, new_group_id);
        new_perm.initMasks(PERM_ALL, PERM_ALL, PERM_COPY, PERM_COPY, PERM_MODIFY | PERM_COPY);
        src->setPermissions(new_perm);

        src->setInventoryType(LLInventoryType::IT_SOUND);
        src->setFlags(new_flags);
        src->setCreationDate(new_creation);

        sd = ll_create_sd_from_inventory_item(src);
        //LL_INFOS() << "sd: " << *sd << LL_ENDL;
        successful_parse = dst->fromLLSD(sd);
        ensure_equals("13.item id::getUUID() failed", dst->getUUID(), src->getUUID());
        ensure_equals("14.parent::getParentUUID() failed", dst->getParentUUID(), src->getParentUUID());
        ensure_equals("15.name::getName() failed", dst->getName(), src->getName());
        ensure_equals("16.type::getType() failed", dst->getType(), src->getType());

        ensure_equals("17.permissions::getPermissions() failed", dst->getPermissions(), src->getPermissions());
        ensure_equals("18.description::getDescription() failed", dst->getDescription(), src->getDescription());
        ensure_equals("19.sale type::getSaleType() failed type", dst->getSaleInfo().getSaleType(), src->getSaleInfo().getSaleType());
        ensure_equals("20.sale price::getSalePrice() failed price", dst->getSaleInfo().getSalePrice(), src->getSaleInfo().getSalePrice());
        ensure_equals("21.asset id::getAssetUUID() failed id", dst->getAssetUUID(), src->getAssetUUID());
        ensure_equals("22.inventory type::getInventoryType() failed type", dst->getInventoryType(), src->getInventoryType());
        ensure_equals("23.flags::getFlags() failed", dst->getFlags(), src->getFlags());
        ensure_equals("24.creation::getCreationDate() failed", dst->getCreationDate(), src->getCreationDate());

    }

    template<> template<>
    void inventory_object::test<6>()
    {
        LLPointer<LLInventoryItem> src = create_random_inventory_item();

        LLUUID new_item_id, new_parent_id;
        new_item_id.generate();
        src->setUUID(new_item_id);

        new_parent_id.generate();
        src->setParent(new_parent_id);

        std::string new_name = "LindenLab";
        src->rename(new_name);

        src->setType(LLAssetType::AT_SOUND);

        LLUUID new_asset_id;
        new_asset_id.generate();

        src->setAssetUUID(new_asset_id);
        std::string new_desc = "SecondLife Testing";
        src->setDescription(new_desc);

        S32 new_price = rand();
        LLSaleInfo new_sale_info(LLSaleInfo::FS_COPY, new_price);
        src->setSaleInfo(new_sale_info);

        U32 new_flags = rand();
        S32 new_creation = (S32)time(NULL);

        LLPermissions new_perm;

        LLUUID new_creator_id;
        new_creator_id.generate();

        LLUUID new_owner_id;
        new_owner_id.generate();

        LLUUID last_owner_id;
        last_owner_id.generate();

        LLUUID new_group_id;
        new_group_id.generate();
        new_perm.init(new_creator_id, new_owner_id, last_owner_id, new_group_id);
        new_perm.initMasks(PERM_ALL, PERM_ALL, PERM_COPY, PERM_COPY, PERM_MODIFY | PERM_COPY);
        src->setPermissions(new_perm);

        src->setInventoryType(LLInventoryType::IT_SOUND);
        src->setFlags(new_flags);
        src->setCreationDate(new_creation);

        // test a save/load cycle to LLSD and back again
        // Note: ll_create_sd_from_inventory_item does not support metadata
        LLSD sd = ll_create_sd_from_inventory_item(src);
        LLPointer<LLInventoryItem> dst = new LLInventoryItem;
        bool successful_parse = dst->fromLLSD(sd);
        ensure_equals("0.LLInventoryItem::fromLLSD()", successful_parse, true);

        LLPointer<LLInventoryItem> src1 = create_random_inventory_item();
        src1->copyItem(src);

        ensure_equals("1.item id::getUUID() failed", dst->getUUID(), src1->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", dst->getParentUUID(), src1->getParentUUID());
        ensure_equals("3.name::getName() failed", dst->getName(), src1->getName());
        ensure_equals("4.type::getType() failed", dst->getType(), src1->getType());

        ensure_equals("5.permissions::getPermissions() failed", dst->getPermissions(), src1->getPermissions());
        ensure_equals("6.description::getDescription() failed", dst->getDescription(), src1->getDescription());
        ensure_equals("7.sale type::getSaleType() failed type", dst->getSaleInfo().getSaleType(), src1->getSaleInfo().getSaleType());
        ensure_equals("8.sale price::getSalePrice() failed price", dst->getSaleInfo().getSalePrice(), src1->getSaleInfo().getSalePrice());
        ensure_equals("9.asset id::getAssetUUID() failed id", dst->getAssetUUID(), src1->getAssetUUID());
        ensure_equals("10.inventory type::getInventoryType() failed type", dst->getInventoryType(), src1->getInventoryType());
        ensure_equals("11.flags::getFlags() failed", dst->getFlags(), src1->getFlags());
        ensure_equals("12.creation::getCreationDate() failed", dst->getCreationDate(), src1->getCreationDate());

        // quick test to make sure generateUUID() really works
        src1->generateUUID();
        ensure_not_equals("13.item id::generateUUID() failed", src->getUUID(), src1->getUUID());
    }

    template<> template<>
    void inventory_object::test<7>()
    {
        std::string filename("linden_file.dat");
        llofstream fileXML(filename.c_str());
        if (!fileXML.is_open())
        {
            LL_ERRS() << "file could not be opened\n" << LL_ENDL;
            return;
        }

        LLPointer<LLInventoryItem> src1 = create_random_inventory_item();
        LLSD sd;
        src1->asLLSD(sd);
        fileXML << LLSDOStreamer<LLSDNotationFormatter>(sd) << std::endl;
        fileXML.close();


        LLPointer<LLInventoryItem> src2 = new LLInventoryItem();
        llifstream file(filename.c_str());
        if (!file.is_open())
        {
            LL_ERRS() << "file could not be opened\n" << LL_ENDL;
            return;
        }
        std::string line;
        LLPointer<LLSDParser> parser = new LLSDNotationParser();
        std::getline(file, line);
        LLSD s_item;
        std::istringstream iss(line);
        if (parser->parse(iss, s_item, line.length()) == LLSDParser::PARSE_FAILURE)
        {
            LL_ERRS()<< "Parsing cache failed" << LL_ENDL;
            return;
        }
        src2->fromLLSD(s_item);

        file.close();

        ensure_equals("1.item id::getUUID() failed", src1->getUUID(), src2->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", src1->getParentUUID(), src2->getParentUUID());
        ensure_equals("3.permissions::getPermissions() failed", src1->getPermissions(), src2->getPermissions());
        ensure_equals("4.sale price::getSalePrice() failed price", src1->getSaleInfo().getSalePrice(), src2->getSaleInfo().getSalePrice());
        ensure_equals("5.asset id::getAssetUUID() failed id", src1->getAssetUUID(), src2->getAssetUUID());
        ensure_equals("6.type::getType() failed", src1->getType(), src2->getType());
        ensure_equals("7.inventory type::getInventoryType() failed type", src1->getInventoryType(), src2->getInventoryType());
        ensure_equals("8.name::getName() failed", src1->getName(), src2->getName());
        ensure_equals("9.description::getDescription() failed", src1->getDescription(), src2->getDescription());
        ensure_equals("10.creation::getCreationDate() failed", src1->getCreationDate(), src2->getCreationDate());
        ensure_equals("13.thumbnails::getThumbnailUUID() failed", src1->getThumbnailUUID(), src2->getThumbnailUUID());
        ensure_equals("14.favorites::getIsFavorite() failed", src1->getIsFavorite(), src2->getIsFavorite());
    }

    template<> template<>
    void inventory_object::test<8>()
    {
        LLPointer<LLInventoryItem> src1 = create_random_inventory_item();

        std::ostringstream ostream;
        src1->exportLegacyStream(ostream, true);

        std::istringstream istream(ostream.str());
        LLPointer<LLInventoryItem> src2 = new LLInventoryItem();
        src2->importLegacyStream(istream);

        ensure_equals("1.item id::getUUID() failed", src1->getUUID(), src2->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", src1->getParentUUID(), src2->getParentUUID());
        ensure_equals("3.permissions::getPermissions() failed", src1->getPermissions(), src2->getPermissions());
        ensure_equals("4.sale price::getSalePrice() failed price", src1->getSaleInfo().getSalePrice(), src2->getSaleInfo().getSalePrice());
        ensure_equals("5.asset id::getAssetUUID() failed id", src1->getAssetUUID(), src2->getAssetUUID());
        ensure_equals("6.type::getType() failed", src1->getType(), src2->getType());
        ensure_equals("7.inventory type::getInventoryType() failed type", src1->getInventoryType(), src2->getInventoryType());
        ensure_equals("8.name::getName() failed", src1->getName(), src2->getName());
        ensure_equals("9.description::getDescription() failed", src1->getDescription(), src2->getDescription());
        ensure_equals("10.creation::getCreationDate() failed", src1->getCreationDate(), src2->getCreationDate());
        ensure_equals("11.thumbnails::getThumbnailUUID() failed", src1->getThumbnailUUID(), src2->getThumbnailUUID());
        ensure_equals("12.favorites::getIsFavorite() failed", false, src2->getIsFavorite()); // not supposed to carry over
    }

    template<> template<>
    void inventory_object::test<9>()
    {
        // Deleted LLInventoryItem::exportFileXML() and LLInventoryItem::importXML()
        // because I can't find any non-test code references to it. 2009-05-04 JC
    }

    template<> template<>
    void inventory_object::test<11>()
    {
        LLPointer<LLInventoryItem> src1 = create_random_inventory_item();
        LLSD retSd = src1->asLLSD();
        LLPointer<LLInventoryItem> src2 = new LLInventoryItem();
        src2->fromLLSD(retSd);

        ensure_equals("1.item id::getUUID() failed", src1->getUUID(), src2->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", src1->getParentUUID(), src2->getParentUUID());
        ensure_equals("3.permissions::getPermissions() failed", src1->getPermissions(), src2->getPermissions());
        ensure_equals("4.asset id::getAssetUUID() failed id", src1->getAssetUUID(), src2->getAssetUUID());
        ensure_equals("5.type::getType() failed", src1->getType(), src2->getType());
        ensure_equals("6.inventory type::getInventoryType() failed type", src1->getInventoryType(), src2->getInventoryType());
        ensure_equals("7.flags::getFlags() failed", src1->getFlags(), src2->getFlags());
        ensure_equals("8.sale type::getSaleType() failed type", src1->getSaleInfo().getSaleType(), src2->getSaleInfo().getSaleType());
        ensure_equals("9.sale price::getSalePrice() failed price", src1->getSaleInfo().getSalePrice(), src2->getSaleInfo().getSalePrice());
        ensure_equals("10.name::getName() failed", src1->getName(), src2->getName());
        ensure_equals("11.description::getDescription() failed", src1->getDescription(), src2->getDescription());
        ensure_equals("12.creation::getCreationDate() failed", src1->getCreationDate(), src2->getCreationDate());
        ensure_equals("13.thumbnails::getThumbnailUUID() failed", src1->getThumbnailUUID(), src2->getThumbnailUUID());
        ensure_equals("14.favorites::getIsFavorite() failed", src1->getIsFavorite(), src2->getIsFavorite());
    }

//******class LLInventoryCategory*******//

    template<> template<>
    void inventory_object::test<12>()
    {
        LLPointer<LLInventoryCategory> src = create_random_inventory_cat();
        LLSD sd = ll_create_sd_from_inventory_category(src);
        LLPointer<LLInventoryCategory> dst = ll_create_category_from_sd(sd);

        ensure_equals("1.item id::getUUID() failed", dst->getUUID(), src->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", dst->getParentUUID(), src->getParentUUID());
        ensure_equals("3.name::getName() failed", dst->getName(), src->getName());
        ensure_equals("4.type::getType() failed", dst->getType(), src->getType());
        ensure_equals("5.preferred type::getPreferredType() failed", dst->getPreferredType(), src->getPreferredType());

        src->setPreferredType( LLFolderType::FT_TEXTURE);
        sd = ll_create_sd_from_inventory_category(src);
        dst = ll_create_category_from_sd(sd);
        ensure_equals("6.preferred type::getPreferredType() failed", dst->getPreferredType(), src->getPreferredType());


    }

    template<> template<>
    void inventory_object::test<13>()
    {
        std::string filename("linden_file.dat");
        llofstream fileXML(filename.c_str());
        if (!fileXML.is_open())
        {
            LL_ERRS() << "file could not be opened\n" << LL_ENDL;
            return;
        }

        LLPointer<LLInventoryCategory> src1 = create_random_inventory_cat();
        LLSD sd;
        src1->exportLLSD(sd);
        fileXML << LLSDOStreamer<LLSDNotationFormatter>(sd) << std::endl;
        fileXML.close();

        llifstream file(filename.c_str());
        if (!file.is_open())
        {
            LL_ERRS() << "file could not be opened\n" << LL_ENDL;
            return;
        }
        std::string line;
        LLPointer<LLSDParser> parser = new LLSDNotationParser();
        std::getline(file, line);
        LLSD s_item;
        std::istringstream iss(line);
        if (parser->parse(iss, s_item, line.length()) == LLSDParser::PARSE_FAILURE)
        {
            LL_ERRS()<< "Parsing cache failed" << LL_ENDL;
            return;
        }

        file.close();

        LLPointer<LLInventoryCategory> src2 = new LLInventoryCategory();
        src2->importLLSDMap(s_item);

        ensure_equals("1.item id::getUUID() failed", src1->getUUID(), src2->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", src1->getParentUUID(), src2->getParentUUID());
        ensure_equals("3.type::getType() failed", src1->getType(), src2->getType());
        ensure_equals("4.preferred type::getPreferredType() failed", src1->getPreferredType(), src2->getPreferredType());
        ensure_equals("5.name::getName() failed", src1->getName(), src2->getName());
        ensure_equals("6.thumbnails::getThumbnailUUID() failed", src1->getThumbnailUUID(), src2->getThumbnailUUID());
        ensure_equals("7.favorites::getIsFavorite() failed", src1->getIsFavorite(), src2->getIsFavorite());
    }

    template<> template<>
    void inventory_object::test<14>()
    {
        LLPointer<LLInventoryCategory> src1 = create_random_inventory_cat();

        std::ostringstream ostream;
        src1->exportLegacyStream(ostream, true);

        std::istringstream istream(ostream.str());
        LLPointer<LLInventoryCategory> src2 = new LLInventoryCategory();
        src2->importLegacyStream(istream);

        ensure_equals("1.item id::getUUID() failed", src1->getUUID(), src2->getUUID());
        ensure_equals("2.parent::getParentUUID() failed", src1->getParentUUID(), src2->getParentUUID());
        ensure_equals("3.type::getType() failed", src1->getType(), src2->getType());
        ensure_equals("4.preferred type::getPreferredType() failed", src1->getPreferredType(), src2->getPreferredType());
        ensure_equals("5.name::getName() failed", src1->getName(), src2->getName());
        ensure_equals("13.thumbnails::getThumbnailUUID() failed", src1->getThumbnailUUID(), src2->getThumbnailUUID());
        ensure_equals("14.favorites::getIsFavorite() failed", false, src2->getIsFavorite()); // currently not supposed to carry over
    }

//******class LLSaleInfo*******//

    template<> template<>
    void inventory_object::test<15>()
    {
        set_test_name("legacy export of a sale type outside 0..3 writes 'not'");
        // An unknown sale type (bad server data) used to stream lookup()'s
        // NULL: an access violation on Windows, a bad stream elsewhere.
        for (S32 type : { (S32)LLSaleInfo::FS_COUNT, 7 })
        {
            LLSaleInfo sale(static_cast<LLSaleInfo::EForSale>(type), 10);
            std::ostringstream out;
            ensure("sale info export returns true", sale.exportLegacyStream(out));
            ensure("sale info export leaves the stream good", out.good());
            ensure_equals("sale info export",
                          out.str(),
                          std::string("\tsale_info\t0\n\t{\n\t\tsale_type\tnot\n\t\tsale_price\t10\n\t}\n"));

            LLPointer<LLInventoryItem> src = create_random_inventory_item();
            src->setSaleInfo(sale);
            std::ostringstream item_out;
            src->exportLegacyStream(item_out, true);
            ensure("item export leaves the stream good", item_out.good());
            std::istringstream item_in(item_out.str());
            LLPointer<LLInventoryItem> dst = new LLInventoryItem();
            dst->importLegacyStream(item_in);
            ensure_equals("item reimport: sale type", dst->getSaleInfo().getSaleType(), LLSaleInfo::FS_NOT);
            ensure_equals("item reimport: sale price", dst->getSaleInfo().getSalePrice(), 10);
            ensure_equals("item reimport: name", dst->getName(), src->getName());
        }
    }

//******class LLCategory*******//

    template<> template<>
    void inventory_object::test<16>()
    {
        set_test_name("LLCategory with an unknown top byte stays inside its tables");
        // The defined top-level categories are unchanged.
        ensure_equals("none: count", LLCategory::none.getSubCategoryCount(), 5);
        ensure_equals("none: name", std::string(LLCategory::none.lookupName()), std::string("(none)"));
        ensure_equals("object: count", LLCategory(0x01000000).getSubCategoryCount(), 1);
        ensure_equals("object: name", std::string(LLCategory(0x01000000).lookupName()), std::string("Object"));
        ensure_equals("landmark: count", LLCategory(0x05000000).getSubCategoryCount(), 0);
        ensure_equals("6: count", LLCategory(0x06000000).getSubCategoryCount(), 0);
        ensure_equals("6: name", std::string(LLCategory(0x06000000).lookupName()), std::string("Component"));
        ensure("7 with a subcategory: name", LLCategory(0x07010000).lookupName() == NULL);

        // A top byte above 6 used to index past CATEGORY_INDEX (and, above 7,
        // past CATEGORY_NAME).
        for (U32 top = 7; top <= 255; ++top)
        {
            std::string id = "top byte " + std::to_string(top);
            for (U32 rest : { 0x000000u, 0x010000u, 0x010101u })
            {
                LLCategory cat((top << 24) | rest);
                ensure_equals(id + ": count", cat.getSubCategoryCount(), 0);
                ensure(id + ": name", cat.lookupName() == NULL);
            }
        }
    }

//******legacy readers*******//

    template<> template<>
    void inventory_object::test<17>()
    {
        set_test_name("legacy readers give defined values for malformed lines");
        // Each value below used to come from an uninitialised local. A line
        // that does not parse is now absent, so the field keeps its value,
        // except a permission mask, which reads as no permissions.
        {
            std::istringstream in("\t{\n\t\tcreation_date\tabc\n\t}\n");
            LLPointer<LLInventoryItem> item = new LLInventoryItem();
            poison_stack(0xa5);
            item->importLegacyStream(in);
            ensure_equals("item: unparsable creation_date", (S64)item->getCreationDate(), (S64)0);
        }
        {
            std::istringstream in("\t{\n\t\tbase_mask\tzz\n\t}\n");
            LLPermissions perm;
            poison_stack(0xa5);
            perm.importLegacyStream(in);
            ensure_equals("permissions: unparsable first mask", perm.getMaskBase(), (U32)PERM_NONE);
            ensure_equals("permissions: owner mask follows the base", perm.getMaskOwner(), (U32)PERM_NONE);
        }
        {
            std::istringstream in("\t{\n\t\tgroup_owned\tx\n\t}\n");
            LLPermissions perm;
            poison_stack(0xa5);
            perm.importLegacyStream(in);
            ensure("permissions: unparsable group_owned", !perm.isGroupOwned());
        }
        {
            // The old garbage rarely formed a valid UUID, so this case
            // states the defined value rather than catching the old code.
            std::istringstream in("\t{\n\t\tcreator_id\n\t}\n");
            LLPermissions perm;
            poison_stack(0xa5);
            perm.importLegacyStream(in);
            ensure("permissions: value-less creator_id", perm.getCreator().isNull());
        }
    }

    // The legacy text of an item, as exportLegacyStream() writes it.
    std::string legacy_text(const LLInventoryItem* item)
    {
        std::ostringstream out;
        item->exportLegacyStream(out, true);
        return out.str();
    }

    // Insert text after the first occurrence of what (which must exist).
    std::string insert_after(std::string text, const std::string& what, const std::string& extra)
    {
        size_t pos = text.find(what);
        ensure("fixture text contains " + what, pos != std::string::npos);
        text.insert(pos + what.size(), extra);
        return text;
    }

    // Import text into a new item and check it against src and the rest of
    // the stream: the item must end at its own closing brace.
    void ensure_reads_as(const std::string& desc, const std::string& text, const LLInventoryItem* src)
    {
        std::istringstream in(text + "NEXT\tline\n");
        LLPointer<LLInventoryItem> dst = new LLInventoryItem();
        dst->importLegacyStream(in);
        ensure_equals(desc + ": item id", dst->getUUID(), src->getUUID());
        ensure_equals(desc + ": permissions", dst->getPermissions(), src->getPermissions());
        ensure_equals(desc + ": asset id", dst->getAssetUUID(), src->getAssetUUID());
        ensure_equals(desc + ": type", dst->getType(), src->getType());
        ensure_equals(desc + ": flags", dst->getFlags(), src->getFlags());
        ensure_equals(desc + ": sale type", dst->getSaleInfo().getSaleType(), src->getSaleInfo().getSaleType());
        ensure_equals(desc + ": sale price", dst->getSaleInfo().getSalePrice(), src->getSaleInfo().getSalePrice());
        ensure_equals(desc + ": name", dst->getName(), src->getName());
        ensure_equals(desc + ": description", dst->getDescription(), src->getDescription());
        ensure_equals(desc + ": creation date", dst->getCreationDate(), src->getCreationDate());
        std::string rest;
        std::getline(in, rest);
        ensure_equals(desc + ": the item ends at its closing brace", rest, std::string("NEXT\tline"));
    }

    template<> template<>
    void inventory_object::test<18>()
    {
        set_test_name("a blank line after the permissions block keeps the item's closing brace");
        // The blank line used to re-run the permissions keyword: the block was
        // read again from the defaults up to the item's own '}'.
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = legacy_text(src);
        text = insert_after(text, "\tpermissions 0\n", "");
        text.insert(text.find("\t}\n", text.find("\tpermissions 0\n")) + 3, "\n");
        ensure_reads_as("blank line after permissions", text, src);
        ensure_reads_as("whitespace line after permissions",
                        insert_after(legacy_text(src), "\t\tgroup_id\t" + src->getPermissions().getGroup().asString() + "\n\t}\n", " \t\r\n"),
                        src);
    }

    template<> template<>
    void inventory_object::test<19>()
    {
        set_test_name("a keyword-only line leaves its field unchanged");
        // The keyword used to run again with the previous line's value.
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = legacy_text(src);
        text = insert_after(text, "\t\tdesc\t" + src->getDescription() + "|\n",
                            "\t\ttype\n\t\tname\n\t\tdesc\t\n\t\tflags\n\t\tcreation_date\n");
        ensure_reads_as("keyword-only lines after the values", text, src);

        LLPointer<LLInventoryCategory> cat = create_random_inventory_cat();
        std::ostringstream out;
        cat->exportLegacyStream(out, true);
        std::string cat_text = insert_after(out.str(), "\t\tname\t" + cat->getName() + "|\n", "\t\ttype\n\t\tpref_type\n");
        std::istringstream in(cat_text);
        LLPointer<LLInventoryCategory> dst = new LLInventoryCategory();
        dst->importLegacyStream(in);
        ensure_equals("category: type", dst->getType(), cat->getType());
        ensure_equals("category: preferred type", dst->getPreferredType(), cat->getPreferredType());
        ensure_equals("category: name", dst->getName(), cat->getName());
    }

    template<> template<>
    void inventory_object::test<20>()
    {
        set_test_name("blank lines in and after the sale block");
        // A blank line after the block used to re-enter the sale reader, which
        // then read up to the item's own '}'.
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = legacy_text(src);
        text = insert_after(text, "\t\tsale_type\t", "");
        text.insert(text.find('\n', text.find("\t\tsale_type\t")) + 1, "\n");
        text.insert(text.find("\t}\n", text.find("\tsale_info\t0\n")) + 3, "\n");
        ensure_reads_as("blank lines in and after the sale block", text, src);

        std::istringstream in("\t{\n\n\t\tsale_type\tcopy\n\n\t\tsale_price\t10\n\n\t}\n");
        LLSaleInfo sale;
        bool has_perm_mask = true;
        U32 perm_mask = 0;
        sale.importLegacyStream(in, has_perm_mask, perm_mask);
        ensure_equals("sale block: type", sale.getSaleType(), LLSaleInfo::FS_COPY);
        ensure_equals("sale block: price", sale.getSalePrice(), 10);
        ensure("sale block: no perm_mask", !has_perm_mask);
    }

    template<> template<>
    void inventory_object::test<21>()
    {
        set_test_name("a well-formed item with an empty name and description reads as before");
        // The writer emits "\t\tname\t|" for an empty name; it must still read
        // as an empty name, and the rest of the item as written.
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = legacy_text(src);
        const std::string name_line = "\t\tname\t" + src->getName() + "|\n";
        const std::string desc_line = "\t\tdesc\t" + src->getDescription() + "|\n";
        text.replace(text.find(name_line), name_line.size(), "\t\tname\t|\n");
        text.replace(text.find(desc_line), desc_line.size(), "\t\tdesc\t|\n");
        std::istringstream in(text + "NEXT\tline\n");
        LLPointer<LLInventoryItem> dst = create_random_inventory_item();
        dst->importLegacyStream(in);
        ensure_equals("empty name", dst->getName(), std::string());
        ensure_equals("empty description", dst->getDescription(), std::string());
        ensure_equals("item id", dst->getUUID(), src->getUUID());
        ensure_equals("permissions", dst->getPermissions(), src->getPermissions());
        ensure_equals("creation date", dst->getCreationDate(), src->getCreationDate());
        std::string rest;
        std::getline(in, rest);
        ensure_equals("the item ends at its closing brace", rest, std::string("NEXT\tline"));
    }

    template<> template<>
    void inventory_object::test<22>()
    {
        set_test_name("a garbage group_owned line after the masks does not make the item group owned");
        // The unparsable value used to reuse the last parsed mask, so any
        // non-zero mask before it turned group ownership on.
        std::istringstream in("\t{\n\t\tbase_mask\t00082000\n\t\towner_mask\t00082000\n\t\tgroup_owned\tjunk\n\t}\n");
        LLPermissions perm;
        perm.importLegacyStream(in);
        ensure("permissions: not group owned", !perm.isGroupOwned());

        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = insert_after(legacy_text(src),
                                        "\t\tgroup_id\t" + src->getPermissions().getGroup().asString() + "\n",
                                        "\t\tgroup_owned\tjunk\n");
        ensure_reads_as("item with a garbage group_owned line", text, src);
        ensure("item: not group owned", !src->getPermissions().isGroupOwned());
    }

    template<> template<>
    void inventory_object::test<23>()
    {
        set_test_name("a permission mask line that does not parse reads as no permissions");
        // Absent would leave init()'s PERM_ALL, wider than the data allows.
        struct MaskCase
        {
            const char* keyword;
            U32 (LLPermissions::*get)() const;
        };
        const MaskCase cases[] = {
            { "creator_mask", &LLPermissions::getMaskBase },
            { "base_mask", &LLPermissions::getMaskBase },
            { "owner_mask", &LLPermissions::getMaskOwner },
            { "group_mask", &LLPermissions::getMaskGroup },
            { "everyone_mask", &LLPermissions::getMaskEveryone },
            { "next_owner_mask", &LLPermissions::getMaskNextOwner },
        };
        for (const MaskCase& c : cases)
        {
            for (const char* value : { "\tzz", "\t-", "" })
            {
                const std::string line = std::string(c.keyword) + value;
                std::istringstream in("\t{\n\t\t" + line + "\n\t}\n");
                LLPermissions perm;
                perm.importLegacyStream(in);
                // creator_mask's fixFairUse() would add PERM_MOVE: it must not run.
                ensure_equals("'" + line + "' reads as no permissions", (perm.*c.get)(), (U32)PERM_NONE);
            }
        }

        // In an item, the mask's own field is 0 and the item reads on as written.
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = legacy_text(src);
        const std::string line = "\t\teveryone_mask\t";
        size_t pos = text.find(line);
        ensure("item text has an everyone mask", pos != std::string::npos);
        text.replace(pos + line.size(), text.find('\n', pos) - pos - line.size(), "zz");
        std::istringstream in(text);
        LLPointer<LLInventoryItem> dst = new LLInventoryItem();
        dst->importLegacyStream(in);
        ensure_equals("item: everyone mask", dst->getPermissions().getMaskEveryone(), (U32)PERM_NONE);
        ensure_equals("item: base mask", dst->getPermissions().getMaskBase(), src->getPermissions().getMaskBase());
        ensure_equals("item: name", dst->getName(), src->getName());
    }

    template<> template<>
    void inventory_object::test<24>()
    {
        set_test_name("verifyFloatRange clamps out-of-range values (the old is_approx_equal let many through)");
        LLSD range = LLSD::emptyArray();
        range.append(0.0);
        range.append(5.0);
        LLSD v(6.0);
        ensure("verify returns true", LLSettingsBase::Validator::verifyFloatRange(v, 0, range));
        ensure_equals("6 clamped to 5", v.asReal(), 5.0);
        v = LLSD(-3.0);
        LLSettingsBase::Validator::verifyFloatRange(v, 0, range);
        ensure_equals("-3 clamped to 0", v.asReal(), 0.0);
        v = LLSD(2.5);
        LLSettingsBase::Validator::verifyFloatRange(v, 0, range);
        ensure_equals("2.5 kept", v.asReal(), 2.5);
        LLSD range1 = LLSD::emptyArray();
        range1.append(0.0);
        range1.append(1.0);
        v = LLSD(1.5);
        LLSettingsBase::Validator::verifyFloatRange(v, 0, range1);
        ensure_equals("1.5 clamped to 1", v.asReal(), 1.0);
    }
}

namespace
{
    // The smallest concrete sky and day cycle: llinventory leaves cloning and building to the viewer.
    class TestSky : public LLSettingsSky
    {
    public:
        explicit TestSky(const LLSD& data) : LLSettingsSky(data) {}
        ptr_t buildClone() override { return nullptr; }
    };

    class TestDay : public LLSettingsDay
    {
    public:
        explicit TestDay(const LLSD& data = LLSD::emptyMap()) : LLSettingsDay(data) {}
        ptr_t buildClone() override { return nullptr; }
        ptr_t buildDeepCloneAndUncompress() override { return nullptr; }
        LLSettingsSkyPtr_t getDefaultSky() const override { return nullptr; }
        LLSettingsWaterPtr_t getDefaultWater() const override { return nullptr; }
        LLSettingsSkyPtr_t buildSky(LLSD) const override { return nullptr; }
        LLSettingsWaterPtr_t buildWater(LLSD) const override { return nullptr; }
    };

    // A day cycle read from LLSD whose sky frames build: initialize() needs them.
    class LoadedDay : public TestDay
    {
    public:
        explicit LoadedDay(const LLSD& data) : TestDay(data) {}
        LLSettingsSkyPtr_t buildSky(LLSD data) const override { return std::make_shared<TestSky>(data); }
    };
}

namespace tut
{
    template<> template<>
    void inventory_object::test<25>()
    {
        set_test_name("checked number readers read what sscanf read and refuse what it got wrong");
        S32 s = 7;
        ensure("s32: leading space, trailing text", LLLegacyParse::read_s32("  42 rest", s) && s == 42);
        ensure("s32: plus sign", LLLegacyParse::read_s32("+5", s) && s == 5);
        ensure("s32: minus sign", LLLegacyParse::read_s32("-5", s) && s == -5);
        for (const char* bad : { "+-5", "2147483648", "-2147483649", "abc", "" })
        {
            s = 7;
            ensure(std::string("s32 refuses '") + bad + "'", !LLLegacyParse::read_s32(bad, s) && s == 7);
        }

        U32 u = 9;
        ensure("hex: plain", LLLegacyParse::read_hex_u32("7fffffff", u) && u == 0x7fffffffu);
        ensure("hex: 0x prefix", LLLegacyParse::read_hex_u32(" 0x1F", u) && u == 0x1fu);
        ensure("hex: full range", LLLegacyParse::read_hex_u32("ffffffff", u) && u == 0xffffffffu);
        for (const char* bad : { "-1", "100000000", "zz", "" })
        {
            u = 9;
            ensure(std::string("hex refuses '") + bad + "'", !LLLegacyParse::read_hex_u32(bad, u) && u == 9);
        }

        std::string_view text(" -2.5 1e2 rest");
        F64 d = 0.0;
        ensure("real: first value", LLLegacyParse::read_finite(text, d) && d == -2.5);
        ensure("real: second value", LLLegacyParse::read_finite(text, d) && d == 100.0);
        ensure_equals("real: text moved past the numbers", std::string(text), std::string(" rest"));
        for (const char* bad : { "nan", "inf", "-inf", "1e400", "x" })
        {
            std::string_view bad_text(bad);
            d = 3.0;
            ensure(std::string("real refuses '") + bad + "'",
                   !LLLegacyParse::read_finite(bad_text, d) && d == 3.0 && bad_text == bad);
        }
        std::string_view big("1e39");
        F32 f = 3.0f;
        ensure("F32 refuses a value out of its range", !LLLegacyParse::read_finite(big, f) && f == 3.0f);
    }

    template<> template<>
    void inventory_object::test<26>()
    {
        set_test_name("landmarks read their position and refuse one that is not finite");
        {
            const std::string text("Landmark version 1\nposition 1.5 -2 3e2\n");
            std::unique_ptr<LLLandmark> lm(LLLandmark::constructFromString(text.c_str(), (S32)text.size() + 1));
            ensure("version 1 reads", lm != nullptr);
            LLVector3d pos;
            ensure("version 1 has a global position", lm->getGlobalPos(pos));
            ensure_equals("version 1 position", pos, LLVector3d(1.5, -2.0, 300.0));
        }
        LLUUID region;
        region.generate();
        {
            const std::string text("Landmark version 2\nregion_id " + region.asString() + "\nlocal_pos 10 20.25 30\n");
            std::unique_ptr<LLLandmark> lm(LLLandmark::constructFromString(text.c_str(), (S32)text.size() + 1));
            ensure("version 2 reads", lm != nullptr);
            LLUUID read_region;
            ensure("version 2 has a region", lm->getRegionID(read_region));
            ensure_equals("version 2 region", read_region, region);
            ensure_equals("version 2 local position", lm->getRegionPos(), LLVector3(10.f, 20.25f, 30.f));
        }
        for (const char* pos : { "nan 0 0", "0 inf 0", "0 0 1e999", "1 2" })
        {
            const std::string v1("Landmark version 1\nposition " + std::string(pos) + "\n");
            std::unique_ptr<LLLandmark> lm1(LLLandmark::constructFromString(v1.c_str(), (S32)v1.size() + 1));
            ensure(std::string("version 1 refuses '") + pos + "'", lm1 == nullptr);
            const std::string v2("Landmark version 2\nregion_id " + region.asString() + "\nlocal_pos " + pos + "\n");
            std::unique_ptr<LLLandmark> lm2(LLLandmark::constructFromString(v2.c_str(), (S32)v2.size() + 1));
            ensure(std::string("version 2 refuses '") + pos + "'", lm2 == nullptr);
        }
    }

    template<> template<>
    void inventory_object::test<27>()
    {
        set_test_name("a notecard with a missing embedded item writes and reads back");
        // The count used to include the missing item, so the reader expected
        // one block more than was written and refused the notecard.
        const std::vector<LLPointer<LLInventoryItem> > items{
            create_random_inventory_item(), LLPointer<LLInventoryItem>(), create_random_inventory_item() };
        LLNotecard src;
        src.setItems(items);
        src.setText("First line\nsecond line");
        std::stringstream stream;
        ensure("export", src.exportStream(stream));

        LLNotecard dst;
        ensure("import", dst.importStream(stream));
        ensure_equals("items read back", dst.getItems().size(), (size_t)2);
        ensure_equals("first item", dst.getItems()[0]->getUUID(), items[0]->getUUID());
        ensure_equals("second item", dst.getItems()[1]->getUUID(), items[2]->getUUID());
        ensure_equals("text", dst.getText(), std::string("First line\nsecond line"));
    }

    template<> template<>
    void inventory_object::test<28>()
    {
        set_test_name("sale info: summed prices saturate, the CRC wraps");
        LLSaleInfo sum(LLSaleInfo::FS_COPY, std::numeric_limits<S32>::max() - 5);
        sum.accumulate(LLSaleInfo(LLSaleInfo::FS_COPY, 100));
        ensure_equals("sum saturates at S32 max", sum.getSalePrice(), std::numeric_limits<S32>::max());
        ensure_equals("same sale type kept", sum.getSaleType(), LLSaleInfo::FS_COPY);
        sum.accumulate(LLSaleInfo(LLSaleInfo::FS_ORIGINAL, 1));
        ensure_equals("mixed sale types read as not for sale", sum.getSaleType(), LLSaleInfo::FS_NOT);

        LLSaleInfo small(LLSaleInfo::FS_COPY, 10);
        ensure_equals("CRC of a valid type", small.getCRC32(), (U32)10 + (U32)LLSaleInfo::FS_COPY * 0x07073096u);
        LLSaleInfo odd(static_cast<LLSaleInfo::EForSale>(1000), 3);
        ensure_equals("CRC of an out-of-range type wraps", odd.getCRC32(), (U32)3 + 1000u * 0x07073096u);
    }

    template<> template<>
    void inventory_object::test<29>()
    {
        set_test_name("categories: the favorite label is known, an empty name reads as empty");
        LLPointer<LLInventoryCategory> cat = new LLInventoryCategory();
        LLSD favorite;
        favorite["toggled"] = true;
        ensure("favorite is a known label", cat->importLLSD("favorite", favorite));
        ensure("favorite read", cat->getIsFavorite());

        LLPointer<LLInventoryCategory> src = create_random_inventory_cat();
        std::ostringstream out;
        src->exportLegacyStream(out, true);
        std::string text = out.str();
        const std::string name_line = "\t\tname\t" + src->getName() + "|\n";
        ensure("category text has its name", text.find(name_line) != std::string::npos);
        text.replace(text.find(name_line), name_line.size(), "\t\tname\t|\n");
        std::istringstream in(text);
        LLPointer<LLInventoryCategory> dst = new LLInventoryCategory();
        dst->importLegacyStream(in);
        ensure_equals("empty category name", dst->getName(), std::string());
        ensure_equals("category id", dst->getUUID(), src->getUUID());
    }

    template<> template<>
    void inventory_object::test<30>()
    {
        set_test_name("day cycle: keyframes stay inside the day, bound lookups on an empty track");
        TestDay day;
        const S32 track = (S32)LLSettingsDay::TRACK_GROUND_LEVEL;
        LLSettingsBase::ptr_t sky = std::make_shared<TestSky>(LLSettingsSky::defaults());
        day.setSettingsAtKeyframe(sky, 0.25f, track);
        ensure("move past the end", day.moveTrackKeyframe(track, 0.25f, 1.5f));
        ensure_equals("one keyframe", day.getTrackKeyframes(track).size(), (size_t)1);
        ensure_equals("clamped to the end of the day", day.getTrackKeyframes(track)[0], 1.0f);
        ensure("move before the start", day.moveTrackKeyframe(track, 1.0f, -0.5f));
        ensure_equals("clamped to the start of the day", day.getTrackKeyframes(track)[0], 0.0f);

        ensure_equals("upper bound in a track with a keyframe", day.getUpperBoundFrame(track, 0.5f), 0.0f);
        ensure_equals("lower bound in a track with a keyframe", day.getLowerBoundFrame(track, 0.5f), 0.0f);
        const S32 empty_track = track + 1;
        ensure("the next track is empty", day.isTrackEmpty(empty_track));
        ensure_equals("upper bound in an empty track", day.getUpperBoundFrame(empty_track, 0.5f), 0.5f);
        ensure_equals("lower bound in an empty track", day.getLowerBoundFrame(empty_track, 0.5f), 0.5f);
        ensure_equals("upper bound in a track out of range", day.getUpperBoundFrame(99, 0.5f), 0.5f);
        ensure_equals("lower bound in a track out of range", day.getLowerBoundFrame(-1, 0.5f), 0.5f);
    }

    template<> template<>
    void inventory_object::test<31>()
    {
        set_test_name("sky: an empty density profile has no first layer, validation lists are shared");
        LLSD data = LLSettingsSky::defaults();
        data[LLSettingsSky::SETTING_RAYLEIGH_CONFIG] = LLSD::emptyArray();
        TestSky sky(data);
        ensure("empty Rayleigh profile has no first layer", sky.getRayleighConfig().isUndefined());
        ensure_equals("and stays empty", sky.getRayleighConfigs().size(), 0);
        ensure("Mie profile from the defaults has a first layer", sky.getMieConfig().isMap());

        const LLSettingsBase::validation_list_t& first = LLSettingsSky::validationList();
        ensure("the sky list is built once", &first == &LLSettingsSky::validationList());
        ensure("the sky list is the one validate() uses", &first == &sky.getValidationList());
        ensure("the sky list is not empty", !first.empty());

        // A value out of range is clamped by the bound verifier, as before.
        LLSD out_of_range = LLSettingsSky::defaults();
        out_of_range[LLSettingsSky::SETTING_GAMMA] = 50.0;
        LLSD result = LLSettingsBase::settingValidation(out_of_range, first);
        ensure("out-of-range gamma still validates", result["success"].asBoolean());
        ensure_equals("gamma clamped to 20", out_of_range[LLSettingsSky::SETTING_GAMMA].asReal(), 20.0);
    }

    template<> template<>
    void inventory_object::test<32>()
    {
        set_test_name("settings replaced by nothing are kept; a blender with no frames updates safely");
        // The day-cycle blenders keep null initial and final settings when
        // their track has no frames; an update then replaced the target with
        // a null pointer.
        LLSD data = LLSettingsSky::defaults();
        data[LLSettingsSky::SETTING_GAMMA] = 2.5;
        auto sky = std::make_shared<TestSky>(data);
        sky->replaceSettings(LLSettingsBase::ptr_t());
        ensure_equals("sky kept after a null replace", sky->getGamma(), 2.5f);

        LLSettingsBase::ptr_t end;
        sky->blend(end, 0.5);
        ensure_equals("sky kept after a null blend", sky->getGamma(), 2.5f);

        auto blender = std::make_shared<LLSettingsBlender>(sky, LLSettingsBase::ptr_t(), LLSettingsBase::ptr_t());
        blender->update(0.5);
        ensure_equals("sky kept after a blender with no frames", sky->getGamma(), 2.5f);

        blender->update(1.0);
        ensure_equals("sky kept after a blender with no frames completes", sky->getGamma(), 2.5f);
    }

    namespace
    {
        class TestWater : public LLSettingsWater
        {
        public:
            explicit TestWater(const LLSD& data) : LLSettingsWater(data) {}
            ptr_t buildClone() override { return nullptr; }
        };

        LLSettingsBase::ptr_t make_water() { return std::make_shared<TestWater>(LLSettingsWater::defaults()); }
        LLSettingsBase::ptr_t make_sky() { return std::make_shared<TestSky>(LLSettingsSky::defaults()); }
    }

    template<> template<>
    void inventory_object::test<80>()
    {
        set_test_name("sky: a density profile layer that is neither a map nor an array validates as it always did");
        const std::string keys[] = { LLSettingsSky::SETTING_RAYLEIGH_CONFIG, LLSettingsSky::SETTING_MIE_CONFIG, LLSettingsSky::SETTING_ABSORPTION_CONFIG };
        for (const std::string& key : keys)
        {
            LLSD data = LLSettingsSky::defaults();
            data[key] = llsd::array(1.0);
            LLSD result = LLSettingsBase::settingValidation(data, LLSettingsSky::validationList());
            ensure("a profile of a bare number validates: " + key, result["success"].asBoolean());
            ensure("and becomes one layer of defaults, as it always did: " + key, data[key].isMap());

            LLSD first_layer = LLSettingsSky::defaults()[key][0];
            data = LLSettingsSky::defaults();
            data[key] = first_layer;
            result = LLSettingsBase::settingValidation(data, LLSettingsSky::validationList());
            // The profile itself must be an array, as before the cleanup: a bare map layer fails the type check.
            ensure("a profile that is one bare map layer is refused: " + key, !result["success"].asBoolean());

            data = LLSettingsSky::defaults();
            data[key] = llsd::array(first_layer, first_layer);
            result = LLSettingsBase::settingValidation(data, LLSettingsSky::validationList());
            ensure("an array of map layers validates: " + key, result["success"].asBoolean());

            data = LLSettingsSky::defaults();
            data[key] = llsd::array(first_layer, LLSD());
            result = LLSettingsBase::settingValidation(data, LLSettingsSky::validationList());
            ensure("a map layer followed by an undefined one validates: " + key, result["success"].asBoolean());
            ensure("and is replaced by one layer, as it always was: " + key, data[key].isMap());
        }

        LLSD data = LLSettingsSky::defaults();
        data[LLSettingsSky::SETTING_RAYLEIGH_CONFIG] = llsd::array(1.0);
        TestSky sky(data);
        ensure("a sky with such a profile validates", sky.validate());
    }

    template<> template<>
    void inventory_object::test<81>()
    {
        set_test_name("day cycle: the near keyframe is the one inside the window");
        TestDay day;
        const S32 track = (S32)LLSettingsDay::TRACK_GROUND_LEVEL;
        day.setSettingsAtKeyframe(make_sky(), 0.10f, track);
        day.setSettingsAtKeyframe(make_sky(), 0.50f, track);
        const F32 fudge = LLSettingsDay::DEFAULT_FRAME_SLOP_FACTOR;

        ensure_equals("at the first keyframe", day.getSettingsNearKeyframe(0.10f, track, fudge).first, 0.10f);
        ensure_equals("just past the first keyframe", day.getSettingsNearKeyframe(0.125f, track, fudge).first, 0.10f);
        ensure_equals("at the second keyframe", day.getSettingsNearKeyframe(0.50f, track, fudge).first, 0.50f);
        ensure("far from both keyframes", day.getSettingsNearKeyframe(0.30f, track, fudge).second == nullptr);

        day.setSettingsAtKeyframe(make_sky(), 0.11f, track);
        ensure_equals("a closer keyframe in the window", day.getSettingsNearKeyframe(0.125f, track, fudge).first, 0.11f);
    }

    template<> template<>
    void inventory_object::test<82>()
    {
        set_test_name("day cycle: the water at a keyframe shares the track's ownership");
        TestDay day;
        LLSettingsBase::ptr_t water = make_water();
        day.setSettingsAtKeyframe(water, 0.0f, (S32)LLSettingsDay::TRACK_WATER);
        long before = water.use_count();
        {
            LLSettingsWater::ptr_t got = day.getWaterAtKeyframe(0.0f);
            ensure("the water is found", got != nullptr);
            ensure("it is the water in the track", got.get() == water.get());
            ensure_equals("it is one more owner of the same object", water.use_count(), before + 1);
        }
        ensure_equals("and gives it back", water.use_count(), before);
        ensure("no water at another keyframe", day.getWaterAtKeyframe(0.5f) == nullptr);
    }

    template<> template<>
    void inventory_object::test<83>()
    {
        set_test_name("day cycle: a null frame is refused");
        TestDay day;
        const S32 track = (S32)LLSettingsDay::TRACK_GROUND_LEVEL;
        day.setSettingsAtKeyframe(LLSettingsBase::ptr_t(), 0.25f, track);
        ensure("nothing was added", day.isTrackEmpty(track));

        LLSettingsDay::CycleTrack_t source;
        source[0.0f] = LLSettingsBase::ptr_t();
        ensure("a track whose first frame is null is not copied", !day.replaceCycleTrack(track, source));
        ensure("and the track stays empty", day.isTrackEmpty(track));

        source[0.0f] = make_sky();
        source[0.5f] = LLSettingsBase::ptr_t();
        ensure("a track with a null frame after the first is not copied", !day.replaceCycleTrack(track, source));
        ensure("and the track still stays empty", day.isTrackEmpty(track));
    }

    template<> template<>
    void inventory_object::test<84>()
    {
        set_test_name("sky: the Mie anisotropy is stored; sky setters clear the asset id");
        TestSky sky(LLSettingsSky::defaults());
        sky.setMieAnisotropy(0.5f);
        ensure_equals("Mie anisotropy set", sky.getMieAnisotropy(), 0.5f);

        LLSD empty = LLSettingsSky::defaults();
        empty[LLSettingsSky::SETTING_MIE_CONFIG] = LLSD::emptyArray();
        TestSky no_layers(empty);
        no_layers.setMieAnisotropy(0.5f);
        ensure_equals("no layer, no change", no_layers.getMieConfigs().size(), 0);

        const LLUUID id("11111111-2222-3333-4444-555555555555");
        auto check = [&](const char* what, const std::function<void(TestSky&)>& set)
        {
            TestSky s(LLSettingsSky::defaults());
            s.setDirtyFlag(false);  // a new sky starts dirty
            s.setAssetId(id);
            ensure(std::string("clean before ") + what, !s.isDirty());
            ensure_equals(std::string("asset id kept before ") + what, s.getAssetId(), id);
            set(s);
            ensure(std::string("asset id cleared by ") + what, s.getAssetId().isNull());
            ensure(std::string("sky marked changed by ") + what, s.isDirty());
        };
        check("setCloudColor", [](TestSky& s) { s.setCloudColor(LLColor3(0.1f, 0.2f, 0.3f)); });
        check("setCloudPosDensity1", [](TestSky& s) { s.setCloudPosDensity1(LLColor3(0.1f, 0.2f, 0.3f)); });
        check("setCloudPosDensity2", [](TestSky& s) { s.setCloudPosDensity2(LLColor3(0.1f, 0.2f, 0.3f)); });
        check("setCloudScale", [](TestSky& s) { s.setCloudScale(0.3f); });
        check("setCloudVariance", [](TestSky& s) { s.setCloudVariance(0.3f); });
        check("setGlow", [](TestSky& s) { s.setGlow(LLColor3(0.1f, 0.0f, 0.3f)); });
        check("setStarBrightness", [](TestSky& s) { s.setStarBrightness(0.3f); });
        check("setReflectionProbeAmbiance", [](TestSky& s) { s.setReflectionProbeAmbiance(0.3f); });
    }

    template<> template<>
    void inventory_object::test<85>()
    {
        set_test_name("settings: a long name is cut on a character boundary");
        LLSettingsBase::Validator::verify_pr cut = LLSettingsBase::Validator::stringLength(63);

        LLSD ascii = LLSD::String(std::string(70, 'a'));
        ensure("ascii name verifies", cut(ascii, 0));
        ensure_equals("ascii name cut to 63 bytes", ascii.asString().size(), (size_t)63);

        // 62 bytes, then a two-byte character that would straddle byte 63.
        std::string text = std::string(62, 'a') + "\xC3\xA9" + "bbb";
        LLSD name = LLSD::String(text);
        ensure("multibyte name verifies", cut(name, 0));
        ensure_equals("the split character is dropped whole", name.asString(), std::string(62, 'a'));

        LLSD fits = LLSD::String(std::string(61, 'a') + "\xC3\xA9");
        ensure("fitting name verifies", cut(fits, 0));
        ensure_equals("a name that fits is kept", fits.asString().size(), (size_t)63);
    }

    template<> template<>
    void inventory_object::test<40>()
    {
        set_test_name("a partial item update keeps permissions, thumbnail and favorite");
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        LLUUID thumbnail;
        thumbnail.generate();
        src->setThumbnailUUID(thumbnail);
        src->setFavorite(true);

        LLPointer<LLInventoryItem> dst = new LLInventoryItem(src.get());
        LLSD update;
        update["name"] = "renamed";
        ensure("partial update accepted", dst->fromLLSD(update, false));
        ensure_equals("name changed", dst->getName(), std::string("renamed"));
        ensure_equals("permissions kept", dst->getPermissions(), src->getPermissions());
        ensure_equals("creator kept", dst->getPermissions().getCreator(), src->getPermissions().getCreator());
        ensure_equals("thumbnail kept", dst->getThumbnailUUID(), thumbnail);
        ensure("favorite kept", dst->getIsFavorite());
        ensure_equals("asset id kept", dst->getAssetUUID(), src->getAssetUUID());
        ensure_equals("inventory type kept", dst->getInventoryType(), src->getInventoryType());
    }

    template<> template<>
    void inventory_object::test<41>()
    {
        set_test_name("a present thumbnail or favorite key is authoritative, a full update resets what it lacks");
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        LLUUID thumbnail;
        thumbnail.generate();
        src->setThumbnailUUID(thumbnail);
        src->setFavorite(true);

        // A clear arrives as an undefined value under the key.
        LLPointer<LLInventoryItem> dst = new LLInventoryItem(src.get());
        LLSD update;
        update["thumbnail"] = LLSD();
        dst->fromLLSD(update, false);
        ensure("thumbnail cleared", dst->getThumbnailUUID().isNull());
        ensure("favorite untouched by the thumbnail update", dst->getIsFavorite());

        update = LLSD();
        update["favorite"] = LLSD();
        dst->fromLLSD(update, false);
        ensure("favorite cleared", !dst->getIsFavorite());

        dst = new LLInventoryItem(src.get());
        update = LLSD();
        update["favorite"]["toggled"] = false;
        dst->fromLLSD(update, false);
        ensure("favorite toggled off", !dst->getIsFavorite());
        ensure_equals("thumbnail untouched by the favorite update", dst->getThumbnailUUID(), thumbnail);

        // A full update (the default) starts from nothing.
        dst = new LLInventoryItem(src.get());
        LLSD full;
        full["name"] = "full";
        dst->fromLLSD(full);
        ensure("full update: thumbnail reset", dst->getThumbnailUUID().isNull());
        ensure("full update: favorite reset", !dst->getIsFavorite());
        ensure("full update: creator reset", dst->getPermissions().getCreator().isNull());
    }

    template<> template<>
    void inventory_object::test<42>()
    {
        set_test_name("a partial folder update keeps thumbnail and favorite");
        LLPointer<LLInventoryCategory> src = create_random_inventory_cat();
        LLUUID thumbnail;
        thumbnail.generate();
        src->setThumbnailUUID(thumbnail);
        src->setFavorite(true);

        LLPointer<LLInventoryCategory> dst = new LLInventoryCategory(src.get());
        LLSD update;
        update["name"] = "renamed";
        dst->fromLLSD(update, false);
        ensure_equals("name changed", dst->getName(), std::string("renamed"));
        ensure_equals("thumbnail kept", dst->getThumbnailUUID(), thumbnail);
        ensure("favorite kept", dst->getIsFavorite());

        update = LLSD();
        update["thumbnail"] = LLSD();
        dst->fromLLSD(update, false);
        ensure("thumbnail cleared by a present key", dst->getThumbnailUUID().isNull());
        ensure("favorite untouched by the thumbnail update", dst->getIsFavorite());

        update = LLSD();
        update["favorite"] = LLSD();
        dst->fromLLSD(update, false);
        ensure("favorite cleared by a present key", !dst->getIsFavorite());

        dst = new LLInventoryCategory(src.get());
        LLSD full;
        full["name"] = "full";
        dst->fromLLSD(full);
        ensure("full update: thumbnail reset", dst->getThumbnailUUID().isNull());
        ensure("full update: favorite reset", !dst->getIsFavorite());
    }

    template<> template<>
    void inventory_object::test<43>()
    {
        set_test_name("a name or description line without a tab keeps its first token");
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        std::string text = legacy_text(src);
        const std::string name_line = "\t\tname\t" + src->getName() + "|\n";
        const std::string desc_line = "\t\tdesc\t" + src->getDescription() + "|\n";
        text.replace(text.find(name_line), name_line.size(), "\t\tname My Item|\n");
        text.replace(text.find(desc_line), desc_line.size(), "\t\tdesc (No Description)|\n");
        std::istringstream in(text);
        LLPointer<LLInventoryItem> dst = new LLInventoryItem();
        dst->importLegacyStream(in);
        ensure_equals("name", dst->getName(), std::string("My"));
        ensure_equals("description", dst->getDescription(), std::string("(No"));
        ensure_equals("item id", dst->getUUID(), src->getUUID());
    }

    template<> template<>
    void inventory_object::test<44>()
    {
        set_test_name("an item with a long metadata line reads completely");
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        // The random item may carry a thumbnail or a favorite mark; the
        // exported text must hold only the metadata line inserted below.
        src->setThumbnailUUID(LLUUID::null);
        src->setFavorite(false);
        src->setRuntime("");
        LLUUID thumbnail;
        thumbnail.generate();
        // A runtime with a space and long enough that the line exceeds the old
        // 254-character field: both cut the metadata before.
        const std::string runtime = "mono " + std::string(240, 'm');
        const std::string metadata_line = "\t\tmetadata\t<llsd><map>"
            "<key>favorite</key><map><key>toggled</key><boolean>1</boolean></map>"
            "<key>script</key><map><key>runtime</key><string>" + runtime + "</string></map>"
            "<key>thumbnail</key><map><key>asset_id</key><uuid>" + thumbnail.asString() + "</uuid></map>"
            "</map></llsd>\n";
        ensure("fixture: the metadata line holds 255 characters or more", metadata_line.size() >= 255);
        std::string text = legacy_text(src);
        ensure("fixture: no exported metadata", text.find("\t\tmetadata\t") == std::string::npos);
        const size_t name_pos = text.find("\t\tname\t");
        ensure("fixture: the name line", name_pos != std::string::npos);
        text.insert(name_pos, metadata_line);

        std::istringstream in(text + "NEXT\tline\n");
        LLPointer<LLInventoryItem> dst = new LLInventoryItem();
        dst->importLegacyStream(in);
        ensure_equals("thumbnail", dst->getThumbnailUUID(), thumbnail);
        ensure("favorite", dst->getIsFavorite());
        ensure_equals("runtime", dst->getRuntime(), runtime);
        ensure_equals("item id", dst->getUUID(), src->getUUID());
        ensure_equals("type", dst->getType(), src->getType());
        ensure_equals("name", dst->getName(), src->getName());
        ensure_equals("description", dst->getDescription(), src->getDescription());
        std::string rest;
        std::getline(in, rest);
        ensure_equals("the item ends at its closing brace", rest, std::string("NEXT\tline"));
    }

    template<> template<>
    void inventory_object::test<45>()
    {
        set_test_name("a name or description with a line feed or a pipe is written on one line");
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        // fromLLSD keeps line feeds and pipes in a description.
        LLSD update;
        update["desc"] = "first\n} second\ntype music|x";
        src->fromLLSD(update, false);
        ensure("fixture: the description holds a line feed", src->getDescription().find('\n') != std::string::npos);
        std::string text = legacy_text(src);
        std::istringstream in(text + "NEXT\tline\n");
        LLPointer<LLInventoryItem> dst = new LLInventoryItem();
        dst->importLegacyStream(in);
        ensure_equals("item id", dst->getUUID(), src->getUUID());
        ensure_equals("type", dst->getType(), src->getType());
        ensure_equals("permissions", dst->getPermissions(), src->getPermissions());
        ensure_equals("name", dst->getName(), src->getName());
        ensure_equals("description", dst->getDescription(), std::string("first } second type music x"));
        ensure_equals("creation date", dst->getCreationDate(), src->getCreationDate());
        std::string rest;
        std::getline(in, rest);
        ensure_equals("the item ends at its closing brace", rest, std::string("NEXT\tline"));
        ensure("the stored description keeps its line feed", src->getDescription().find('\n') != std::string::npos);
    }

    template<> template<>
    void inventory_object::test<46>()
    {
        set_test_name("a full item update keeps the permissions on OpenSim and resets them on Second Life");
        LLPointer<LLInventoryItem> src = create_random_inventory_item();
        LLSD full;
        full["name"] = "full";

#ifdef OPENSIM
        LLPermissions::setupIsInOpenSim(true);
        LLPointer<LLInventoryItem> os_dst = new LLInventoryItem(src.get());
        os_dst->fromLLSD(full);
        LLPermissions::setupIsInOpenSim(false);
        ensure_equals("OpenSim: permissions kept", os_dst->getPermissions(), src->getPermissions());
#endif

        LLPointer<LLInventoryItem> dst = new LLInventoryItem(src.get());
        dst->fromLLSD(full);
        ensure("Second Life: creator reset", dst->getPermissions().getCreator().isNull());
        ensure("Second Life: owner reset", dst->getPermissions().getOwner().isNull());
    }

    template<> template<>
    void inventory_object::test<60>()
    {
        set_test_name("a permissions block that ends without its closing brace reads as no permissions");
        auto ensure_none = [](const std::string& what, const LLPermissions& perm)
        {
            ensure_equals(what + ": base", perm.getMaskBase(), (U32)PERM_NONE);
            ensure_equals(what + ": owner", perm.getMaskOwner(), (U32)PERM_NONE);
            ensure_equals(what + ": group", perm.getMaskGroup(), (U32)PERM_NONE);
            ensure_equals(what + ": everyone", perm.getMaskEveryone(), (U32)PERM_NONE);
            ensure_equals(what + ": next owner", perm.getMaskNextOwner(), (U32)PERM_NONE);
        };
        for (const char* text : { "\t{\n", "\t{\n\t\tcreator_id\t00000000-0000-0000-0000-000000000000\n",
                                  "\t{\n\t\tbase_mask\t0008e0fb\n", "\t{\n\t\tbase_mask\t0008e0fb\n\t\towner_mask\t00082",
                                  "" })
        {
            std::istringstream in(text);
            LLPermissions perm;
            ensure(std::string("cut block is refused: ") + text, !perm.importLegacyStream(in));
            ensure_none(std::string("cut block: ") + text, perm);
        }
        {
            // A first line too long for the line buffer ends the block.
            std::istringstream in("\t{\n" + std::string(16384, 'x') + "\n\t\tbase_mask\t0008e0fb\n\t}\n");
            LLPermissions perm;
            ensure("a line of 16384 characters is refused", !perm.importLegacyStream(in));
            ensure_none("long line", perm);
        }
        {
            // The longest line that fits still reads, and a closing brace without a line feed closes the block.
            std::istringstream in("\t{\n" + std::string(16383, 'x') + "\n\t\tbase_mask\t00082000\n\t}");
            LLPermissions perm;
            ensure("a line of 16383 characters reads", perm.importLegacyStream(in));
            ensure_equals("base mask read", perm.getMaskBase(), (U32)0x00082000);
        }
        {
            std::istringstream in("\t{\n\t\tbase_mask\t00082000\n\t\towner_mask\t00082000\n\t}\n");
            LLPermissions perm;
            ensure("a closed block reads", perm.importLegacyStream(in));
            ensure_equals("closed block: owner mask", perm.getMaskOwner(), (U32)0x00082000);
        }
    }

    template<> template<>
    void inventory_object::test<61>()
    {
        set_test_name("sale info: a cut block is refused, a sale type outside the range is not for sale");
        bool has_perm_mask = false;
        U32 perm_mask = 0;
        for (const char* text : { "\t{\n", "\t{\n\t\tsale_type\tcopy\n\t\tsale_price\t10\n", "" })
        {
            std::istringstream in(text);
            LLSaleInfo sale(LLSaleInfo::FS_COPY, 5);
            ensure(std::string("cut sale block is refused: ") + text, !sale.importLegacyStream(in, has_perm_mask, perm_mask));
            ensure_equals("cut sale block is not for sale", sale.getSaleType(), LLSaleInfo::FS_NOT);
            ensure_equals("cut sale block has no price", sale.getSalePrice(), 0);
        }
        {
            std::istringstream in("\t{\n\t\tsale_type\tcopy\n\t\tsale_price\t10\n\t}");
            LLSaleInfo sale;
            ensure("a closed sale block reads", sale.importLegacyStream(in, has_perm_mask, perm_mask));
            ensure_equals("closed sale block type", sale.getSaleType(), LLSaleInfo::FS_COPY);
            ensure_equals("closed sale block price", sale.getSalePrice(), 10);
        }
        for (S32 type : { 4, 200, 257, -1 })
        {
            LLSD sd = LLSD::emptyMap();
            sd["sale_type"] = type;
            sd["sale_price"] = 5;
            LLSaleInfo sale(LLSaleInfo::FS_COPY, 5);
            ensure("fromLLSD reads", sale.fromLLSD(sd, has_perm_mask, perm_mask));
            ensure_equals("out-of-range type is not for sale", sale.getSaleType(), LLSaleInfo::FS_NOT);
            ensure("out-of-range type does not count as for sale", !sale.isForSale());
        }
        for (S32 type = LLSaleInfo::FS_NOT; type < LLSaleInfo::FS_COUNT; ++type)
        {
            LLSD sd = LLSD::emptyMap();
            sd["sale_type"] = type;
            LLSaleInfo sale;
            sale.fromLLSD(sd, has_perm_mask, perm_mask);
            ensure_equals("a valid type reads unchanged", (S32)sale.getSaleType(), type);
        }
    }

    template<> template<>
    void inventory_object::test<62>()
    {
        set_test_name("notecard: the text length line takes any white space, written item numbers count the items");
        // sscanf("Text length %d") took any run of white space, including none.
        for (const char* length_line : { "Text length 5", "Text length\t5", "Text  length 5", "Text length5", "Textlength5" })
        {
            const std::string text = std::string("Linden text version 2\n{\nLLEmbeddedItems version 1\n{\ncount 0\n}\n")
                + length_line + "\nhello}\n";
            std::istringstream in(text);
            LLNotecard notecard;
            ensure(std::string("reads: ") + length_line, notecard.importStream(in));
            ensure_equals(std::string("text: ") + length_line, notecard.getText(), std::string("hello"));
        }
        for (const char* length_line : { " Text length 5", "Text length x", "Text length 99999999999" })
        {
            const std::string text = std::string("Linden text version 2\n{\nLLEmbeddedItems version 1\n{\ncount 0\n}\n")
                + length_line + "\nhello}\n";
            std::istringstream in(text);
            LLNotecard notecard;
            ensure(std::string("refused: ") + length_line, !notecard.importStream(in));
        }

        const std::vector<LLPointer<LLInventoryItem> > items{
            create_random_inventory_item(), LLPointer<LLInventoryItem>(), create_random_inventory_item() };
        LLNotecard src;
        src.setItems(items);
        src.setText("text");
        std::ostringstream out;
        ensure("export", src.exportStream(out));
        const std::string written = out.str();
        ensure("first item is numbered 0", written.find("ext char index 0\n") != std::string::npos);
        ensure("second item is numbered 1", written.find("ext char index 1\n") != std::string::npos);
        ensure("no item is numbered 2", written.find("ext char index 2\n") == std::string::npos);
    }

    template<> template<>
    void inventory_object::test<63>()
    {
        set_test_name("landmark header: white space as sscanf took it, a version that does not fit is refused");
        const std::string body("position 1 2 3\n");
        for (const char* header : { "Landmark version 1\n", "Landmark  version\t1\n", "Landmarkversion1\n",
                                    "Landmark version +1\n", "Landmark version 1\n\n", "Landmark version 1" })
        {
            const std::string text = std::string(header) + body;
            std::unique_ptr<LLLandmark> lm(LLLandmark::constructFromString(text.c_str(), (S32)text.size() + 1));
            ensure(std::string("reads: ") + header, lm != nullptr);
            LLVector3d pos;
            ensure(std::string("has a position: ") + header, lm->getGlobalPos(pos));
            ensure_equals(std::string("position: ") + header, pos, LLVector3d(1.0, 2.0, 3.0));
        }
        // 4294967297 wrapped to version 1 under %u.
        for (const char* header : { "Landmark version 4294967297\n", "Landmark version -4294967295\n",
                                    "Landmark version\n", "Landmark version x\n", "Landmark 1\n" })
        {
            const std::string text = std::string(header) + body;
            std::unique_ptr<LLLandmark> lm(LLLandmark::constructFromString(text.c_str(), (S32)text.size() + 1));
            ensure(std::string("refused: ") + header, lm == nullptr);
        }

        std::string_view rest(" 42x");
        U32 value = 0;
        ensure("u32 reads", LLLegacyParse::read_u32(rest, value));
        ensure_equals("u32 value", value, (U32)42);
        ensure_equals("u32 moves past the number", std::string(rest), std::string("x"));
        for (const char* bad : { "-1", "4294967296", "+-1", "x", "" })
        {
            std::string_view bad_text(bad);
            value = 9;
            ensure(std::string("u32 refuses '") + bad + "'", !LLLegacyParse::read_u32(bad_text, value) && value == 9);
        }
    }

    template<> template<>
    void inventory_object::test<64>()
    {
        set_test_name("parcel: the prim capacity does not overflow, an unknown ownership status is held safely");
        LLParcel parcel;
        parcel.init(LLUUID::null, false, false, false, 0, 0, 0, 4096, 15000, 1.f);
        ensure_equals("capacity of an ordinary parcel", parcel.getMaxPrimCapacity(), 937);
        parcel.init(LLUUID::null, false, false, false, 0, 0, 0, std::numeric_limits<S32>::max(),
                    std::numeric_limits<S32>::max(), 1.f);
        ensure_equals("capacity saturates", parcel.getMaxPrimCapacity(), 2147483520);
        parcel.init(LLUUID::null, false, false, false, 0, 0, 0, std::numeric_limits<S32>::max(),
                    std::numeric_limits<S32>::min(), 1.f);
        ensure_equals("a negative product saturates", parcel.getMaxPrimCapacity(), std::numeric_limits<S32>::min());

        static_assert(sizeof(LLParcel::EOwnershipStatus) == sizeof(S32), "the status has a fixed type");
        parcel.setOwnershipStatus(static_cast<LLParcel::EOwnershipStatus>(255));
        ensure_equals("a stored byte reads back", (S32)parcel.getOwnershipStatus(), 255);
    }

    template<> template<>
    void inventory_object::test<86>()
    {
        set_test_name("day cycle: a frame at 100 % read before the frame at 0 % is dropped, with and without validation");
        for (const bool validate : { false, true })
        {
            LLSD endSky = LLSettingsSky::defaults();
            endSky[LLSettingsDay::SETTING_TYPE] = "sky";
            endSky[LLSettingsDay::SETTING_NAME] = "end";
            LLSD startSky = endSky;
            startSky[LLSettingsDay::SETTING_NAME] = "start";
            LLSD frames = LLSD::emptyMap();
            frames["end"] = endSky;
            frames["start"] = startSky;
            LLSD track = LLSD::emptyArray();
            track.append(LLSDMap(LLSettingsDay::SETTING_KEYKFRAME, 1.0)(LLSettingsDay::SETTING_KEYNAME, "end"));
            track.append(LLSDMap(LLSettingsDay::SETTING_KEYKFRAME, 0.0)(LLSettingsDay::SETTING_KEYNAME, "start"));
            LLSD tracks = LLSD::emptyArray();
            tracks.append(LLSD::emptyArray());
            tracks.append(track);
            LLSD data = LLSD::emptyMap();
            data[LLSettingsDay::SETTING_TRACKS] = tracks;
            data[LLSettingsDay::SETTING_FRAMES] = frames;

            LoadedDay day(data);
            const std::string what = validate ? "validated: " : "not validated: ";
            // no water frame is built here, so initialize() reports false after it has filled the sky track
            ensure(what + "no water frame", ! day.initialize(validate));
            const auto& kept = day.getCycleTrackConst(1);
            ensure_equals(what + "one frame", kept.size(), (size_t)1);
            ensure_equals(what + "at 0 %", kept.begin()->first, 0.0f);
            ensure_equals(what + "the 0 % frame is kept", kept.begin()->second->getName(), std::string("start"));
        }
    }
}
