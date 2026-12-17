// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file llvolume_ref_test.cpp
 * @brief The reference half of the llvolume differential test: runs the corpus against the verbatim copy of
 *        vkstorm-release's llvolume in tests/llvolume_ref and writes the records to the file named by
 *        LLVOLUME_DIFF_REF_OUT. Run on its own (no variable), it does nothing: INTEGRATION_TEST_llvolume_diff starts it.
 */

#include "linden_common.h"
#include "../test/lltut.h"
#include "llvolume_diff_corpus.h"

namespace tut
{
    struct llvolume_ref_test
    {
    };

    typedef test_group<llvolume_ref_test> llvolume_ref_test_t;
    typedef llvolume_ref_test_t::object llvolume_ref_test_object_t;
    tut::llvolume_ref_test_t tut_llvolume_ref_test("LLVolumeDiffReference");

    template<> template<>
    void llvolume_ref_test_object_t::test<1>()
    {
        set_test_name("write the corpus records of the reference llvolume");
        const char* out = std::getenv("LLVOLUME_DIFF_REF_OUT");
        if (!out || !*out)
        {
            return;
        }
        llvolume_diff::Recs recs;
        llvolume_diff::run_corpus(recs);
        llvolume_diff::write_recs(out, recs);
        ensure("records written", !recs.empty());
    }
}
