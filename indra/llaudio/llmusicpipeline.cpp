// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "llmusicpipeline.h"

#include <algorithm>
#include <cstring>

#include "llmusicparse.h"

// Declarations only: the implementation is compiled into the SoLoud package
#include "miniaudio.h"

namespace llmusic
{

const char* formatName(Format format)
{
    switch (format)
    {
    case Format::Mp3: return "MP3";
    case Format::OggVorbis: return "Ogg Vorbis";
    case Format::OggOpus: return "Ogg Opus";
    case Format::OggOther: return "Ogg (other codec)";
    case Format::Aac: return "AAC";
    case Format::Flac: return "FLAC";
    default: return "unknown";
    }
}

namespace
{

bool contains(const uint8_t* data, size_t size, const char* needle, size_t needle_size)
{
    return size >= needle_size && std::search(data, data + size, needle, needle + needle_size) != data + size;
}

}

Format sniffFormat(const uint8_t* data, size_t size, const std::string& content_type)
{
    const std::string type = mediaType(content_type);
    if (size >= 4 && std::memcmp(data, "OggS", 4) == 0)
    {
        const size_t window = std::min<size_t>(size, 128);
        if (contains(data, window, "\x01vorbis", 7))
        {
            return Format::OggVorbis;
        }
        if (contains(data, window, "OpusHead", 8))
        {
            return Format::OggOpus;
        }
        return Format::OggOther;
    }
    if (size >= 4 && std::memcmp(data, "fLaC", 4) == 0)
    {
        return Format::Flac;
    }
    if (size >= 4 && std::memcmp(data, "ADIF", 4) == 0)
    {
        return Format::Aac;
    }
    if (size >= 3 && std::memcmp(data, "ID3", 3) == 0)
    {
        // Tags also lead AAC streams; the type says which
        return (type == "audio/aac" || type == "audio/aacp" || type == "audio/x-aac") ? Format::Aac : Format::Mp3;
    }
    if (size >= 2 && data[0] == 0xFF && (data[1] & 0xE0) == 0xE0)
    {
        // The layer bits: 00 is not an MPEG audio layer, it is ADTS
        return (data[1] & 0x06) == 0 ? Format::Aac : Format::Mp3;
    }
    if (type == "audio/mpeg" || type == "audio/mp3")
    {
        return Format::Mp3;
    }
    if (type == "audio/aac" || type == "audio/aacp" || type == "audio/x-aac" || type == "audio/mp4" ||
        type == "audio/x-m4a")
    {
        return Format::Aac;
    }
    return Format::Unknown;
}

void IcyDemux::feed(const uint8_t* data, size_t size, std::vector<uint8_t>& audio, std::vector<std::string>& blocks)
{
    if (mMetaInt == 0)
    {
        audio.insert(audio.end(), data, data + size);
        return;
    }
    size_t pos = 0;
    while (pos < size)
    {
        switch (mState)
        {
        case State::Audio:
        {
            const size_t take = std::min(mUntilBlock, size - pos);
            audio.insert(audio.end(), data + pos, data + pos + take);
            pos += take;
            mUntilBlock -= take;
            if (mUntilBlock == 0)
            {
                mState = State::Length;
            }
            break;
        }
        case State::Length:
            mBlockLeft = static_cast<size_t>(data[pos++]) * 16;
            mBlock.clear();
            if (mBlockLeft == 0)
            {
                mState = State::Audio;
                mUntilBlock = mMetaInt;
            }
            else
            {
                mState = State::Block;
            }
            break;
        case State::Block:
        {
            const size_t take = std::min(mBlockLeft, size - pos);
            mBlock.append(reinterpret_cast<const char*>(data + pos), take);
            pos += take;
            mBlockLeft -= take;
            if (mBlockLeft == 0)
            {
                blocks.push_back(mBlock);
                mState = State::Audio;
                mUntilBlock = mMetaInt;
            }
            break;
        }
        }
    }
}

struct Pipeline::Resampler
{
    ~Resampler()
    {
        if (ready)
        {
            ma_resampler_uninit(&resampler);
        }
    }

