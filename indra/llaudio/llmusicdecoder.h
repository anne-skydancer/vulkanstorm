// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The decoders of the parcel music player: Ogg Vorbis (libvorbisfile, chained streams included) and MP3
// (dr_mp3's frame decoder). Both pull bytes from a ByteSource and append stereo float frames. No viewer
// dependency; they run on the session thread.

#ifndef LL_MUSICDECODER_H
#define LL_MUSICDECODER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace llmusic
{

// Where the decoders get their bytes. read() returns 0 at the end of the data, on an error or when the
// session is told to stop; endReason() says which.
class ByteSource
{
public:
    enum class EndReason { None, End, Error, Aborted };
    virtual ~ByteSource() = default;
    // Blocks until at least one byte is available; returns at most max_bytes
    virtual size_t read(uint8_t* dst, size_t max_bytes) = 0;
    virtual EndReason endReason() const = 0;
};

// What the stream says about the track now playing
struct Title
{
    std::string artist;
    std::string title;
};

class Decoder
{
public:
    enum class Result { Frames, End, Error, Aborted };
    virtual ~Decoder() = default;
    // Appends stereo frames (interleaved L R) to out. Every call appends frames of one sample rate, rate().
    // A call may append none (skipped data, a lost page): that is not the end.
    virtual Result decode(std::vector<float>& out) = 0;
    virtual unsigned rate() const = 0;
    // Tags of a new chained link, or false
    virtual bool takeTitle(Title&) { return false; }
};

std::unique_ptr<Decoder> makeVorbisDecoder(ByteSource& source);
std::unique_ptr<Decoder> makeMp3Decoder(ByteSource& source);

// Vorbis channel order (Vorbis I, 4.3.9) folded to two channels; for 1 to 8 channels. Interleaved input and
// output; channels outside 1..8 return false. Exposed for the tests.
bool foldToStereo(const float* const* planar, size_t frames, unsigned channels, std::vector<float>& out);

}

#endif // LL_MUSICDECODER_H
