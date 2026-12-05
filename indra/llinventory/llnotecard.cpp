/**
 * @file llnotecard.cpp
 * @brief LLNotecard class definition
 *
 * $LicenseInfo:firstyear=2006&license=viewerlgpl$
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
#include "llnotecard.h"
#include "llstreamtools.h"
#include "lllegacyparse.h"

#include <algorithm>
#include <string_view>

LLNotecard::LLNotecard(S32 max_text)
    : mMaxText(max_text)
{
}

LLNotecard::~LLNotecard() = default;

bool LLNotecard::importEmbeddedItemsStream(std::istream& str)
{
    // Version 1 format:
    //      LLEmbeddedItems version 1
    //      {
    //          count <number of entries being used and not deleted>
    //          {
    //              ext char index <index>
    //              <InventoryItem chunk>
    //          }
    //      }

    S32 count = 0;

    str >> std::ws >> "LLEmbeddedItems version" >> mEmbeddedVersion >> "\n";
    if (str.fail())
    {
        LL_WARNS() << "Invalid Linden text file header" << LL_ENDL;
        return false;
    }

    if( 1 != mEmbeddedVersion )
    {
        LL_WARNS() << "Invalid LLEmbeddedItems version: " << mEmbeddedVersion << LL_ENDL;
        return false;
    }

    str >> std::ws >> "{\n";
    if(str.fail())
    {
        LL_WARNS() << "Invalid Linden text file format: missing {" << LL_ENDL;
        return false;
    }

    str >> std::ws >> "count " >> count >> "\n";
    if(str.fail())
    {
        LL_WARNS() << "Invalid LLEmbeddedItems count" << LL_ENDL;
        return false;
    }

    if((count < 0))
    {
        LL_WARNS() << "Invalid LLEmbeddedItems count value: " << count << LL_ENDL;
        return false;
    }

    for (S32 i = 0; i < count; ++i)
    {
        str >> std::ws >> "{\n";
        if(str.fail())
        {
            LL_WARNS() << "Invalid LLEmbeddedItems file format: missing {" << LL_ENDL;
            return false;
        }

        // The number is informational: an item's position in the file is the index the
        // text refers to, as in every other viewer.
        U32 index = 0;
        str >> std::ws >> "ext char index " >> index >> "\n";
        if(str.fail())
        {
            LL_WARNS() << "Invalid LLEmbeddedItems file format: missing ext char index" << LL_ENDL;
            return false;
        }
        if (index != static_cast<U32>(i))
        {
            LL_WARNS() << "LLEmbeddedItems item " << i << " is numbered " << index
                       << ": the position in the file is used" << LL_ENDL;
        }

        str >> std::ws >> "inv_item\t0\n";
        if(str.fail())
        {
            LL_WARNS() << "Invalid LLEmbeddedItems file format: missing inv_item" << LL_ENDL;
            return false;
        }

        LLPointer<LLInventoryItem> item = new LLInventoryItem;
        if (!item->importLegacyStream(str))
        {
            LL_INFOS() << "notecard import failed" << LL_ENDL;
            return false;
        }
        mItems.push_back(item);

        str >> std::ws >> "}\n";
        if(str.fail())
        {
            LL_WARNS() << "Invalid LLEmbeddedItems file format: missing }" << LL_ENDL;
            return false;
        }
    }

    str >> std::ws >> "}\n";
    if(str.fail())
    {
        LL_WARNS() << "Invalid LLEmbeddedItems file format: missing }" << LL_ENDL;
        return false;
    }

    return true;
}

bool LLNotecard::importStream(std::istream& str)
{
    // Version 1 format:
    //      Linden text version 1
    //      {
    //          <EmbeddedItemList chunk>
    //          Text length
    //          <ASCII text; 0x80 | index = embedded item>
    //      }

    // Version 2 format: (NOTE: Imports identically to version 1)
    //      Linden text version 2
    //      {
    //          <EmbeddedItemList chunk>
    //          Text length
    //          <UTF8 text; FIRST_EMBEDDED_CHAR + index = embedded item>
    //      }

    str >> std::ws >> "Linden text version " >> mVersion >> "\n";
    if(str.fail())
    {
        LL_WARNS() << "Invalid Linden text file header " << LL_ENDL;
        return false;
    }

    if( 1 != mVersion && 2 != mVersion)
    {
        LL_WARNS() << "Invalid Linden text file version: " << mVersion << LL_ENDL;
        return false;
    }

    str >> std::ws >> "{\n";
    if(str.fail())
    {
        LL_WARNS() << "Invalid Linden text file format" << LL_ENDL;
        return false;
    }

    if(!importEmbeddedItemsStream(str))
    {
        return false;
    }

    char line_buf[STD_STRING_BUF_SIZE]; /* Flawfinder: ignore */
    str.getline(line_buf, STD_STRING_BUF_SIZE);
    if(str.fail())
    {
        LL_WARNS() << "Invalid Linden text length field" << LL_ENDL;
        return false;
    }
    line_buf[STD_STRING_STR_LEN] = '\0';

    // As sscanf("Text length %d") read it: each space matched any run of white space, including none.
    std::string_view length_line(line_buf);
    S32 text_len = 0;
    bool length_ok = length_line.starts_with("Text");
    if (length_ok)
    {
        length_line = LLLegacyParse::skip_space(length_line.substr(4));
        length_ok = length_line.starts_with("length")
            && LLLegacyParse::read_s32(length_line.substr(6), text_len);
    }
    if (!length_ok)
    {
        LL_WARNS() << "Invalid Linden text length field" << LL_ENDL;
        return false;
    }

    if(text_len > mMaxText || text_len < 0)
    {
        LL_WARNS() << "Invalid Linden text length: " << text_len << LL_ENDL;
        return false;
    }

    std::string text(text_len, '\0');
    fullread(str, text.data(), text_len);
    if (str.fail())
    {
        LL_WARNS() << "Invalid Linden text: text shorter than text length: " << text_len << LL_ENDL;
        return false;
    }

    // The text ends at its first NUL, as it always has.
    text.resize(std::min(text.find('\0'), text.size()));
    mText = std::move(text);
    return true;
}

