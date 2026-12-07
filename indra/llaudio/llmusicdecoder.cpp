// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "llmusicdecoder.h"

#include <algorithm>
#include <cstring>

#include "vorbis/vorbisfile.h"

#include "llmusicparse.h"

// The same two options the SoLoud package compiled dr_mp3 with (drmp3d_sample_t must agree)
#ifndef DR_MP3_FLOAT_OUTPUT
#define DR_MP3_FLOAT_OUTPUT
#endif
#ifndef DR_MP3_NO_STDIO
#define DR_MP3_NO_STDIO
#endif
#include "dr_mp3.h"

// drmp3dec_decode_frame takes a void* and writes float samples only because the SoLoud package built dr_mp3 with
// DR_MP3_FLOAT_OUTPUT (the defines above must match its build). llmusic_pipeline_test decodes the MP3 fixture
// and checks the level of the tone, which would be wrong with 16-bit output.

namespace llmusic
{

namespace
{

Decoder::Result resultAtEnd(const ByteSource& source)
{
    switch (source.endReason())
    {
    case ByteSource::EndReason::Aborted: return Decoder::Result::Aborted;
    case ByteSource::EndReason::Error: return Decoder::Result::Error;
    default: return Decoder::Result::End;
    }
}

}

bool foldToStereo(const float* const* planar, size_t frames, unsigned channels, std::vector<float>& out)
{
    if (channels < 1 || channels > 8)
    {
        return false;
    }
    const size_t first = out.size();
    out.resize(first + frames * 2);
    float* dst = out.data() + first;
    if (channels == 1)
    {
        for (size_t i = 0; i < frames; ++i)
        {
            dst[2 * i] = dst[2 * i + 1] = planar[0][i];
        }
        return true;
    }
    if (channels == 2)
    {
        for (size_t i = 0; i < frames; ++i)
        {
            dst[2 * i] = planar[0][i];
            dst[2 * i + 1] = planar[1][i];
        }
        return true;
    }

    // Weights to the left and the right output, per channel in Vorbis order. The sum of the left weights
    // normalises the result so that a full-scale signal in every channel cannot clip.
    struct Weight { float left; float right; };
    const float H = 0.70710678f;
    static const Weight W3[] = {{1, 0}, {H, H}, {0, 1}};                                          // L C R
    static const Weight W4[] = {{1, 0}, {0, 1}, {H, 0}, {0, H}};                                  // FL FR BL BR
    static const Weight W5[] = {{1, 0}, {H, H}, {0, 1}, {H, 0}, {0, H}};                          // FL C FR BL BR
    static const Weight W6[] = {{1, 0}, {H, H}, {0, 1}, {H, 0}, {0, H}, {0, 0}};                  // + LFE
    static const Weight W7[] = {{1, 0}, {H, H}, {0, 1}, {H, 0}, {0, H}, {0.5f, 0.5f}, {0, 0}};    // FL C FR SL SR BC LFE
    static const Weight W8[] = {{1, 0}, {H, H}, {0, 1}, {H, 0}, {0, H}, {0.5f, 0}, {0, 0.5f}, {0, 0}}; // FL C FR SL SR BL BR LFE
    const Weight* weights = nullptr;
    switch (channels)
    {
    case 3: weights = W3; break;
    case 4: weights = W4; break;
    case 5: weights = W5; break;
    case 6: weights = W6; break;
    case 7: weights = W7; break;
    default: weights = W8; break;
    }
    float scale_left = 0.f;
    float scale_right = 0.f;
    for (unsigned c = 0; c < channels; ++c)
    {
        scale_left += weights[c].left;
        scale_right += weights[c].right;
    }
    scale_left = 1.f / scale_left;
    scale_right = 1.f / scale_right;
    for (size_t i = 0; i < frames; ++i)
    {
        float left = 0.f;
        float right = 0.f;
        for (unsigned c = 0; c < channels; ++c)
        {
            left += planar[c][i] * weights[c].left;
            right += planar[c][i] * weights[c].right;
        }
        dst[2 * i] = left * scale_left;
        dst[2 * i + 1] = right * scale_right;
    }
    return true;
}

// ---------------------------------------------------------------- Ogg Vorbis

namespace
{

class VorbisDecoder : public Decoder
{
public:
    explicit VorbisDecoder(ByteSource& source) : mSource(source) {}

