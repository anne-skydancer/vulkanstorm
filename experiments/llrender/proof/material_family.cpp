// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/material_family.h"
#include <iostream>

int main()
{
    using namespace render::material;
    for (unsigned i=0; i<32; ++i)
    {
        const auto p=decode(i);
        for (bool alphaPass : {false,true})
        {
            auto implicit=select(p.alpha,alphaPass,p.specular,p.normal,p.rigged);
            if (implicit.index != (!alphaPass && (i&3)==1 ? i-1 : i)) return 1;
            for (unsigned a=0; a<4; ++a)
                if (select(p.alpha,alphaPass,p.specular,p.normal,p.rigged,Alpha(a)).index
                    != ((i&~3u)|a)) return 2;
        }
        std::cout << p.index << ' ' << unsigned(p.alpha) << ' ' << p.specular << ' '
                  << p.normal << ' ' << p.rigged << ' ' << p.alphaFeature() << ' '
                  << p.ordered() << ' ' << p.masked() << '\n';
    }
    try { decode(32); return 3; } catch (const std::invalid_argument&) {}
    try { select(Alpha(4),false,false,false,false); return 4; } catch (const std::invalid_argument&) {}
}