////////////////////////////////////////////////////////////////////////////

bool LLNotecard::exportEmbeddedItemsStream( std::ostream& out_stream )
{
    out_stream << "LLEmbeddedItems version 1\n";
    out_stream << "{\n";

    // Only the items that exist are written, so only they are counted: the
    // reader expects exactly "count" item blocks.
    const auto written = std::count_if(mItems.begin(), mItems.end(),
                                       [](const LLPointer<LLInventoryItem>& item) { return item.notNull(); });
    out_stream << "count " << written << "\n";

    // The reader takes an item's position in the file as its index, so the written
    // numbers count the blocks written.
    S32 idx = 0;
    for (const LLPointer<LLInventoryItem>& item_ptr : mItems)
    {
        LLInventoryItem* item = item_ptr;
        if (item)
        {
            out_stream << "{\n";
            out_stream << llformat("ext char index %d\n", idx  );
            if( !item->exportLegacyStream( out_stream ) )
            {
                return false;
            }
            out_stream << "}\n";
            ++idx;
        }
        else
        {
            LL_WARNS() << "Notecard embedded item is missing: the items after it move up" << LL_ENDL;
        }
    }

    out_stream << "}\n";

    return true;
}

bool LLNotecard::exportStream( std::ostream& out_stream )
{
    out_stream << "Linden text version 2\n";
    out_stream << "{\n";

    if( !exportEmbeddedItemsStream( out_stream ) )
    {
        return false;
    }

    out_stream << "Text length " << mText.length() << "\n";
    out_stream << mText;
    out_stream << "}\n";

    return true;
}

////////////////////////////////////////////////////////////////////////////

void LLNotecard::setItems(const std::vector<LLPointer<LLInventoryItem> >& items)
{
    mItems = items;
}

void LLNotecard::setText(const std::string& text)
{
    mText = text;
}
