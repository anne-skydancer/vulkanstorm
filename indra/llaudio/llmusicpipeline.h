// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The path from network bytes to device-rate stereo frames, with no network and no viewer in it: the ICY
// metadata demultiplexer, format detection, the decoder and the resampler. The session thread drives it
// with a ChunkSource that wraps curl; the tests drive it with memory.

#ifndef LL_MUSICPIPELINE_H
#define LL_MUSICPIPELINE_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "llmusicdecoder.h"

namespace llmusic
{

enum class Format { Unknown, Mp3, OggVorbis, OggOpus, OggOther, Aac, Flac };
const char* formatName(Format format);
// The first bytes decide (at least 64 are wanted); the content type breaks a tie where the bytes are not enough
Format sniffFormat(const uint8_t* data, size_t size, const std::string& content_type);
inline bool isSupported(Format format) { return format == Format::Mp3 || format == Format::OggVorbis; }

// Splits an ICY stream into audio bytes and metadata blocks. metaint 0: nothing to split.
class IcyDemux
{
public:
    explicit IcyDemux(size_t meta_int) : mMetaInt(meta_int), mUntilBlock(meta_int) {}
    // Audio bytes are appended to audio, each complete metadata block (as sent, up to 4080 bytes) to blocks
    void feed(const uint8_t* data, size_t size, std::vector<uint8_t>& audio, std::vector<std::string>& blocks);

private:
    enum class State { Audio, Length, Block };
    size_t mMetaInt;
    State mState = State::Audio;
    size_t mUntilBlock;
    size_t mBlockLeft = 0;
    std::string mBlock;
};

// Blocking supply of network bytes
class ChunkSource
{
public:
    enum class Status { Data, End, Error, Aborted };
    virtual ~ChunkSource() = default;
    // Data: chunk holds at least one byte
    virtual Status fetch(std::vector<uint8_t>& chunk) = 0;
};

class Pipeline final : public ByteSource
{
public:
    struct Config
    {
        std::string contentType;
        size_t icyMetaInt = 0;
        unsigned targetRate = 48000;
    };

    Pipeline(ChunkSource& source, const Config& config);
    ~Pipeline() override;

    enum class OpenResult { Ok, Unsupported, End, Error, Aborted };
    // Reads the first bytes, detects the format and creates the decoder
    OpenResult open();
    Format format() const { return mFormat; }

    enum class Step { Frames, End, Error, Aborted };
    // Appends stereo frames at the target rate; a step may append none
    Step decode(std::vector<float>& out);

    // The titles seen since the last call, oldest first
    void takeTitles(std::vector<Title>& titles);

    size_t read(uint8_t* dst, size_t max_bytes) override;
    EndReason endReason() const override { return mEnd; }

private:
    struct Resampler;
    bool pump();
    void appendResampled(unsigned rate, std::vector<float>& out);

    ChunkSource& mSource;
    Config mConfig;
    IcyDemux mDemux;
    Format mFormat = Format::Unknown;
    std::unique_ptr<Decoder> mDecoder;
    std::vector<uint8_t> mFifo;
    size_t mFifoPos = 0;
    std::vector<uint8_t> mChunk;
    std::vector<std::string> mBlocks;
    std::vector<Title> mTitles;
    std::vector<float> mDecoded;
    std::unique_ptr<Resampler> mResampler;
    EndReason mEnd = EndReason::None;
};

}

#endif // LL_MUSICPIPELINE_H
