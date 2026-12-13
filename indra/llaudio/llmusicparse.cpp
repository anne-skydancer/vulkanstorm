// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "llmusicparse.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace llmusic
{

namespace
{

std::string lower(std::string text)
{
    for (char& c : text)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string trim(const std::string& text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && isSpace(text[begin]))
    {
        ++begin;
    }
    while (end > begin && isSpace(text[end - 1]))
    {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool endsWith(const std::string& text, const std::string& suffix)
{
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// The path of a URL without query and fragment, lower case
std::string lowerPath(const std::string& url)
{
    size_t scheme_end = url.find("://");
    size_t path_start = url.find('/', scheme_end == std::string::npos ? 0 : scheme_end + 3);
    if (path_start == std::string::npos)
    {
        return std::string();
    }
    size_t path_end = url.find_first_of("?#", path_start);
    return lower(url.substr(path_start, path_end == std::string::npos ? std::string::npos : path_end - path_start));
}

}

std::string stripUrlLabel(const std::string& url)
{
    std::string trimmed = trim(url);
    size_t space = trimmed.find(' ');
    if (space != std::string::npos)
    {
        trimmed.resize(space);
    }
    return trimmed;
}

bool isHttpUrl(const std::string& url)
{
    const std::string head = lower(url.substr(0, 8));
    if (head.compare(0, 7, "http://") == 0)
    {
        return url.size() > 7;
    }
    return head == "https://" && url.size() > 8;
}

std::string mediaType(const std::string& content_type)
{
    size_t semicolon = content_type.find(';');
    return lower(trim(content_type.substr(0, semicolon)));
}

PlaylistKind classifyPlaylist(const std::string& content_type, const std::string& url)
{
    const std::string type = mediaType(content_type);
    if (type == "audio/x-scpls" || type == "audio/scpls" || type == "application/pls")
    {
        return PlaylistKind::Pls;
    }
    if (type == "audio/x-mpegurl" || type == "audio/mpegurl")
    {
        return PlaylistKind::M3u;
    }
    if (type == "application/vnd.apple.mpegurl" || type == "application/x-mpegurl")
    {
        return PlaylistKind::Hls;
    }
    // An audio type is audio, whatever the URL ends with
    if (type.compare(0, 6, "audio/") == 0 || type == "application/ogg")
    {
        return PlaylistKind::Audio;
    }
    const std::string path = lowerPath(url);
    if (endsWith(path, ".pls"))
    {
        return PlaylistKind::Pls;
    }
    if (endsWith(path, ".m3u"))
    {
        return PlaylistKind::M3u;
    }
    if (endsWith(path, ".m3u8"))
    {
        return PlaylistKind::Hls;
    }
    return PlaylistKind::Audio;
}

bool looksLikeHls(const std::string& body)
{
    return body.find("#EXT-X-") != std::string::npos;
}

std::vector<std::string> parsePlaylist(const std::string& body)
{
    const size_t MAX_ENTRIES = 256;
    std::vector<std::string> lines;
    size_t pos = 0;
    // A UTF-8 byte order mark
    if (body.compare(0, 3, "\xEF\xBB\xBF") == 0)
    {
        pos = 3;
    }
    while (pos <= body.size() && lines.size() < 4096)
    {
        size_t end = body.find('\n', pos);
        if (end == std::string::npos)
        {
            end = body.size();
        }
        lines.push_back(trim(body.substr(pos, end - pos)));
        pos = end + 1;
    }

    bool pls = false;
    for (const std::string& line : lines)
    {
        if (lower(line) == "[playlist]")
        {
            pls = true;
            break;
        }
    }

    std::vector<std::pair<long, std::string>> entries;
    for (const std::string& line : lines)
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::string url;
        long number = 0;
        if (pls)
        {
            size_t equals = line.find('=');
            if (equals == std::string::npos)
            {
                continue;
            }
            const std::string key = lower(trim(line.substr(0, equals)));
            if (key.compare(0, 4, "file") != 0 || key.size() == 4 ||
                key.find_first_not_of("0123456789", 4) != std::string::npos)
            {
                continue;
            }
            number = std::strtol(key.c_str() + 4, nullptr, 10);
            url = trim(line.substr(equals + 1));
        }
        else
        {
            url = line;
        }
        if (isHttpUrl(url) && entries.size() < MAX_ENTRIES)
        {
            entries.emplace_back(number, url);
        }
    }
    if (pls)
    {
        std::stable_sort(entries.begin(), entries.end(),
                         [](const std::pair<long, std::string>& a, const std::pair<long, std::string>& b)
                         { return a.first < b.first; });
    }
    std::vector<std::string> urls;
    for (const auto& entry : entries)
    {
        urls.push_back(entry.second);
    }
    return urls;
}

size_t parseIcyMetaInt(const std::string& value)
{
    const std::string text = trim(value);
    if (text.empty() || text.size() > 7 || text.find_first_not_of("0123456789") != std::string::npos)
    {
        return 0;
    }
    const size_t number = static_cast<size_t>(std::strtoul(text.c_str(), nullptr, 10));
    return number <= (1u << 20) ? number : 0;
}

bool parseStreamTitle(const std::string& block, std::string& title)
{
    std::string text = block;
    while (!text.empty() && text.back() == '\0')
    {
        text.pop_back();
    }
    static const std::string KEY = "StreamTitle='";
    size_t begin = text.find(KEY);
    if (begin == std::string::npos)
    {
        return false;
    }
    begin += KEY.size();
    size_t end = text.find("';", begin);
    if (end == std::string::npos)
    {
        end = text.size();
        if (end > begin && text[end - 1] == '\'')
        {
            --end;
        }
    }
    title = text.substr(begin, end - begin);
    return true;
}

bool isValidUtf8(const std::string& text)
{
    const size_t size = text.size();
    size_t i = 0;
    while (i < size)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        size_t extra = 0;
        unsigned int code = 0;
        unsigned int minimum = 0;
        if (c < 0x80)
        {
            ++i;
            continue;
        }
        else if (c >= 0xC2 && c <= 0xDF)
        {
            extra = 1;
            code = c & 0x1F;
            minimum = 0x80;
        }
        else if (c >= 0xE0 && c <= 0xEF)
        {
            extra = 2;
            code = c & 0x0F;
            minimum = 0x800;
        }
        else if (c >= 0xF0 && c <= 0xF4)
        {
            extra = 3;
            code = c & 0x07;
            minimum = 0x10000;
        }
        else
        {
            return false;
        }
        if (i + extra >= size)
        {
            return false;
        }
        for (size_t k = 1; k <= extra; ++k)
        {
            const unsigned char next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80)
            {
                return false;
            }
            code = (code << 6) | (next & 0x3F);
        }
        if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
        {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

namespace
{

void appendUtf8(std::string& out, unsigned int code)
{
    if (code < 0x80)
    {
        out += static_cast<char>(code);
    }
    else if (code < 0x800)
    {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

}

std::string windows1252ToUtf8(const std::string& text)
{
    // 0x80 to 0x9F; the five undefined bytes keep their C1 control code point
    static const unsigned int HIGH[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
        0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
    std::string out;
    out.reserve(text.size() + text.size() / 4);
    for (char ch : text)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        appendUtf8(out, (c >= 0x80 && c <= 0x9F) ? HIGH[c - 0x80] : c);
    }
    return out;
}

std::string toUtf8(const std::string& text)
{
    return isValidUtf8(text) ? text : windows1252ToUtf8(text);
}

std::string loggableUrl(const std::string& url)
{
    std::string result = url.substr(0, url.find_first_of("?#"));
    const size_t scheme = result.find("://");
    const size_t authority = scheme == std::string::npos ? 0 : scheme + 3;
    const size_t end = result.find('/', authority);
    const size_t at = result.rfind('@', end == std::string::npos ? std::string::npos : end);
    if (at != std::string::npos && at >= authority)
    {
        result.erase(authority, at + 1 - authority);
    }
    return result;
}

std::string tagText(const std::string& text)
{
    const size_t LIMIT = 1024;
    std::string result = toUtf8(text);
    if (result.size() > LIMIT)
    {
        size_t cut = LIMIT;
        while (cut > 0 && (static_cast<unsigned char>(result[cut]) & 0xC0) == 0x80)
        {
            --cut; // not in the middle of a character
        }
        result.resize(cut);
    }
    return result;
}

void splitArtistTitle(const std::string& text, std::string& artist, std::string& title)
{
    const size_t separator = text.find(" - ");
    if (separator != std::string::npos)
    {
        artist = text.substr(0, separator);
        title = text.substr(separator + 3);
    }
    else
    {
        artist.clear();
        title = text;
    }
}

std::vector<std::string> statusCandidates(const std::string& stream_url, const std::string& known_status_url,
                                          std::string& mount)
{
    mount.clear();
    std::vector<std::string> candidates;
    const size_t scheme_end = stream_url.find("://");
    if (scheme_end == std::string::npos)
    {
        return candidates;
    }
    const size_t path_start = stream_url.find('/', scheme_end + 3);
    std::string base;
    if (path_start == std::string::npos)
    {
        base = stream_url.substr(0, stream_url.find_first_of("?#"));
    }
    else
    {
        base = stream_url.substr(0, path_start);
        const size_t path_end = stream_url.find_first_of("?#", path_start);
        mount = stream_url.substr(path_start, path_end == std::string::npos ? std::string::npos : path_end - path_start);
    }

    if (!known_status_url.empty())
    {
        // A previous poll found the endpoint; keep using it
        candidates.push_back(known_status_url);
        return candidates;
    }

    // The status document sits at the Icecast root, which reverse proxies mount at a subpath rather than the
    // server root. Walk the mount path upward, most specific first:
    // /listen/station/radio.ogg -> /listen/station/status-json.xsl, /listen/status-json.xsl, /status-json.xsl
    std::string path = mount;
    while (true)
    {
        const size_t last_slash = path.rfind('/');
        if (last_slash == std::string::npos)
        {
            break;
        }
        path = path.substr(0, last_slash);
        candidates.push_back(base + path + "/status-json.xsl");
        if (path.empty())
        {
            break;
        }
    }
    if (candidates.empty())
    {
        candidates.push_back(base + "/status-json.xsl");
    }
    return candidates;
}

bool pickStatusSource(const std::vector<StatusSource>& sources, const std::string& mount,
                      std::string& artist, std::string& title)
{
    const StatusSource* source = nullptr;
    for (const StatusSource& candidate : sources)
    {
        if (!mount.empty() && endsWith(candidate.listenurl, mount))
        {
            source = &candidate;
            break;
        }
    }
    if (!source && sources.size() == 1)
    {
        source = &sources[0];
    }
    if (!source)
    {
        return false;
    }
    artist = source->artist;
    title = source->title;
    // Some servers publish a combined "Artist - Title" string
    if (artist.empty() && title.find(" - ") != std::string::npos)
    {
        const std::string combined = title;
        splitArtistTitle(combined, artist, title);
    }
    return true;
}

}
