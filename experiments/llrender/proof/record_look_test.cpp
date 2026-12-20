// SPDX-License-Identifier: GPL-3.0-or-later
// C++17. No GL context or viewer required.
#ifdef NDEBUG
#error Look comparison checks require assertions
#endif
#include "../../../indra/newview/render_extract/record_look_data.h"
#include <cassert>
#include <iostream>
#include <string>

namespace
{
using namespace render_extract::records;
unsigned edits{};

void check(const Look& before, const Look& after, const std::string& field)
{
    assert(before != after && !(after == before));
    const auto* forward = difference(before,after);
    const auto* reverse = difference(after,before);
    assert(forward && reverse && field == forward && field == reverse);
    const auto copy = after;
    assert(copy == after && !difference(copy,after));
    ++edits;
}

void cases()
{
    Look a;
    assert(a.pending());
    a.hasObject = a.hasFace = a.renderReady = true;
    assert(!a.pending());

#define EDIT(field,expression) do { Look b = a; b.expression; check(a,b,"look." #field); } while (false)
    EDIT(diffuse,diffuse[15] = 4);
    EDIT(resolved,resolved[2] = LookID{}); // absent vs present with null UUID
    EDIT(uv,uv[4] = -0.f);
    EDIT(colour,colour[3] = -0.f);
    EDIT(faceColour,faceColour[1] = -0.f);
    EDIT(glow,glow = -0.f);
    EDIT(bump,bump = 31);
    EDIT(shiny,shiny = 3);
    EDIT(fullbright,fullbright = 1);
    EDIT(texgen,texgen = 2);
    EDIT(mediaFlags,mediaFlags = 1);
    EDIT(selected,selected = true);
    EDIT(hasMedia,hasMedia = true);
    EDIT(alphaPool,alphaPool = true);
    EDIT(faceFullbright,faceFullbright = true);
    EDIT(colourOverride,colourOverride = true);
    EDIT(animationSource,animationSource = true);
    EDIT(animationMode,animationMode = 7);
    EDIT(animated,animated = true);
    EDIT(bakeThreshold,bakeThreshold = true);
    EDIT(drawThreshold,drawThreshold = true);
    EDIT(animation,animation.emplace());
    a.animation.emplace();
    for (unsigned i=0; i<16; ++i) EDIT(animation,animation.value()[i] = -0.f);
    EDIT(materialID,materialID[3] = 1);
    a.materialID[3] = 1;
    assert(a.pending());
    EDIT(material,material.emplace());
    a.material.emplace();
    assert(!a.pending());
    EDIT(material->normal,material->normal[7] = 4);
    EDIT(material->specular,material->specular[3] = 5);
    EDIT(material->normalUV,material->normalUV[1] = -0.f);
    EDIT(material->specularUV,material->specularUV[3] = -0.f);
    EDIT(material->specularColour,material->specularColour[2] = 7);
    EDIT(material->exponent,material->exponent = 100);
    EDIT(material->environment,material->environment = 10);
    EDIT(material->alphaMode,material->alphaMode = 3);
    EDIT(material->cutoff,material->cutoff = 127);
    EDIT(gltfID,gltfID[4] = 1);
    a.gltfID[4] = 1;
    assert(a.pending());
    EDIT(base,base.emplace());
    EDIT(overrides,overrides.emplace());
    EDIT(render,render.emplace());
    a.base.emplace();
    a.overrides.emplace();
    a.render.emplace();
    assert(!a.pending());
    a.base->fetching = true;
    assert(a.pending());
    a.base->fetching = false;
    EDIT(renderReady,renderReady = false);
    EDIT(materialPending,materialPending = true);
    EDIT(hasObject,hasObject = false);
    EDIT(hasFace,hasFace = false);
#undef EDIT

    for (auto layer : {&Look::base,&Look::overrides,&Look::render})
    {
        const std::string prefix = layer==&Look::base ? "look.base." :
                                   layer==&Look::render ? "look.render." : "look.overrides.";
#define EDIT(field,expression) do { Look b = a; (b.*layer)->expression; check(a,b,prefix+#field); } while (false)
        for (unsigned channel=0; channel<4; ++channel)
        {
            EDIT(textures,textures[channel][15] = 1);
            EDIT(resolved,resolved[channel] = LookID{});
            for (unsigned axis=0; axis<5; ++axis)
                EDIT(transforms[i],transforms[channel][axis] = -0.f);
        }
        EDIT(baseColour,baseColour[0] = -0.f);
        EDIT(emissive,emissive[2] = -0.f);
        EDIT(metallic,metallic = -0.f);
        EDIT(roughness,roughness = -0.f);
        EDIT(cutoff,cutoff = -0.f);
        EDIT(localTextureRevision,localTextureRevision = 1ull << 49);
        EDIT(alphaMode,alphaMode = 2);
        EDIT(doubleSided,doubleSided = true);
        EDIT(overrideDoubleSided,overrideDoubleSided = true);
        EDIT(overrideAlphaMode,overrideAlphaMode = true);
        EDIT(fetchedType,fetchedType = true);
        EDIT(fetching,fetching = true);
        EDIT(loaded,loaded = true);
#undef EDIT
    }

    // Same invalid source bits must be stable from sweep to sweep.
    const std::uint32_t nanA = 0x7fc00100, nanB = nanA+1;
    std::memcpy(&a.glow,&nanA,sizeof nanA);
    Look b = a;
    assert(a == b);
    std::memcpy(&b.glow,&nanB,sizeof nanB);
    check(a,b,"look.glow");
}
}

int main()
{
    cases();
    std::cout << "PASS " << edits << " look changes, material readiness and exact float comparisons\n";
}
