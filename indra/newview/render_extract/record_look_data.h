// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>

namespace render_extract::records
{
// Logical CPU records for the journal and its independent sweep. UUIDs stay
// local. A present texture with a null UUID differs from an absent binding.
using LookID = std::array<std::uint8_t,16>;
using LookUV = std::array<float,5>; // scale S/T, offset S/T, rotation
using LookTexture = std::optional<LookID>;

struct LookLegacy
{
    LookID normal{}, specular{};
    LookUV normalUV{}, specularUV{};
    std::array<std::uint8_t,4> specularColour{};
    std::uint8_t exponent{}, environment{}, alphaMode{}, cutoff{};
};

struct LookPbr
{
    // LLGLTFMaterial order (base colour, normal, ORM, emissive).
    std::array<LookID,4> textures{};
    std::array<LookTexture,4> resolved{};
    std::array<LookUV,4> transforms{};
    std::array<float,4> baseColour{};
    std::array<float,3> emissive{};
    float metallic{}, roughness{}, cutoff{};
    std::uint64_t localTextureRevision{};
    std::uint8_t alphaMode{};
    bool doubleSided{}, overrideDoubleSided{}, overrideAlphaMode{};
    bool fetchedType{}, fetching{}, loaded{};
};

struct Look
{
    LookID diffuse{}, materialID{}, gltfID{};
    std::array<LookTexture,3> resolved{}; // diffuse, normal, specular on the object
    LookUV uv{};
    std::array<float,4> colour{}, faceColour{};
    float glow{};
    std::uint8_t shiny{}, bump{}, fullbright{}, texgen{}, mediaFlags{};
    bool selected{}, materialPending{}, renderReady{};
    bool hasObject{}, hasFace{}, hasMedia{}, alphaPool{}, faceFullbright{}, colourOverride{};
    bool animationSource{}, animated{}, bakeThreshold{}, drawThreshold{};
    std::uint8_t animationMode{};
    std::optional<std::array<float,16>> animation;
    std::optional<LookLegacy> material;
    std::optional<LookPbr> base, overrides, render;

    // Missing renderer inputs are distinct from low texture residency.
    // A locally created material can be usable without a network fetch.
    bool pending() const noexcept
    {
        return !hasObject || !hasFace || materialPending || !renderReady ||
            (materialID != LookID{} && !material) ||
            (gltfID != LookID{} && !base) || (base && base->fetching) ||
            (render && render->fetching);
    }
};

namespace look_detail
{
// Compare only logical components. Even -0 and a changed NaN payload must
// be observable, while structure and optional storage padding never matter.
inline bool same(const float& a, const float& b) noexcept
{
    return std::memcmp(&a,&b,sizeof(float)) == 0;
}

template<std::size_t N>
bool same(const std::array<float,N>& a, const std::array<float,N>& b) noexcept
{
    return std::memcmp(a.data(),b.data(),N*sizeof(float)) == 0;
}

template<class T>
bool same(const T& a, const T& b) noexcept { return a == b; }

inline const char* pbrDifference(const std::optional<LookPbr>& lhs,
                                 const std::optional<LookPbr>& rhs, unsigned layer) noexcept
{
    const auto name = [layer](const char* base, const char* overrides, const char* render)
    { return layer == 0 ? base : layer == 1 ? overrides : render; };
    if (bool(lhs) != bool(rhs)) return name("look.base","look.overrides","look.render");
    if (!lhs) return nullptr;
    const auto& a = *lhs;
    const auto& b = *rhs;
#define LOOK_PBR_FIELD(field) if (!same(a.field,b.field)) \
    return name("look.base." #field, "look.overrides." #field, "look.render." #field)
    LOOK_PBR_FIELD(textures);
    LOOK_PBR_FIELD(resolved);
    for (unsigned i=0; i<a.transforms.size(); ++i)
        LOOK_PBR_FIELD(transforms[i]);
    LOOK_PBR_FIELD(baseColour);
    LOOK_PBR_FIELD(emissive);
    LOOK_PBR_FIELD(metallic);
    LOOK_PBR_FIELD(roughness);
    LOOK_PBR_FIELD(cutoff);
    LOOK_PBR_FIELD(localTextureRevision);
    LOOK_PBR_FIELD(alphaMode);
    LOOK_PBR_FIELD(doubleSided);
    LOOK_PBR_FIELD(overrideDoubleSided);
    LOOK_PBR_FIELD(overrideAlphaMode);
    LOOK_PBR_FIELD(fetchedType);
    LOOK_PBR_FIELD(fetching);
    LOOK_PBR_FIELD(loaded);
#undef LOOK_PBR_FIELD
    return nullptr;
}
}

inline const char* difference(const Look& a, const Look& b) noexcept
{
#define LOOK_FIELD(field) if (!look_detail::same(a.field,b.field)) return "look." #field
    LOOK_FIELD(diffuse);
    LOOK_FIELD(materialID);
    LOOK_FIELD(gltfID);
    LOOK_FIELD(resolved);
    LOOK_FIELD(uv);
    LOOK_FIELD(colour);
    LOOK_FIELD(glow);
    LOOK_FIELD(shiny);
    LOOK_FIELD(bump);
    LOOK_FIELD(fullbright);
    LOOK_FIELD(texgen);
    LOOK_FIELD(mediaFlags);
    LOOK_FIELD(selected);
    LOOK_FIELD(materialPending);
    LOOK_FIELD(renderReady);
    LOOK_FIELD(hasObject);
    LOOK_FIELD(hasFace);
    LOOK_FIELD(hasMedia);
    LOOK_FIELD(alphaPool);
    LOOK_FIELD(faceFullbright);
    LOOK_FIELD(colourOverride);
    LOOK_FIELD(faceColour);
    LOOK_FIELD(animationSource);
    LOOK_FIELD(animationMode);
    LOOK_FIELD(animated);
    LOOK_FIELD(bakeThreshold);
    LOOK_FIELD(drawThreshold);
    if (bool(a.animation) != bool(b.animation) ||
        (a.animation && !look_detail::same(*a.animation,*b.animation))) return "look.animation";
    if (bool(a.material) != bool(b.material)) return "look.material";
    if (a.material)
    {
        LOOK_FIELD(material->normal);
        LOOK_FIELD(material->specular);
        LOOK_FIELD(material->normalUV);
        LOOK_FIELD(material->specularUV);
        LOOK_FIELD(material->specularColour);
        LOOK_FIELD(material->exponent);
        LOOK_FIELD(material->environment);
        LOOK_FIELD(material->alphaMode);
        LOOK_FIELD(material->cutoff);
    }
#undef LOOK_FIELD
    if (auto name = look_detail::pbrDifference(a.base,b.base,0)) return name;
    if (auto name = look_detail::pbrDifference(a.overrides,b.overrides,1)) return name;
    return look_detail::pbrDifference(a.render,b.render,2);
}

inline bool operator==(const Look& a, const Look& b) noexcept { return !difference(a,b); }
inline bool operator!=(const Look& a, const Look& b) noexcept { return !(a==b); }
}
