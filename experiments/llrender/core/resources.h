// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace render
{
// Opaque allocation identity, separate from the revision of its contents.
struct Handle
{
    std::uint64_t epoch{}, id{};
    bool operator==(const Handle&) const = default;
};

enum class Format { rgba8, rgba16f, rgba32f, depth32f, depth24 };
constexpr bool depthFormat(Format f) { return f==Format::depth32f || f==Format::depth24; }
struct Image
{
    std::uint32_t width, height;
    Format format;
    bool attachment = false;
    bool linear = false;
};

struct Upload
{
    Handle image;
    std::span<const float> texels; // tightly packed linear RGBA or scalar depth
};

struct Receipt
{
    std::uint64_t epoch{}, serial{};
};

struct ColorOutput
{
    bool accumulate = false;
    std::array<float,4> clear{};
};

struct Readback
{
    Receipt completion;
    Handle buffer;
};
} // namespace render
