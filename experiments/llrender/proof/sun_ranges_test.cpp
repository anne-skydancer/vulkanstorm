// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/sun_ranges.h"
#include "../../../indra/newview/render_extract/m5_sun_draw.h"
#include <iostream>
#include <stdexcept>

using render::sun::Span;
using render::sun::planRanges;

static void check(const char* label, const std::vector<Span>& faces,
                  const std::vector<std::size_t>& expected)
{
    if (planRanges(faces)!=expected) throw std::runtime_error(label);
}

class LLDrawInfo {};

int main()
{
    LLDrawInfo packet[65];
    render_extract::m5::SunClaims drawn;
    if (drawn.add(nullptr) || drawn.take(packet)) throw std::runtime_error("empty claims");
    for (unsigned j=0;j<64;++j)
        if (!drawn.add(packet+(63-j)%63)) throw std::runtime_error("early overflow");
    if (drawn.add(packet+64)) throw std::runtime_error("late overflow");
    drawn.seal();
    if (drawn.count!=63 || drawn.take(packet+64)) throw std::runtime_error("duplicate claims");
    for (unsigned j=0;j<63;++j)
    {
        const auto* p=packet+((j*11)%63);
        if (!drawn.take(p) || drawn.take(p)) throw std::runtime_error("claim consumed twice or lost");
    }
    if (drawn.consumed!=drawn.count) throw std::runtime_error("missing claims");
    int a{},b{},c{};
    check("empty",{},{});
    check("complete interleaved draws, one incomplete",
          {{&a,5,12,14,3},{&b,5,6,5,3},{&c,5,3,5,3},{&a,5,12,5,3},{&a,5,12,8,6}},
          {0,2,3,4});
    check("null",{{nullptr,2,3,2,3}},{});
    check("gap",{{&a,2,9,2,3},{&a,2,9,8,3}},{});
    check("missing prefix",{{&a,2,9,5,6}},{});
    check("overlap",{{&a,2,9,2,6},{&a,2,9,5,6}},{});
    check("duplicate",{{&a,2,3,2,3},{&a,2,3,2,3}},{});
    check("out of range",{{&a,2,3,2,6}},{});
    check("inconsistent offset",{{&a,2,6,2,3},{&a,5,6,5,3}},{});
    check("inconsistent count",{{&a,2,6,2,3},{&a,2,3,5,3}},{});
    check("zero draw",{{&a,2,0,2,0}},{});
    check("zero face",{{&a,2,3,2,3},{&a,2,3,5,0}},{});
    check("nontriangle draw",{{&a,2,4,2,4}},{});
    check("split triangle",{{&a,2,6,2,2},{&a,2,6,4,4}},{});
    check("overflow draw",{{&a,UINT_MAX-2,3,UINT_MAX-2,3}},{});
    check("overflow face",{{&a,UINT_MAX-3,3,UINT_MAX-3,6}},{});
    check("exact limit",{{&a,UINT_MAX-3,3,UINT_MAX-3,3}},{0});

    std::vector<Span> faces;
    std::vector<std::size_t> expected;
    for (unsigned i=0; i<64; ++i)
    {
        faces.push_back({&a,1,192,1+3*(63-i),3});
        expected.push_back(i);
    }
    check("full batch",faces,expected);
    faces.push_back({&b,1,3,1,3});
    check("oversized batch",faces,{});
    std::cout << "sun ranges PASS\n";
}
