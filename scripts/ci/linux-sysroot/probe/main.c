// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
#include <math.h>
#include <stdio.h>

#if defined(_MSC_VER) && defined(__clang__)
__declspec(noinline) float separately_rounded(float a, float b, float c)
{
    return a * b + c;
}
#endif

int main(void)
{
#if defined(_MSC_VER) && defined(__clang__)
    // A fused multiply-add produces a nonzero result; separate rounding gives 0.
    volatile float a = 1.00000011920928955078125f;
    volatile float b = 0.999999940395355224609375f;
    volatile float c = -1.0f;
    if (separately_rounded(a, b, c) != 0.0f) return 1;
#endif
    printf("%f\n", sqrt(2.0));
    return 0;
}
