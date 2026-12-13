// The pure helpers of the music player: URL label, playlists, ICY, text encoding, split, status.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "../test/lltut.h"

#include <string>
#include <vector>

#include "../llmusicparse.h"

using namespace llmusic;

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        tut::fail(message);
    }
}

static bool same(const std::vector<std::string>& a, const std::vector<std::string>& b)
{
    return a == b;
}

namespace tut
{
    struct music_parse_test
    {
    };
    typedef test_group<music_parse_test> music_parse_group_t;
    typedef music_parse_group_t::object music_parse_object_t;
    tut::music_parse_group_t music_parse_instance("llmusicparse");

    template<> template<>
    void music_parse_object_t::test<1>()
    {
        // The label after the first space is not part of the URL
        require(stripUrlLabel("http://host/x.mp3") == "http://host/x.mp3", "plain");
        require(stripUrlLabel("  http://host/x.mp3 My Station  ") == "http://host/x.mp3", "label dropped");
        require(stripUrlLabel("http://host/x.mp3\tlabel") == "http://host/x.mp3\tlabel", "only a space ends the URL");
        require(stripUrlLabel("") == "", "empty");
        require(isHttpUrl("http://a") && isHttpUrl("HTTPS://a/b") && !isHttpUrl("ftp://a") && !isHttpUrl("http://") &&
                    !isHttpUrl("https://") && !isHttpUrl("mms://a") && !isHttpUrl(""),
                "http and https only");
        require(mediaType("Audio/MPEG; charset=utf-8") == "audio/mpeg", "media type");
        require(mediaType("  audio/x-scpls ") == "audio/x-scpls", "media type trimmed");
    }

    template<> template<>
    void music_parse_object_t::test<2>()
    {
        // What a response is: by its type first, then by the extension
        require(classifyPlaylist("audio/x-scpls", "http://h/a") == PlaylistKind::Pls, "pls type");
        require(classifyPlaylist("audio/x-mpegurl; charset=x", "http://h/a") == PlaylistKind::M3u, "m3u type");
        require(classifyPlaylist("audio/mpegurl", "http://h/a") == PlaylistKind::M3u, "m3u type 2");
        require(classifyPlaylist("application/vnd.apple.mpegurl", "http://h/a") == PlaylistKind::Hls, "hls type");
        require(classifyPlaylist("application/x-mpegURL", "http://h/a") == PlaylistKind::Hls, "hls type 2");
        require(classifyPlaylist("text/plain", "http://h/listen.pls?x=1") == PlaylistKind::Pls, "pls extension");
        require(classifyPlaylist("application/octet-stream", "http://h/Listen.M3U") == PlaylistKind::M3u, "m3u extension");
        require(classifyPlaylist("", "http://h/live.m3u8") == PlaylistKind::Hls, "m3u8 is hls");
        require(classifyPlaylist("audio/mpeg", "http://h/x.pls") == PlaylistKind::Audio, "an audio type is audio");
        require(classifyPlaylist("application/ogg", "http://h/x.m3u") == PlaylistKind::Audio, "ogg is audio");
        require(classifyPlaylist("audio/mpeg", "http://h/stream") == PlaylistKind::Audio, "stream");
        require(classifyPlaylist("", "http://h:8000") == PlaylistKind::Audio, "no path");
        require(looksLikeHls("#EXTM3U\n#EXT-X-VERSION:3\nseg.ts") && !looksLikeHls("#EXTM3U\nhttp://h/a"), "hls tags");
    }

