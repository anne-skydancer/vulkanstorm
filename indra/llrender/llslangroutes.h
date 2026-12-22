// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llslangroutes.inl"
#include <map>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace llslang
{
template<typename Entries>
inline const char* find(const Entries& entries, const std::string& file, int level)
{
    for (const auto& entry : entries)
        if (level >= entry.level && file == entry.original) return entry.generated;
    return nullptr;
}

// Shared objects are selected at the library's class, which can differ from
// the program's class. Keep one generated companion for each logical key,
// including the two shadow receiver modes and the display palette.
inline std::string libraryKey(const std::string& logical)
{
    return "@slang/" + logical;
}

template<typename Objects>
inline bool hasLibraries(const Objects& objects)
{
    const auto it = objects.lower_bound("@slang/");
    return it != objects.end() && it->first.compare(0, 7, "@slang/") == 0;
}

template<typename Objects>
inline void selectLibrary(const Objects& objects, std::string& logical)
{
    const auto it = objects.find(libraryKey(logical));
    if (it != objects.end()) logical = it->first;
}

// A transient helper failure can produce a valid program using a reference
// library. Keep that binary separate from a complete generated link. The
// key depends on names and stages, never on process-local GL object numbers.
template<typename Hash, typename Objects>
inline void hashLibraries(Hash& hash, const Objects& objects, char stage)
{
    hash.update(&stage, 1);
    for (auto it = objects.lower_bound("@slang/");
         it != objects.end() && it->first.compare(0, 7, "@slang/") == 0; ++it)
    {
        hash.update(it->first.c_str(), it->first.size() + 1);
    }
}

// Only forward the permutations that belong to this generated translation
// unit. In particular a motion surface renames main, but its collector must
// keep the real entry point. Never prepend a second shader version or the
// legacy injected texture body to a complete Slang output.
inline bool specialize(const std::string& filename,
                       const std::map<std::string, std::string>& defines,
                       std::vector<std::string>& lines, bool fragment = false)
{
    const std::string_view path(filename);
    std::string prologue;
    auto apply = [&](const char* key)
    {
        const auto it = defines.find(key);
        if (it != defines.end()) prologue += "#define " + it->first + " " + it->second + "\n";
    };
    if (path == "slang/world/atmosphericsFuncs.glsl")
    {
        prologue += fragment ? "#define FRAGMENT_SHADER 1\n" : "#define VERTEX_SHADER 1\n";
    }
    else if (path.find("slang/coverage/") == 0)
    {
        apply("STOCHASTIC_SHADOW_ALPHA");
        apply("IS_FULLBRIGHT");
    }
    else if (path.find("slang/extras/") == 0)
    {
        apply("HAS_NOISE");
        apply("HAS_EMISSIVE");
    }
    else if (path.find("slang/air/") == 0)
    {
        for (auto key : {"HAS_EMISSIVE", "TRANSPARENT_WATER", "HAS_SUN_SHADOW", "HAS_HDRI",
                         "CLOUDS_VOL_STILL", "SHORELINE_FADE"})
            apply(key);
    }
    else if (path.find("slang/unlit/") == 0 || path.find("slang/legacy_alpha/") == 0 ||
             path.find("slang/pbr_alpha/") == 0 || path.find("slang/material_blend/") == 0)
    {
        // A second link reuses the opacity surface under two aliases. Only
        // that surface is renamed. The motion collector owns its own main.
        for (auto key : {"IS_HUD", "IS_ALPHA", "HAS_ALPHA_MASK", "ALPHA_STOCHASTIC", "HAS_SUN_SHADOW",
                         "IS_AVATAR_SKIN", "FOR_IMPOSTOR", "HAS_NORMAL_MAP", "HAS_SPECULAR_MAP",
                         "DIFFUSE_ALPHA_MODE", "HAS_EMISSIVE", "main", "alpha_stochastic_mask"})
            apply(key);
    }
    else if (path.find("slang/aa/") == 0)
    {
        prologue += fragment ? "#define FRAGMENT_SHADER 1\n" : "#define VERTEX_SHADER 1\n";
        for (auto key : {"FXAA_QUALITY__PRESET", "SMAA_PRESET_LOW", "SMAA_PRESET_MEDIUM",
                         "SMAA_PRESET_HIGH", "SMAA_PRESET_ULTRA", "SMAA_PREDICATION",
                         "SMAA_REPROJECTION", "LEGACY_GAMMA"}) apply(key);
    }
    else if (path.find("slang/interface/") == 0)
    {
        for (auto key : {"HAS_SKIN", "HAS_ATTRIBUTE_TANGENT", "HAS_EMISSIVE", "UI_PROBE_DEBUG",
                         "TERRAIN_PAINT_PRECISION", "PROBE_FILTER_SAMPLES"}) apply(key);
    }
    else if (path.find("slang/geometry/") == 0)
    {
        for (auto key : {"HAS_SKIN", "HAS_NORMAL_MAP", "HAS_SPECULAR_MAP", "USE_INDEXED_TEX",
                         "USE_VERTEX_COLOR", "IS_AVATAR_SKIN", "IS_HUD", "main", "AVATAR_CLOTH",
                         "TERRAIN_PBR_DETAIL", "TERRAIN_PAINT_TYPE", "TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT",
                         "MULTI_UV", "UNLIT", "ALPHA_BLEND", "MAX_NODES_PER_GLTF_OBJECT",
                         "MAX_MATERIALS_PER_GLTF_OBJECT", "MAX_UBO_VEC4S", "HAS_HDRI"}) apply(key);
    }
    else if (path.find("slang/post/") == 0)
    {
        for (auto key : {"ALPHA_MOTION", "GAMMA_CORRECT", "LEGACY_GAMMA", "NO_POST", "HAS_NOISE",
                         "USE_LAST_EXPOSURE"})
            apply(key);
    }
    else if (path.find("slang/mesh/") == 0)
    {
        for (auto key : {"MESH_PULL", "HAS_SKIN", "HAS_NORMAL_MAP", "HAS_SPECULAR_MAP",
                         "GLTF_MASK", "TEXTURED", "MASKED", "EMISSIVE", "ALPHA_MOTION"})
            apply(key);
    }
    else return true;
    for (auto& line : lines)
    {
        if (line.find("#version") != 0) continue;
        if (line.substr(0, line.find_first_of("\r\n")) != "#version 460") return false;
        line += prologue;
        return true;
    }
    return false;
}
}
