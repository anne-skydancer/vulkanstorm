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
#include <version>

#if !defined(__cpp_lib_to_chars) || __cpp_lib_to_chars < 201611L
// libc++ before LLVM 20 has no floating-point std::from_chars.
#include <locale>
#include <sstream>
#include <string>
#endif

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

// sscanf("%u") into a U32, moving text past the number on success. A minus sign is refused, where sscanf wrapped it.
inline bool read_u32(std::string_view& text, U32& value)
{
    std::string_view rest = skip_space(text);
    if (rest.starts_with('+'))
    {
        rest.remove_prefix(1);
    }
    U32 parsed = 0;
    const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), parsed);
    if (error != std::errc())
    {
        return false;
    }
    rest.remove_prefix(end - rest.data());
    text = rest;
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
    size_t length = 0;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), parsed);
    if (error != std::errc())
    {
        return false;
    }
    length = end - rest.data();
#else
    // Find the same extent from_chars would take: [-]digits[.digits][e[+-]digits]. Anything else, including
    // inf and nan, is not a finite number.
    const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
    size_t i = rest.starts_with('-') ? 1 : 0;
    const size_t int_start = i;
    while (i < rest.size() && is_digit(rest[i]))
    {
        ++i;
    }
    size_t mantissa_digits = i - int_start;
    if (i < rest.size() && rest[i] == '.')
    {
        const size_t fraction_start = ++i;
        while (i < rest.size() && is_digit(rest[i]))
        {
            ++i;
        }
        mantissa_digits += i - fraction_start;
    }
    if (mantissa_digits == 0)
    {
        return false;
    }
    if (i < rest.size() && (rest[i] == 'e' || rest[i] == 'E'))
    {
        size_t j = i + 1;
        if (j < rest.size() && (rest[j] == '+' || rest[j] == '-'))
        {
            ++j;
        }
        if (j < rest.size() && is_digit(rest[j]))
        {
            while (j < rest.size() && is_digit(rest[j]))
            {
                ++j;
            }
            i = j;
        }
    }
    std::istringstream token{std::string(rest.substr(0, i))};
    token.imbue(std::locale::classic());
    token >> parsed;
    if (token.fail())
    {
        return false;
    }
    length = i;
#endif
    if (!std::isfinite(parsed))
    {
        return false;
    }
    rest.remove_prefix(length);
    text = rest;
    value = parsed;
    return true;
}

} // namespace LLLegacyParse

#endif // LL_LLLEGACYPARSE_H