    ma_resampler resampler;
    bool ready = false;
    unsigned inRate = 0;
    unsigned outRate = 0;
    std::vector<float> scratch;
};

Pipeline::Pipeline(ChunkSource& source, const Config& config)
    : mSource(source), mConfig(config), mDemux(config.icyMetaInt)
{
}

Pipeline::~Pipeline() = default;

// One chunk from the network into the byte FIFO; false at the end of the data
bool Pipeline::pump()
{
    if (mEnd != EndReason::None)
    {
        return false;
    }
    switch (mSource.fetch(mChunk))
    {
    case ChunkSource::Status::Data:
    {
        if (mFifoPos == mFifo.size())
        {
            mFifo.clear();
            mFifoPos = 0;
        }
        mBlocks.clear();
        mDemux.feed(mChunk.data(), mChunk.size(), mFifo, mBlocks);
        for (const std::string& block : mBlocks)
        {
            std::string text;
            if (parseStreamTitle(block, text))
            {
                Title title;
                splitArtistTitle(tagText(text), title.artist, title.title);
                mTitles.push_back(title);
            }
        }
        return true;
    }
    case ChunkSource::Status::End: mEnd = EndReason::End; break;
    case ChunkSource::Status::Aborted: mEnd = EndReason::Aborted; break;
    default: mEnd = EndReason::Error; break;
    }
    return false;
}

size_t Pipeline::read(uint8_t* dst, size_t max_bytes)
{
    while (mFifoPos == mFifo.size())
    {
        if (!pump())
        {
            return 0;
        }
    }
    const size_t count = std::min(max_bytes, mFifo.size() - mFifoPos);
    std::memcpy(dst, mFifo.data() + mFifoPos, count);
    mFifoPos += count;
    return count;
}

Pipeline::OpenResult Pipeline::open()
{
    const size_t SNIFF_BYTES = 64;
    while (mFifo.size() - mFifoPos < SNIFF_BYTES)
    {
        if (!pump())
        {
            break;
        }
    }
    if (mFifoPos == mFifo.size() || mEnd == EndReason::Aborted)
    {
        switch (mEnd)
        {
        case EndReason::Aborted: return OpenResult::Aborted;
        case EndReason::Error: return OpenResult::Error;
        default: return OpenResult::End;
        }
    }

    mFormat = sniffFormat(mFifo.data() + mFifoPos, mFifo.size() - mFifoPos, mConfig.contentType);
    switch (mFormat)
    {
    case Format::Mp3: mDecoder = makeMp3Decoder(*this); break;
    case Format::OggVorbis: mDecoder = makeVorbisDecoder(*this); break;
    default: return OpenResult::Unsupported;
    }
    return OpenResult::Ok;
}

void Pipeline::appendResampled(unsigned rate, std::vector<float>& out)
{
    if (rate == mConfig.targetRate)
    {
        out.insert(out.end(), mDecoded.begin(), mDecoded.end());
        return;
    }
    if (!mResampler)
    {
        mResampler.reset(new Resampler());
    }
    Resampler& state = *mResampler;
    if (!state.ready || state.inRate != rate || state.outRate != mConfig.targetRate)
    {
        // A new link or a new MP3 frame rate: the filter starts over
        if (state.ready)
        {
            ma_resampler_uninit(&state.resampler);
            state.ready = false;
        }
        ma_resampler_config config = ma_resampler_config_init(ma_format_f32, 2, rate, mConfig.targetRate,
                                                              ma_resample_algorithm_linear);
        config.linear.lpfOrder = MA_MAX_FILTER_ORDER;
        if (ma_resampler_init(&config, &state.resampler) != MA_SUCCESS)
        {
            return; // the frames are dropped; the next call tries again
        }
        state.ready = true;
        state.inRate = rate;
        state.outRate = mConfig.targetRate;
        state.scratch.resize(4096 * 2);
    }

    const float* in = mDecoded.data();
    ma_uint64 remaining = mDecoded.size() / 2;
    while (remaining > 0)
    {
        ma_uint64 in_count = remaining;
        ma_uint64 out_count = state.scratch.size() / 2;
        if (ma_resampler_process_pcm_frames(&state.resampler, in, &in_count, state.scratch.data(), &out_count) != MA_SUCCESS)
        {
            return;
        }
        out.insert(out.end(), state.scratch.data(), state.scratch.data() + out_count * 2);
        in += in_count * 2;
        remaining -= in_count;
        if (in_count == 0 && out_count == 0)
        {
            break;
        }
    }
}

Pipeline::Step Pipeline::decode(std::vector<float>& out)
{
    if (!mDecoder)
    {
        return Step::Error;
    }
    mDecoded.clear();
    switch (mDecoder->decode(mDecoded))
    {
    case Decoder::Result::Frames: break;
    case Decoder::Result::End: return Step::End;
    case Decoder::Result::Aborted: return Step::Aborted;
    default: return Step::Error;
    }

    Title title;
    while (mDecoder->takeTitle(title))
    {
        mTitles.push_back(title);
    }
    if (mDecoded.empty())
    {
        return Step::Frames;
    }
    const unsigned rate = mDecoder->rate();
    if (rate == 0)
    {
        return Step::Error;
    }
    appendResampled(rate, out);
    return Step::Frames;
}

void Pipeline::takeTitles(std::vector<Title>& titles)
{
    titles.insert(titles.end(), mTitles.begin(), mTitles.end());
    mTitles.clear();
}

}
