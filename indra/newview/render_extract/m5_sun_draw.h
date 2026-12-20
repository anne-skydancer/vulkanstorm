// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <functional>

class LLDrawInfo;
class LLCullResult;

namespace render_extract::m5
{
// Stack-owned for one non-rigged shadow loop. Publish only after MDI.
// One draw can cover several accepted faces. Consume it once even if
// another pass references the same LLDrawInfo.
struct SunClaims
{
    std::array<const LLDrawInfo*,64> draws;
    unsigned count=0, consumed=0;
    bool add(const LLDrawInfo* draw)
    {
        if (!draw || count==draws.size()) return false;
        draws[count++]=draw;
        return true;
    }
    void seal()
    {
        auto first=draws.begin(), last=first+count;
        std::sort(first,last,std::less<const LLDrawInfo*>{});
        count=unsigned(std::unique(first,last)-first);
    }
    bool take(const LLDrawInfo* draw)
    {
        if (consumed==count || !draw) return false;
        auto first=draws.begin()+consumed, last=draws.begin()+count;
        auto it=std::lower_bound(first,last,draw,std::less<const LLDrawInfo*>{});
        if (it==last || *it!=draw) return false;
        std::move_backward(first,it,it+1);
        ++consumed;
        return true;
    }
};

void drawSun(SunClaims& claims, LLCullResult& result, const unsigned* passes, unsigned count,
             unsigned cascade, unsigned width, unsigned height, const float* view, const float* projection);
void finishSun(const SunClaims& claims);
}
