// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file   lllegacyparse.h
 * @brief  Checked number readers for the legacy text formats (task inventory, permissions, sale info, notecards,
 *         landmarks).
 *
 * They replace sscanf's %d, %x and %f, which have undefined behaviour when an integer does not fit and follow the
 * C locale for reals. On well-formed input they read what sscanf read: leading white space is skipped, an optional
 * sign is accepted and the text after the number is ignored; %x also accepts a 0x prefix. A value that does not
 * fit, a negative hexadecimal value, a real that is not finite and text that does not start with a number are
 * refused, and the output is then left unchanged.
 */

#ifndef LL_LLLEGACYPARSE_H
#define LL_LLLEGACYPARSE_H

#include "stdtypes.h"

#include <charconv>
#include <cmath>
#include <string_view>

namespace LLLegacyParse
{

inline std::string_view skip_space(std::string_view text)
{
    const size_t start = text.find_first_not_of(" \t\n\v\f\r");
    return start == std::string_view::npos ? std::string_view() : text.substr(start);
}

// sscanf("%d"): a signed decimal number.
inline bool read_s32(std::string_view text, S32& value)
{
    text = skip_space(text);
    if (text.starts_with('+'))
    {
        text.remove_prefix(1);
        if (text.starts_with('-'))
        {
            return false;
        }
    }
    S32 parsed = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (error != std::errc())
    {
        return false;
    }
    value = parsed;
    return true;
}

// sscanf("%x") into an unsigned mask: a hexadecimal number, with or without a 0x prefix.
inline bool read_hex_u32(std::string_view text, U32& value)
{
    text = skip_space(text);
    if (text.starts_with('+'))
    {
        text.remove_prefix(1);
    }
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        text.remove_prefix(2);
    }
    U32 parsed = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), parsed, 16);
    if (error != std::errc())
    {
        return false;
    }
    value = parsed;
    return true;
}

// sscanf("%f") or ("%lf"): a finite decimal number, read the same way in every locale. On success, text is moved
// past the number, so several values can be read in a row.
template <typename T>
inline bool read_finite(std::string_view& text, T& value)
{
    std::string_view rest = skip_space(text);
    if (rest.starts_with('+'))
    {
        rest.remove_prefix(1);
        if (rest.starts_with('-'))
        {
            return false;
        }
    }
    T parsed{};
    const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), parsed);
    if (error != std::errc() || !std::isfinite(parsed))
    {
        return false;
    }
    rest.remove_prefix(end - rest.data());
    text = rest;
    value = parsed;
    return true;
}

} // namespace LLLegacyParse

#endif // LL_LLLEGACYPARSE_H