    template<> template<>
    void music_parse_object_t::test<3>()
    {
        const std::vector<std::string> expect = {"http://a:8000/x", "https://b/y"};
        require(same(parsePlaylist("[playlist]\nNumberOfEntries=2\nFile1=http://a:8000/x\nTitle1=A\nFile2=https://b/y\nLength2=-1\nVersion=2\n"),
                     expect),
                "pls");
        require(same(parsePlaylist("\xEF\xBB\xBF[PlayList]\r\nfile2=https://b/y\r\nFILE1=http://a:8000/x\r\n"), expect),
                "pls: BOM, case, CRLF and the order of the numbers");
        require(same(parsePlaylist("[playlist]\nFile1=ftp://a/x\nFile2=http://c/z\nFileX=http://d/q\n"),
                     std::vector<std::string>{"http://c/z"}),
                "pls: only http and https entries of a FileN key");
        require(same(parsePlaylist("#EXTM3U\n#EXTINF:-1,Station\nhttp://a:8000/x\n\n  https://b/y  \nrelative/path.mp3\nmms://c/d\n"), expect),
                "m3u");
        require(parsePlaylist("").empty() && parsePlaylist("[playlist]\nNumberOfEntries=0\n").empty() &&
                    parsePlaylist("#EXTM3U\n").empty(),
                "no entries");
        // A hostile playlist cannot grow without bound
        std::string big;
        for (int i = 0; i < 1000; ++i)
        {
            big += "http://h/" + std::to_string(i) + "\n";
        }
        require(parsePlaylist(big).size() == 256, "entries are capped");
    }

    template<> template<>
    void music_parse_object_t::test<4>()
    {
        require(parseIcyMetaInt("8192") == 8192 && parseIcyMetaInt(" 16000 ") == 16000, "metaint");
        require(parseIcyMetaInt("") == 0 && parseIcyMetaInt("abc") == 0 && parseIcyMetaInt("-1") == 0 &&
                    parseIcyMetaInt("99999999") == 0 && parseIcyMetaInt("2000000") == 0 && parseIcyMetaInt("0") == 0,
                "metaint rejects what is not a sane number");

        std::string title;
        std::string padded = "StreamTitle='Artist - Song';StreamUrl='';";
        padded.append(3, '\0');
        require(parseStreamTitle(padded, title) && title == "Artist - Song", "stream title with padding");
        require(parseStreamTitle("StreamTitle='Don't Stop';StreamUrl='x';", title) && title == "Don't Stop",
                "an apostrophe inside the title");
        require(parseStreamTitle("StreamTitle='';", title) && title.empty(), "empty title is a title");
        require(parseStreamTitle("StreamTitle='Cut", title) && title == "Cut", "no closing quote");
        require(parseStreamTitle("StreamTitle='Last'", title) && title == "Last", "closing quote without a semicolon");
        require(!parseStreamTitle("StreamUrl='http://x';", title), "no stream title");
        require(!parseStreamTitle("", title), "empty block");
    }

    template<> template<>
    void music_parse_object_t::test<5>()
    {
        require(isValidUtf8("") && isValidUtf8("plain") && isValidUtf8("caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x8E\xB5"), "valid utf-8");
        require(!isValidUtf8("caf\xE9") && !isValidUtf8("\xC0\xAF") && !isValidUtf8("\xED\xA0\x80") && !isValidUtf8("\xF4\x90\x80\x80") &&
                    !isValidUtf8("\xE2\x82") && !isValidUtf8("\xC3") && !isValidUtf8("a\x80"),
                "invalid utf-8: Latin-1, overlong, surrogate, too large, truncated, stray");
        // Windows-1252: Latin-1 letters, and the 0x80-0x9F block that Latin-1 does not have
        require(windows1252ToUtf8("caf\xE9") == "caf\xC3\xA9", "e acute");
        require(windows1252ToUtf8("\x80 \x93quoted\x94 \x96 \x99") == "\xE2\x82\xAC \xE2\x80\x9Cquoted\xE2\x80\x9D \xE2\x80\x93 \xE2\x84\xA2",
                "euro, quotes, dash, trade mark");
        require(toUtf8("caf\xC3\xA9") == "caf\xC3\xA9", "utf-8 stays");
        require(toUtf8("Beyonc\xE9 - Halo") == "Beyonc\xC3\xA9 - Halo", "Windows-1252 becomes utf-8");
        require(tagText("caf\xE9") == "caf\xC3\xA9" && tagText("plain") == "plain", "a tag is utf-8");
        // A long tag is cut at 1024 bytes, never inside a character (the e-acute starts at byte 1023)
        const std::string long_tag = std::string(1023, 'a') + "\xC3\xA9" + std::string(100, 'b');
        require(tagText(long_tag) == std::string(1023, 'a'), "cut before a character that would not fit");
        require(tagText(std::string(5000, 'x')).size() == 1024, "capped");
        require(loggableUrl("http://u:p@host:8000/a/b.mp3?token=1#f") == "http://host:8000/a/b.mp3", "no secrets in the log");
        require(loggableUrl("https://host/x") == "https://host/x" && loggableUrl("host/a@b") == "host/a@b" &&
                    loggableUrl("http://h/p@q?x") == "http://h/p@q", "an @ in the path stays");
    }

