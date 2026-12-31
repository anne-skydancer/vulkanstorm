// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
// clang++ -std=c++20 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/llgpurecommendation_test.cpp
#include "llgpurecommendation.h"
#include <cassert>
#include <cstdio>
#include <limits>
#include <initializer_list>

int main()
{
    using namespace LLGPURecommendation;
    auto rank = [](float rate, unsigned vram = 16303, bool modern = true,
                   bool apple = false, bool lowRAM = false, bool noProbe = false)
    {
        return classify(rate, 48.f, vram, modern, apple, lowRAM, noProbe);
    };
    for (float rate : {667.245f, 756.165f})
    {
        auto result = rank(rate);
        assert(result.gpuClass == 5 && preset(result, false) == 6);
        assert(preset(result, true) == 0);
    }
    assert(preset(rank(385.f, 12288), false) == 6);
    assert(preset(rank(385.f, 12287), false) == 5);
    assert(preset(rank(385.f, 16303, false), false) == 5);
    assert(preset(rank(385.f, 16303, true, true), false) == 3);
    assert(preset(rank(385.f, 16303, true, false, true), false) == 4);
    assert(preset(rank(385.f, 16303, true, false, false, true), false) == 0);
    for (float rate : {-1.f, 0.f, std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity()})
    {
        assert(preset(rank(rate), false) == 4);
        assert(rank(rate, 8192).gpuClass == 3);
        assert(rank(rate, 4096).gpuClass == 2);
        assert(rank(rate, 2048).gpuClass == 1);
        assert(rank(rate, 0).gpuClass == 0);
        assert(rank(rate, 16303, false).gpuClass == 0);
    }
    assert(rank(48).gpuClass == 1 && rank(96).gpuClass == 2);
    assert(rank(192).gpuClass == 3 && rank(384).gpuClass == 4);
    assert(preset({1, false}, false) == 1 && preset({-1, false}, false) == 0);
    assert(classify(65, 0, 16303, true, false, false, false).gpuClass == 2);
    std::puts("GPU recommendation checks passed");
}