    ~VorbisDecoder() override
    {
        if (mOpen)
        {
            ov_clear(&mFile);
        }
    }

    Result decode(std::vector<float>& out) override
    {
        if (!mOpen)
        {
            // A stream cannot seek: no seek and no tell callback; the headers are read here (this blocks)
            ov_callbacks callbacks = {&VorbisDecoder::readCallback, nullptr, nullptr, nullptr};
            if (ov_open_callbacks(this, &mFile, nullptr, 0, callbacks) < 0)
            {
                return mSource.endReason() == ByteSource::EndReason::Aborted ? Result::Aborted : Result::Error;
            }
            mOpen = true;
        }

        float** pcm = nullptr;
        int link = 0;
        const long frames = ov_read_float(&mFile, &pcm, 4096, &link);
        if (frames == 0)
        {
            return resultAtEnd(mSource);
        }
        if (frames < 0)
        {
            return frames == OV_HOLE ? Result::Frames : Result::Error; // a lost page is skipped
        }

        const long serial = ov_serialnumber(&mFile, -1);
        if (link != mLink || serial != mSerial)
        {
            mLink = link;
            mSerial = serial;
            const vorbis_info* info = ov_info(&mFile, -1);
            if (!info || info->rate <= 0 || info->channels < 1 || info->channels > 8)
            {
                return Result::Error;
            }
            mRate = static_cast<unsigned>(info->rate);
            mChannels = static_cast<unsigned>(info->channels);
            vorbis_comment* comments = ov_comment(&mFile, -1);
            mPending = Title();
            if (comments)
            {
                const char* artist = vorbis_comment_query(comments, "ARTIST", 0);
                const char* title = vorbis_comment_query(comments, "TITLE", 0);
                mPending.artist = artist ? tagText(artist) : std::string();
                mPending.title = title ? tagText(title) : std::string();
            }
            mHasPending = true;
        }
        return foldToStereo(pcm, static_cast<size_t>(frames), mChannels, out) ? Result::Frames : Result::Error;
    }

    unsigned rate() const override { return mRate; }

    bool takeTitle(Title& title) override
    {
        if (!mHasPending)
        {
            return false;
        }
        title = mPending;
        mHasPending = false;
        return true;
    }

private:
    static size_t readCallback(void* ptr, size_t size, size_t count, void* source)
    {
        if (size == 0 || count == 0)
        {
            return 0;
        }
        return static_cast<VorbisDecoder*>(source)->mSource.read(static_cast<uint8_t*>(ptr), size * count) / size;
    }

    ByteSource& mSource;
    OggVorbis_File mFile = {};
    bool mOpen = false;
    int mLink = -1;
    long mSerial = -1;
    unsigned mRate = 0;
    unsigned mChannels = 0;
    bool mHasPending = false;
    Title mPending;
};

// ---------------------------------------------------------------- MP3

class Mp3Decoder : public Decoder
{
public:
    explicit Mp3Decoder(ByteSource& source) : mSource(source)
    {
        drmp3dec_init(&mDecoder);
        mBuffer.resize(BUFFER_BYTES);
    }

