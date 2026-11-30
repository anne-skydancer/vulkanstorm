/**
 * @file lldiriterator_test.cpp
 * @date 2011-06
 * @brief LLDirIterator test cases.
 *
 * $LicenseInfo:firstyear=2011&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2011, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.,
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
#include "lltut.h"
#include "../lldiriterator.h"
#include "../llfspath.h"

#include <algorithm>
#include <boost/filesystem.hpp>


namespace tut
{

    struct LLDirIteratorFixture
    {
        LLDirIteratorFixture()
        {
        }
    };
    typedef test_group<LLDirIteratorFixture> LLDirIteratorTest_factory;
    typedef LLDirIteratorTest_factory::object LLDirIteratorTest_t;
    LLDirIteratorTest_factory tf("LLDirIterator");

    /*
    CHOP-662 was originally introduced to deal with crashes deleting files from
    a directory (VWR-25500). However, this introduced a crash looking for
    old chat logs as the glob_to_regex function in lldiriterator wasn't escaping lots of regexp characters
    */
    void test_chop_662(void)
    {
        //  Check a selection of bad group names from the crash reports
        LLDirIterator iter(".","+bad-group-name]+?\?-??.*");
        LLDirIterator iter1(".","))--@---bad-group-name2((?\?-??.*\\.txt");
        LLDirIterator iter2(".","__^v--x)Cuide d sua vida(x--v^__?\?-??.*");
    }

    template<> template<>
    void LLDirIteratorTest_t::test<1>()
    {
       test_chop_662();
    }

    static_assert(!std::is_copy_constructible_v<LLDirIterator> && !std::is_copy_assignable_v<LLDirIterator>,
                  "a copy of an LLDirIterator would delete its state twice");

    template<> template<>
    void LLDirIteratorTest_t::test<2>()
    {
        set_test_name("a glob with unbalanced braces finds nothing instead of crashing");
        LLDirIterator open_brace(".", "{a,b");
        LLDirIterator close_brace(".", "a}");
        std::string name;
        ensure("unterminated brace", !open_brace.next(name));
        ensure("closing brace without an opening one", !close_brace.next(name));
        ensure("the name stays empty", name.empty());
    }

    template<> template<>
    void LLDirIteratorTest_t::test<3>()
    {
        set_test_name("names come back as UTF-8, a glob of braces still works");
        LLUUID id;
        id.generate();
        const boost::filesystem::path folder = boost::filesystem::temp_directory_path() / ("lldiriterator_test_" + id.asString());
        const std::string dir = ll_fspath_to_utf8(folder);
        // removes the folder also when an ensure() throws
        struct Cleanup
        {
            const boost::filesystem::path& folder;
            ~Cleanup()
            {
                boost::system::error_code ec;
                boost::filesystem::remove_all(folder, ec);
            }
        } cleanup{ folder };
        LLFile::mkdir(dir);
        const std::string non_ascii = "caf\xC3\xA9_x.txt";
        for (const std::string& name : { non_ascii, std::string("plain.log"), std::string("other.dat") })
        {
            LLFILE* f = LLFile::fopen(dir + "/" + name, "wb");
            ensure("create " + name, f != nullptr);
            fclose(f);
        }

        std::vector<std::string> found;
        {
            LLDirIterator iter(dir, "*.{txt,log}");
            std::string name;
            while (iter.next(name))
            {
                found.push_back(name);
            }
        }
        std::sort(found.begin(), found.end());
        std::vector<std::string> expected{ non_ascii, "plain.log" };
        std::sort(expected.begin(), expected.end());

        ensure("the matching names, in UTF-8", found == expected);
    }

}
