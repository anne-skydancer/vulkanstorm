// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file llvolume_diff_test.cpp
 * @brief Differential test: llvolume.cpp/.h of the tree against vkstorm-release's (Firestorm 7.2.5 plus the five mesh
 *        security fixes), bit for bit.
 *
 * The corpus (llvolume_diff_corpus.h) runs here, against the tree's llvolume, and in INTEGRATION_TEST_llvolume_ref,
 * against the verbatim release copy in tests/llvolume_ref. Every output is compared as an MD5 per field. The only
 * allowed differences are the named bug fixes (the blank lines of the legacy shape import; the empty vectors of
 * cacheOptimize and remap, and a missing value in the legacy import, which the reference reads as undefined
 * behaviour and which therefore run here alone, in test 2).
 */

#include "linden_common.h"
#include "../test/lltut.h"
#include "llvolume_diff_corpus.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <set>

#ifndef LL_VOLUME_REF_EXE
#error "LL_VOLUME_REF_EXE is set by indra/llmath/CMakeLists.txt"
#endif

namespace tut
{
    using namespace llvolume_diff;

    struct llvolume_diff_test
    {
        static void set_env(const char* name, const char* value)
        {
#if LL_WINDOWS
            _putenv_s(name, value);
#else
            setenv(name, value, 1);
#endif
        }

        static std::set<std::string> field_names(const std::string& line)
        {
            std::set<std::string> names;
            size_t pos = 0;
            while (pos < line.size())
            {
                size_t end = line.find('\t', pos);
                if (end == std::string::npos) { end = line.size(); }
                const std::string item = line.substr(pos, end - pos);
                names.insert(item);
                pos = end + 1;
            }
            return names;
        }

        // "field=md5" items that are in one line and not in the other
        static std::string diff_fields(const std::string& a, const std::string& b)
        {
            const std::set<std::string> fa = field_names(a), fb = field_names(b);
            std::string out;
            for (const std::string& f : fa)
            {
                if (!fb.count(f)) { out += " " + f.substr(0, f.find('=')); }
            }
            for (const std::string& f : fb)
            {
                if (!fa.count(f) && out.find(" " + f.substr(0, f.find('='))) == std::string::npos)
                {
                    out += " " + f.substr(0, f.find('='));
                }
            }
            return out;
        }

        static bool is_named_fix(const std::string& name)
        {
            return name.compare(0, 10, "fix/blank/") == 0;
        }
    };

    typedef test_group<llvolume_diff_test> llvolume_diff_test_t;
    typedef llvolume_diff_test_t::object llvolume_diff_test_object_t;
    tut::llvolume_diff_test_t tut_llvolume_diff_test("LLVolumeDiff");

    template<> template<>
    void llvolume_diff_test_object_t::test<1>()
    {
        set_test_name("every corpus case is bit for bit the same as in vkstorm-release's llvolume");

        Recs recs;
        std::vector<std::pair<std::string, std::string>> blank_pairs;
        run_corpus(recs, &blank_pairs);
        const std::map<std::string, std::string> mine = to_map(recs);
        ensure("corpus size", mine.size() > 5000);

        // the reference, in its own program
        const std::filesystem::path ref = LL_VOLUME_REF_EXE;   // from CMake: the INTEGRATION_TEST_llvolume_ref target
        ensure("reference program exists: " + ref.string(), std::filesystem::exists(ref));

        const std::string out_path = temp_dir() + "/llvolume_diff_reference.out";
        const std::string log_path = temp_dir() + "/llvolume_diff_reference.log";
        std::filesystem::remove(out_path);
        set_env("LLVOLUME_DIFF_REF_OUT", out_path.c_str());
#if LL_WINDOWS
        const std::string cmd = "\"\"" + ref.string() + "\" > \"" + log_path + "\" 2>&1\"";   // cmd /c drops the outer pair
#else
        const std::string cmd = "\"" + ref.string() + "\" > \"" + log_path + "\" 2>&1";
#endif
        const int rc = std::system(cmd.c_str());
        std::string log;
        {
            std::ifstream in(log_path, std::ios::binary);
            std::stringstream buf;
            buf << in.rdbuf();
            log = buf.str();
        }
        ensure("reference program ran (exit " + std::to_string(rc) + "):\n" + log.substr(log.size() > 4000 ? log.size() - 4000 : 0), rc == 0);
        const std::map<std::string, std::string> theirs = read_recs(out_path);

        size_t compared = 0, fields = 0, named_fix_differs = 0;
        std::string failures;
        size_t failure_count = 0;
        for (const auto& [name, line] : mine)
        {
            auto it = theirs.find(name);
            if (it == theirs.end())
            {
                ++failure_count;
                if (failure_count <= 20) { failures += "\n  missing in the reference: " + name; }
                continue;
            }
            ++compared;
            fields += field_names(line).size();
            if (it->second != line)
            {
                if (is_named_fix(name))
                {
                    ++named_fix_differs;
                    continue;
                }
                ++failure_count;
                if (failure_count <= 20) { failures += "\n  differs: " + name + ":" + diff_fields(line, it->second); }
            }
        }
        for (const auto& [name, line] : theirs)
        {
            if (!mine.count(name))
            {
                ++failure_count;
                if (failure_count <= 20) { failures += "\n  missing in the tree: " + name; }
            }
        }
        std::cout << "llvolume_diff: " << compared << " cases, " << fields << " fields compared with the reference; "
                  << (blank_pairs.size()) << " blank-line cases (the named fix), " << named_fix_differs
                  << " of them differ from the reference; " << failure_count << " other differences" << std::endl;
        ensure("the reference ran the release code: the named fix differs there", named_fix_differs > 0);
        ensure("corpus expectations:" + [] { std::string all; for (const std::string& p : problems()) { all += "\n  " + p; } return all; }(),
               problems().empty());
        ensure("no difference outside the named bug fixes (" + std::to_string(failure_count) + "):" + failures, failure_count == 0);

        // the named fix: a blank line changes nothing in the tree
        for (const auto& [blank, plain] : blank_pairs)
        {
            ensure("blank lines do not change the import: " + blank, mine.at(blank) == mine.at(plain));
        }
        // keep the log of a passing run short
        std::filesystem::remove(log_path);
        std::filesystem::remove(out_path);
    }

