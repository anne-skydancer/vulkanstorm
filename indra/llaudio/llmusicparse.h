// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Pure helpers of the parcel music player: URL label, playlists (.pls, .m3u, HLS detection), the ICY
// metadata block, text encoding, "Artist - Title" and the Icecast status candidates. No viewer
// dependency, no I/O: every function is covered by llmusic_parse_test.

#ifndef LL_MUSICPARSE_H
#define LL_MUSICPARSE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace llmusic
{

// The parcel music URL may carry a label after the first space ("http://host/x Station name")
std::string stripUrlLabel(const std::string& url);
bool isHttpUrl(const std::string& url);

// Lower case, without parameters ("Audio/MPEG; charset=x" -> "audio/mpeg")
std::string mediaType(const std::string& content_type);

// Audio: not a playlist (not None: X11 defines it as a macro, and newview includes this header)
enum class PlaylistKind { Audio, Pls, M3u, Hls };
// By the response's media type or the URL's extension; the body decides HLS (#EXT-X-)
PlaylistKind classifyPlaylist(const std::string& content_type, const std::string& url);
bool looksLikeHls(const std::string& body);
// A URL for the log: without user name and password, query and fragment
std::string loggableUrl(const std::string& url);
// The http and https entries in playlist order (.pls sorted by the FileN number)
std::vector<std::string> parsePlaylist(const std::string& body);

// ICY: the value of the icy-metaint header, 0 when absent or invalid
size_t parseIcyMetaInt(const std::string& value);
// The StreamTitle of a metadata block (trailing NULs allowed); false when the block has none
bool parseStreamTitle(const std::string& block, std::string& title);

bool isValidUtf8(const std::string& text);
std::string windows1252ToUtf8(const std::string& text);
// UTF-8 as it is, otherwise decoded as Windows-1252
std::string toUtf8(const std::string& text);
// Text of a tag as UTF-8 and at most 1024 bytes, cut at a character boundary
std::string tagText(const std::string& text);
// Split at the first " - "; without one the whole text is the title
void splitArtistTitle(const std::string& text, std::string& artist, std::string& title);

// The Icecast status documents to ask, most specific first, for a stream URL. The mount is the URL's path.
// A status URL that answered before is the only candidate.
std::vector<std::string> statusCandidates(const std::string& stream_url, const std::string& known_status_url,
                                          std::string& mount);

struct StatusSource
{
    std::string listenurl;
    std::string artist;
    std::string title;
};
// The source of icestats for the mount (the one whose listenurl ends with the mount; the only one when there
// is a single source); artist and title as published, "Artist - Title" split when the artist is empty.
bool pickStatusSource(const std::vector<StatusSource>& sources, const std::string& mount,
                      std::string& artist, std::string& title);

}

#endif // LL_MUSICPARSE_H