    Result decode(std::vector<float>& out) override
    {
        if (!mStarted)
        {
            mStarted = true;
            skipId3v2();
        }
        for (int attempt = 0; attempt < 64; ++attempt)
        {
            // minimp3 places a frame only when it sees it and the next header, and a call that cannot place one
            // resets its decoder state (the bit reservoir): never call it with a short buffer unless the data ended.
            while (mEnd - mPos < LOW_WATER && !mSourceDone)
            {
                refill();
            }
            if (mEnd == mPos)
            {
                return resultAtEnd(mSource);
            }

            drmp3dec_frame_info info = {};
            const int samples = drmp3dec_decode_frame(&mDecoder, mBuffer.data() + mPos,
                                                      static_cast<int>(mEnd - mPos), mPcm, &info);
            if (samples > 0)
            {
                mPos += static_cast<size_t>(info.frame_bytes);
                if (info.hz <= 0 || info.channels < 1 || info.channels > 2)
                {
                    return Result::Frames; // not something we can play: skip the frame
                }
                mRate = static_cast<unsigned>(info.hz);
                const size_t first = out.size();
                out.resize(first + static_cast<size_t>(samples) * 2);
                float* dst = out.data() + first;
                if (info.channels == 2)
                {
                    std::memcpy(dst, mPcm, static_cast<size_t>(samples) * 2 * sizeof(float));
                }
                else
                {
                    for (int i = 0; i < samples; ++i)
                    {
                        dst[2 * i] = dst[2 * i + 1] = mPcm[i];
                    }
                }
                return Result::Frames;
            }
            if (info.frame_bytes > 0)
            {
                mPos += static_cast<size_t>(info.frame_bytes); // junk skipped
                continue;
            }
            // Zero and zero: no frame starts here
            if (mSourceDone)
            {
                mPos = mEnd;
            }
            else
            {
                ++mPos;
            }
        }
        return Result::Frames;
    }

    unsigned rate() const override { return mRate; }

private:
    static constexpr size_t BUFFER_BYTES = 32768;
    static constexpr size_t LOW_WATER = 4096;

    // Moves the unread bytes to the front and reads what the source has
    void refill()
    {
        if (mPos > 0)
        {
            std::memmove(mBuffer.data(), mBuffer.data() + mPos, mEnd - mPos);
            mEnd -= mPos;
            mPos = 0;
        }
        if (mEnd < mBuffer.size())
        {
            const size_t got = mSource.read(mBuffer.data() + mEnd, mBuffer.size() - mEnd);
            if (got == 0)
            {
                mSourceDone = true;
            }
            mEnd += got;
        }
    }

    // A tag in front of the first frame: "ID3", version, flags, four 7-bit size bytes
    void skipId3v2()
    {
        while (mEnd - mPos < 10 && !mSourceDone)
        {
            refill();
        }
        if (mEnd - mPos < 10 || std::memcmp(mBuffer.data() + mPos, "ID3", 3) != 0)
        {
            return;
        }
        const uint8_t* header = mBuffer.data() + mPos;
        size_t remaining = 10 + ((static_cast<size_t>(header[6] & 0x7F) << 21) | (static_cast<size_t>(header[7] & 0x7F) << 14) |
                                 (static_cast<size_t>(header[8] & 0x7F) << 7) | static_cast<size_t>(header[9] & 0x7F));
        if (header[5] & 0x10)
        {
            remaining += 10; // footer
        }
        while (remaining > 0)
        {
            if (mPos == mEnd)
            {
                if (mSourceDone)
                {
                    return;
                }
                refill();
                continue;
            }
            const size_t take = std::min(remaining, mEnd - mPos);
            mPos += take;
            remaining -= take;
        }
    }

    ByteSource& mSource;
    drmp3dec mDecoder = {};
    std::vector<uint8_t> mBuffer;
    size_t mPos = 0;
    size_t mEnd = 0;
    bool mStarted = false;
    bool mSourceDone = false;
    unsigned mRate = 0;
    float mPcm[1152 * 2];
};

}

std::unique_ptr<Decoder> makeVorbisDecoder(ByteSource& source)
{
    return std::unique_ptr<Decoder>(new VorbisDecoder(source));
}

std::unique_ptr<Decoder> makeMp3Decoder(ByteSource& source)
{
    return std::unique_ptr<Decoder>(new Mp3Decoder(source));
}

}