    template<> template<>
    void llvolume_diff_test_object_t::test<2>()
    {
        set_test_name("named fixes: a face without vertices, a keyword without value");

        // cacheOptimize and remap took &vector[0] of empty vectors (undefined behaviour in the release text)
        {
            LLVolumeFace face;
            face.remap();
            ensure_equals("remap: no vertices", face.mNumVertices, 0);
            ensure_equals("remap: no indices", face.mNumIndices, 0);
        }
        {
            LLVolumeFace face;
            face.cacheOptimize(false);
            ensure_equals("cacheOptimize: no vertices", face.mNumVertices, 0);
            ensure_equals("cacheOptimize: no indices", face.mNumIndices, 0);
        }

        // a keyword without value leaves the parameter alone (the release text applied a stale or uninitialised value)
        {
            LLVolumeParams p = make_params(LL_PCODE_PROFILE_SQUARE, LL_PCODE_HOLE_SAME, LL_PCODE_PATH_LINE, shape_sets()[1]);
            std::ostringstream s;
            p.exportLegacyStream(s);
            std::string text = s.str();
            const std::string key = "\t\t\tend\t";
            const size_t at = text.rfind(key);   // the profile's end line, after the path's
            ensure("export has the end line", at != std::string::npos);
            text.erase(at + key.size() - 1, text.find('\n', at) - (at + key.size() - 1));
            ensure("keyword left bare", text.find("\t\t\tend\n") != std::string::npos);

            LLVolumeParams q;
            std::istringstream in(text);
            q.importLegacyStream(in);
            ensure_equals("begin read", q.getBeginS(), p.getBeginS());
            ensure_equals("end kept at its default", q.getEndS(), 1.f);
        }
        // a stream of blank lines only, and an empty stream, import nothing
        for (const char* text : { "\n\n\n", "   \n\t\n", "" })
        {
            LLVolumeParams q;
            std::istringstream in(text);
            q.importLegacyStream(in);
            ensure("defaults kept", q == LLVolumeParams());
        }
    }

    template<> template<>
    void llvolume_diff_test_object_t::test<3>()
    {
        set_test_name("named fix: a short Weights blob leaves no unwritten weights");

        // 3 vertices, the blob has the first one only: the others take the loop's fallback (first joint, 0.999)
        for (const LLSD::Binary& blob : { LLSD::Binary({ 1, 0x00, 0x80, 0xff }), LLSD::Binary({ 1, 0x00, 0x80 }), LLSD::Binary() })
        {
            Lcg rng(1u);
            LLSD f = mesh_face(rng, 3, true, true, 0, 0, 3);
            f["Weights"] = blob;
            LLSD mdl = LLSD::emptyArray();
            mdl.append(f);
            std::string z = zip_llsd(mdl);
            LLVolumeParams params;
            LLPointer<LLVolume> v = new LLVolume(params, 1.f);
            ensure("unpacked", v->unpackVolumeFaces(reinterpret_cast<U8*>(z.data()), static_cast<S32>(z.size())));
            const LLVolumeFace& face = v->getVolumeFace(0);
            ensure("weights allocated", face.mWeights != nullptr);
            for (S32 i = weights_reached(blob, 3); i < 3; ++i)
            {
                const F32* w = face.mWeights[i].getF32ptr();
                ensure_equals("fallback weight", w[0], 0.999f);
                ensure_equals("fallback y", w[1], 0.f);
                ensure_equals("fallback z", w[2], 0.f);
                ensure_equals("fallback w", w[3], 0.f);
            }
        }
    }
}
