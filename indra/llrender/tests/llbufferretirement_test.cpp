// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
// clang++ -std=c++20 -Wall -Wextra -Werror -I indra/llrender indra/llrender/tests/llbufferretirement_test.cpp
#include "llbufferretirement.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>

using namespace std::chrono_literals;
using Cache = LLBufferRetirement;
using Buffer = Cache::Buffer;

int main()
{
    Cache cache;
    Cache::Clock::time_point t{};
    auto now = [&] { return t; };
    std::vector<std::uint32_t> freed;
    auto release = [&](Buffer b) { freed.push_back(b.name); };
    std::uint8_t data{};
    Buffer hit{};
    cache.put({&data, 1, 16, false}, t);
    cache.put({&data, 2, 16, true}, t);
    cache.put({&data, 3, 16, false}, t);
    cache.put({&data, 4, 32, true}, t);
    assert(!cache.take(false, 32, hit));
    assert(cache.take(true, 16, hit) && hit.name == 2 && hit.data == &data);
    assert(cache.take(true, 32, hit) && hit.name == 4);
    assert(cache.bytes() == 32);
    t += 5s;
    cache.retire(now, release);
    assert(freed.empty());
    t += 1ns;
    cache.retire(now, [&](Buffer b) { release(b); t += 27ms; });
    assert(freed.size() == 1 && freed.back() == 1 && cache.bytes() == 16);
    assert(cache.take(false, 16, hit) && hit.name == 3);
    assert(cache.oldestAge(t) == 0s && cache.bytes() == 0);

    // Time alone must drain a cold cache, including a buffer larger than the cap.
    cache.put({&data, 5, Cache::byteLimit - 16, false}, t);
    cache.put({&data, 6, 32, true}, t);
    cache.put({&data, 7, Cache::byteLimit + 1, false}, t);
    t += 6s;
    cache.put({&data, 8, 32, true}, t);
    for (unsigned id = 5; id <= 7; ++id)
    {
        cache.retire(now, release);
        assert(freed.back() == id && freed.size() == id - 3);
    }
    cache.retire(now, release);
    assert(cache.bytes() == 32);
    cache.drain(release);
    assert(cache.bytes() == 0 && freed.back() == 8);
    cache.drain(release);
    assert(freed.size() == 5);

    // A flat chronological reference checks rehashes, mixed VBO and IBO
    // reuse, exact time boundaries, byte accounting and shutdown ownership.
    struct Expected { Buffer b; Cache::Clock::time_point returned; };
    std::list<Expected> model;
    std::mt19937 rng(82961);
    std::uint64_t bytes = 0;
    auto check = [&](Buffer actual) {
        assert(!model.empty() && actual.name == model.front().b.name);
        bytes -= model.front().b.size;
        model.pop_front();
    };
    for (std::uint32_t i = 1; i <= 50000; ++i)
    {
        t += 2ms;
        const auto size = static_cast<std::uint32_t>((rng() % 256 + 1) * 16);
        const bool index = (rng() & 1) != 0;
        if (rng() % 3)
        {
            Buffer b{&data, i, size, index};
            cache.put(b, t);
            model.push_back({b, t});
            bytes += size;
        }
        else
        {
            auto it = std::find_if(model.begin(), model.end(), [&](const Expected& row)
            {
                return row.b.size == size && row.b.index == index;
            });
            const bool found = cache.take(index, size, hit);
            assert(found == (it != model.end()));
            if (found)
            {
                assert(hit.name == it->b.name && hit.index == index && hit.size == size);
                model.erase(it);
                bytes -= size;
            }
        }
        if (i % 41 == 0)
        {
            auto before = t;
            unsigned count = 0;
            cache.retire(now, [&](Buffer b) {
                assert(before - model.front().returned > 5s);
                check(b);
                ++count;
                t += 100us;
            });
            assert(count <= 10);
            assert(count == 10 || model.empty() || before - model.front().returned <= 5s);
        }
        assert(cache.bytes() == bytes);
        assert(cache.oldestAge(t) == (model.empty() ? 0s : t - model.front().returned));
    }
    cache.drain(check);
    assert(model.empty() && !cache.bytes() && !bytes);
    std::puts("Buffer retirement checks passed");
}
