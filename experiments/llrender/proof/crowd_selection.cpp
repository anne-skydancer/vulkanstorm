// SPDX-License-Identifier: GPL-3.0-or-later
// Test adapter. Read the actual sampler and shell topology without the viewer.
#define LLPROXY_GEOMETRY_FIXTURE
#include "llproxygeometry.h"

extern "C" __declspec(dllexport) unsigned selectShell(
    unsigned n, const float* positions, unsigned size, const unsigned* indices,
    std::uint16_t* selected, unsigned* triangles)
{
    using namespace llproxy;
    static_assert(Selection::points==14 && Selection::triangles==24 && Selection::maxPatches==4);
    Selection s;
    if (!s.build(size,n,[&](Index j,std::uint16_t& i,Point& p) {
        if (indices[j]>=n) return false;
        i=std::uint16_t(indices[j]);
        std::copy_n(positions+3*i,3,p.begin());
        return true;
    })) return 0;
    std::copy_n(s.ids.begin(),s.patches*Selection::points,selected);
    Indices out;
    for (unsigned j=0;j<s.patches;++j) Selection::shell(out,j*Selection::points);
    std::copy(out.begin(),out.end(),triangles);
    return s.patches;
}
