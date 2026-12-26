// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Standalone checks of lluniformvaluecache.h (no viewer libraries):
//   g++ -std=c++20 -Wall -Wextra -Werror -I indra/llrender indra/llrender/tests/lluniformvaluecache_test.cpp
// A model of one program's uniform locations checks that the cache never skips an upload that would have changed
// the program, over random mixes of single and array writes.

#include "lluniformvaluecache.h"

#include <cstdio>
#include <cstdint>
#include <random>

namespace
{
    struct Vec4 { float mV[4]; };
    using Cache = LLUniformValueCache<Vec4>;

    int failures = 0;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

    void basics()
    {
        Cache c;
        const Vec4 a{ { 1, 2, 3, 4 } };
        const float two[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
        float other[8] = { 1, 2, 3, 4, 5, 6, 7, 9 };

        CHECK(!c.checkAndSet(-1, a));
        CHECK(!c.checkAndSetArray(-1, Cache::Kind::F4, 2, two, sizeof(two)));
        CHECK(c.checkAndSet(3, a));
        CHECK(!c.checkAndSet(3, a));

        CHECK(c.checkAndSetArray(3, Cache::Kind::F4, 2, two, sizeof(two)));
        CHECK(!c.checkAndSetArray(3, Cache::Kind::F4, 2, two, sizeof(two)));
        CHECK(c.checkAndSet(3, a)); // the array wrote over it
        CHECK(c.checkAndSetArray(3, Cache::Kind::F4, 2, two, sizeof(two))); // and the single value over the array
        CHECK(c.checkAndSetArray(3, Cache::Kind::F4, 2, other, sizeof(other)));
        CHECK(c.checkAndSetArray(3, Cache::Kind::F2, 4, other, sizeof(other))); // same bytes, another call

        // signed zero differs bit for bit
        float zero[4] = { 0.f, 0.f, 0.f, 0.f };
        CHECK(c.checkAndSetArray(5, Cache::Kind::F2, 2, zero, sizeof(zero)));
        zero[0] = -0.f;
        CHECK(c.checkAndSetArray(5, Cache::Kind::F2, 2, zero, sizeof(zero)));

        // too long to store: always uploaded, and what was stored is forgotten
        float big[20] = {};
        CHECK(c.checkAndSetArray(5, Cache::Kind::F4, 5, big, sizeof(big)));
        CHECK(c.checkAndSetArray(5, Cache::Kind::F4, 5, big, sizeof(big)));
        CHECK(c.checkAndSetArray(5, Cache::Kind::F2, 2, zero, sizeof(zero)));

        c.invalidate(5);
        CHECK(c.checkAndSetArray(5, Cache::Kind::F2, 2, zero, sizeof(zero)));
        c.clear(); // relink
        CHECK(c.checkAndSetArray(5, Cache::Kind::F2, 2, zero, sizeof(zero)));
        CHECK(c.checkAndSet(3, a));
    }

    // the program: one vec4 per element of the arrays that start at locations 0 and 8
    void model()
    {
        std::mt19937 rng(1);
        Cache c;
        float program[2][8][4] = {};
        const Cache::Kind kinds[] = { Cache::Kind::F1, Cache::Kind::F2, Cache::Kind::F3, Cache::Kind::F4,
                                      Cache::Kind::I1, Cache::Kind::I4, Cache::Kind::U4 };
        int skipped_single = 0;
        int skipped_array = 0;
        for (int i = 0; i < 200000; ++i)
        {
            const int which = rng() % 2;
            const unsigned count = 1 + rng() % 5;
            float data[5][4];
            for (auto& v : data)
                for (float& f : v) f = static_cast<float>(rng() % 16 == 0); // mostly zeros: repeats are common

            // an invalidated location may hold anything, so the cache must not skip the next upload there
            if (rng() % 50 == 0)
            {
                c.invalidate(which * 8);
                std::memset(program[which], 0xff, sizeof(program[which]));
            }

            bool upload;
            if (rng() % 1000 == 0)
            {
                c.clear();
                std::memset(program, 0, sizeof(program));
                continue;
            }
            if (count == 1)
            {
                upload = c.checkAndSet(which * 8, Vec4{ { data[0][0], data[0][1], data[0][2], data[0][3] } });
            }
            else
            {
                // mostly one kind, so that equal uploads through the same call still happen often
                const Cache::Kind kind = (rng() % 4 == 0) ? kinds[rng() % 7] : Cache::Kind::F4;
                upload = c.checkAndSetArray(which * 8, kind, count, data, count * sizeof(data[0]));
            }
            if (!upload)
            {
                CHECK(std::memcmp(program[which], data, count * sizeof(data[0])) == 0);
                if (failures) return;
                ++(count == 1 ? skipped_single : skipped_array);
            }
            else
            {
                std::memcpy(program[which], data, count * sizeof(data[0]));
            }
        }
        std::printf("skipped: %d single, %d array\n", skipped_single, skipped_array);
        CHECK(skipped_single > 0);
        CHECK(skipped_array > 0);
    }
}

int main()
{
    basics();
    model();
    std::printf(failures ? "FAILED\n" : "ok\n");
    return failures ? 1 : 0;
}