    template<> template<>
    void music_parse_object_t::test<6>()
    {
        std::string artist, title;
        splitArtistTitle("Artist - Song - Live", artist, title);
        require(artist == "Artist" && title == "Song - Live", "split at the first separator");
        splitArtistTitle("Just a title", artist, title);
        require(artist.empty() && title == "Just a title", "no separator");
        splitArtistTitle("A-B", artist, title);
        require(artist.empty() && title == "A-B", "a hyphen without spaces is not a separator");
        splitArtistTitle("", artist, title);
        require(artist.empty() && title.empty(), "empty");
    }

    template<> template<>
    void music_parse_object_t::test<7>()
    {
        std::string mount;
        // The status document sits at the Icecast root, which a reverse proxy may mount at a subpath
        auto c = statusCandidates("http://h:8000/listen/station/radio.ogg", "", mount);
        require(mount == "/listen/station/radio.ogg", "mount");
        require(same(c, {"http://h:8000/listen/station/status-json.xsl", "http://h:8000/listen/status-json.xsl",
                         "http://h:8000/status-json.xsl"}),
                "walk the path upward, most specific first");
        c = statusCandidates("https://h/radio.mp3?x=1#f", "", mount);
        require(mount == "/radio.mp3" && same(c, {"https://h/status-json.xsl"}), "a query is not part of the mount");
        c = statusCandidates("http://h:8000", "", mount);
        require(mount.empty() && same(c, {"http://h:8000/status-json.xsl"}), "no path");
        c = statusCandidates("http://h:8000/a/b", "http://h:8000/a/status-json.xsl", mount);
        require(same(c, {"http://h:8000/a/status-json.xsl"}) && mount == "/a/b", "a known endpoint is the only candidate");
        require(statusCandidates("no scheme", "", mount).empty(), "not a URL");
    }

    template<> template<>
    void music_parse_object_t::test<8>()
    {
        std::string artist, title;
        std::vector<StatusSource> sources = {{"http://h:8000/a.ogg", "", "Other - Track"}, {"http://h:8000/live/b.ogg", "Band", "Song"}};
        require(pickStatusSource(sources, "/live/b.ogg", artist, title) && artist == "Band" && title == "Song",
                "the source whose listenurl ends with the mount");
        require(!pickStatusSource(sources, "/missing.ogg", artist, title), "several sources and none matches");
        require(!pickStatusSource(sources, "", artist, title), "no mount to match");
        sources = {{"http://h:8000/only.mp3", "", "Artist - Title"}};
        require(pickStatusSource(sources, "/other", artist, title) && artist == "Artist" && title == "Title",
                "a single source is the one, and a combined title is split");
        sources = {{"http://h/x", "", "No separator"}};
        require(pickStatusSource(sources, "", artist, title) && artist.empty() && title == "No separator", "no split");
        sources = {{"http://h/x", "Given", "A - B"}};
        require(pickStatusSource(sources, "", artist, title) && artist == "Given" && title == "A - B",
                "an artist that is given is not split again");
        require(!pickStatusSource({}, "/x", artist, title), "no sources");
    }
}
