/**
 * @file llfspath.h
 * @brief Conversion between the UTF-8 strings of the viewer and boost::filesystem::path.
 *
 * Every path string in the viewer is UTF-8. boost::filesystem reads a narrow std::string through the ANSI code page
 * on Windows, so a path with a non-ASCII character in it (a user name, for example) names another file or none at
 * all. These two functions are the one place that crosses the line: on Windows through UTF-16, elsewhere the bytes
 * are used as they are. A Windows name that is not valid UTF-16 does not survive the round trip (its broken character
 * becomes U+FFFD); code that will use such a file again keeps the path, not the string.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef LL_LLFSPATH_H
#define LL_LLFSPATH_H

#include <string>

#include <boost/filesystem/path.hpp>

#include "llstring.h"

// UTF-8 string to path. Never throws for a valid or invalid UTF-8 string.
inline boost::filesystem::path ll_utf8_to_fspath(const std::string& utf8)
{
#if LL_WINDOWS
    return ll_convert<std::wstring>(utf8);
#else
    return utf8;
#endif
}

// Path to UTF-8 string. path::string() would convert through the ANSI code page on Windows (and may throw for a
// character it cannot represent), so the wide string is converted instead.
inline std::string ll_fspath_to_utf8(const boost::filesystem::path& path)
{
#if LL_WINDOWS
    return ll_convert<std::string>(path.wstring());
#else
    return path.string();
#endif
}

#endif // LL_LLFSPATH_H
