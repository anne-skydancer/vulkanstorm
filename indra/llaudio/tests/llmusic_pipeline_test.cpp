// The path from network bytes to device-rate stereo, from memory (no network): the ICY demultiplexer,
// format detection, the MP3 decoder on a committed fixture, Ogg Vorbis chained with two links of different
// rates and tags (made here with libvorbisenc), unsupported formats, and the end and abort of a source.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "../test/lltut.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "vorbis/vorbisenc.h"

#include "../llmusicpipeline.h"
#include "data/llmusic_test_mp3.h"

using namespace llmusic;

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        tut::fail(message);
    }
}

namespace
{

typedef std::vector<uint8_t> Bytes;

// A source that hands out memory in chunks of a fixed size and ends as told
class MemorySource : public ChunkSource
{
public:
    MemorySource(const Bytes& data, size_t chunk, Status end = Status::End, size_t abort_after = 0)
        : mData(data), mChunk(chunk), mEnd(end), mAbortAfter(abort_after)
    {
    }

    Status fetch(Bytes& chunk) override
    {
        if (mAbortAfter && mPos >= mAbortAfter)
        {
            return Status::Aborted;
        }
        if (mPos >= mData.size())
        {
            return mEnd;
        }
        const size_t count = std::min(mChunk, mData.size() - mPos);
        chunk.assign(mData.begin() + mPos, mData.begin() + mPos + count);
        mPos += count;
        return Status::Data;
    }

private:
    Bytes mData;
    size_t mChunk;
    Status mEnd;
    size_t mAbortAfter;
    size_t mPos = 0;
};

Bytes mp3Fixture()
{
    return Bytes(LLMUSIC_TEST_MP3, LLMUSIC_TEST_MP3 + sizeof(LLMUSIC_TEST_MP3));
}

// Decodes until the end; false when it ends any other way
bool decodeAll(Pipeline& pipeline, std::vector<float>& out)
{
    for (int steps = 0; steps < 1000000; ++steps)
    {
        const Pipeline::Step step = pipeline.decode(out);
        if (step == Pipeline::Step::End)
        {
            return true;
        }
        if (step != Pipeline::Step::Frames)
        {
            return false;
        }
    }
    return false;
}

// The tone's frequency from the sign changes of the left channel in [begin, end) frames
double frequencyOf(const std::vector<float>& frames, size_t begin, size_t end, unsigned rate)
{
    size_t crossings = 0;
    for (size_t i = begin + 1; i < end; ++i)
    {
        if ((frames[2 * (i - 1)] < 0.f) != (frames[2 * i] < 0.f))
        {
            ++crossings;
        }
    }
    return static_cast<double>(crossings) / 2.0 / (static_cast<double>(end - begin) / rate);
}

float peakOf(const std::vector<float>& frames, size_t begin, size_t end)
{
    float peak = 0.f;
    for (size_t i = 2 * begin; i < 2 * end; ++i)
    {
        peak = std::max(peak, std::fabs(frames[i]));
    }
    return peak;
}

// Appends a stream of one Ogg Vorbis link: its own serial number, headers (with the tags) and a sine
void encodeLink(Bytes& out, long serial, unsigned rate, int channels, double frequency, double seconds,
                const char* artist, const char* title)
{
    vorbis_info info;
    vorbis_info_init(&info);
    require(vorbis_encode_init_vbr(&info, channels, static_cast<long>(rate), 0.4f) == 0, "vorbis encoder init");
    vorbis_comment comment;
    vorbis_comment_init(&comment);
    vorbis_comment_add_tag(&comment, "ARTIST", artist);
    vorbis_comment_add_tag(&comment, "TITLE", title);
    vorbis_dsp_state dsp;
    vorbis_analysis_init(&dsp, &info);
    vorbis_block block;
    vorbis_block_init(&dsp, &block);
    ogg_stream_state stream;
    ogg_stream_init(&stream, static_cast<int>(serial));

    auto append_page = [&out](const ogg_page& page) {
        out.insert(out.end(), page.header, page.header + page.header_len);
        out.insert(out.end(), page.body, page.body + page.body_len);
    };

    ogg_packet header, header_comment, header_code;
    vorbis_analysis_headerout(&dsp, &comment, &header, &header_comment, &header_code);
    ogg_stream_packetin(&stream, &header);
    ogg_stream_packetin(&stream, &header_comment);
    ogg_stream_packetin(&stream, &header_code);
    ogg_page page;
    while (ogg_stream_flush(&stream, &page))
    {
        append_page(page);
    }

    auto drain = [&]() {
        ogg_packet packet;
        while (vorbis_analysis_blockout(&dsp, &block) == 1)
        {
            vorbis_analysis(&block, nullptr);
            vorbis_bitrate_addblock(&block);
            while (vorbis_bitrate_flushpacket(&dsp, &packet))
            {
                ogg_stream_packetin(&stream, &packet);
                while (ogg_stream_pageout(&stream, &page))
                {
                    append_page(page);
                }
            }
        }
    };

    const long total = static_cast<long>(seconds * rate);
    long written = 0;
    while (written < total)
    {
        const long count = std::min<long>(1024, total - written);
        float** buffer = vorbis_analysis_buffer(&dsp, static_cast<int>(count));
        for (long i = 0; i < count; ++i)
        {
            const float sample = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979 * frequency * static_cast<double>(written + i) / rate));
            for (int c = 0; c < channels; ++c)
            {
                buffer[c][i] = sample;
            }
        }
        vorbis_analysis_wrote(&dsp, static_cast<int>(count));
        written += count;
        drain();
    }
    vorbis_analysis_wrote(&dsp, 0);
    drain();
    while (ogg_stream_flush(&stream, &page))
    {
        append_page(page);
    }

    ogg_stream_clear(&stream);
    vorbis_block_clear(&block);
    vorbis_dsp_clear(&dsp);
    vorbis_comment_clear(&comment);
    vorbis_info_clear(&info);
}

Bytes chainedOgg()
{
    Bytes data;
    encodeLink(data, 1001, 44100, 2, 440.0, 0.3, "First Artist", "First Title");
    encodeLink(data, 1002, 32000, 1, 880.0, 0.3, "Second Artist", "Second Title");
    return data;
}

// ICY framing around audio bytes: a metadata block after every metaint bytes; blocks[i] goes after interval i
Bytes icyFrame(const Bytes& audio, size_t meta_int, const std::vector<std::string>& blocks)
{
    Bytes out;
    size_t interval = 0;
    for (size_t pos = 0; pos < audio.size(); pos += meta_int, ++interval)
    {
        const size_t count = std::min(meta_int, audio.size() - pos);
        out.insert(out.end(), audio.begin() + pos, audio.begin() + pos + count);
        if (count < meta_int)
        {
            break; // the stream ends inside an interval
        }
        const std::string block = interval < blocks.size() ? blocks[interval] : std::string();
        const size_t units = (block.size() + 15) / 16;
        out.push_back(static_cast<uint8_t>(units));
        out.insert(out.end(), block.begin(), block.end());
        out.insert(out.end(), units * 16 - block.size(), 0);
    }
    return out;
}

}

namespace tut
{
    struct music_pipeline_test
    {
    };
    typedef test_group<music_pipeline_test> music_pipeline_group_t;
    typedef music_pipeline_group_t::object music_pipeline_object_t;
    tut::music_pipeline_group_t music_pipeline_instance("llmusicpipeline");

    // What the first bytes and the content type say
    template<> template<>
    void music_pipeline_object_t::test<1>()
    {
        Bytes ogg_vorbis = {'O', 'g', 'g', 'S', 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 30, 1, 'v', 'o', 'r', 'b', 'i', 's'};
        ogg_vorbis.resize(64, 0);
        require(sniffFormat(ogg_vorbis.data(), ogg_vorbis.size(), "audio/ogg") == Format::OggVorbis, "ogg vorbis");

        Bytes ogg_opus = {'O', 'g', 'g', 'S', 0, 2};
        ogg_opus.resize(28, 0);
        for (char c : std::string("OpusHead"))
        {
            ogg_opus.push_back(static_cast<uint8_t>(c));
        }
        ogg_opus.resize(64, 0);
        require(sniffFormat(ogg_opus.data(), ogg_opus.size(), "audio/ogg; codecs=opus") == Format::OggOpus, "ogg opus");

        Bytes ogg_other = {'O', 'g', 'g', 'S'};
        ogg_other.resize(64, 0);
        require(sniffFormat(ogg_other.data(), ogg_other.size(), "application/ogg") == Format::OggOther, "ogg of another codec");

        const uint8_t mpeg[] = {0xFF, 0xFB, 0x90, 0x00};
        const uint8_t mpeg2[] = {0xFF, 0xF3, 0x48, 0xC4};
        const uint8_t adts[] = {0xFF, 0xF1, 0x50, 0x80};   // layer bits 00: ADTS
        const uint8_t adts2[] = {0xFF, 0xF9, 0x50, 0x80};
        require(sniffFormat(mpeg, 4, "") == Format::Mp3 && sniffFormat(mpeg2, 4, "audio/aac") == Format::Mp3, "mpeg frames");
        require(sniffFormat(adts, 4, "audio/mpeg") == Format::Aac && sniffFormat(adts2, 4, "") == Format::Aac, "ADTS is AAC");
        const uint8_t id3[] = {'I', 'D', '3', 3, 0};
        require(sniffFormat(id3, 5, "audio/mpeg") == Format::Mp3 && sniffFormat(id3, 5, "audio/aacp") == Format::Aac, "ID3 leads either");
        const uint8_t flac[] = {'f', 'L', 'a', 'C'};
        require(sniffFormat(flac, 4, "audio/flac") == Format::Flac, "flac");
        const uint8_t junk[] = {'<', 'h', 't', 'm', 'l', '>'};
        require(sniffFormat(junk, 6, "text/html") == Format::Unknown, "a web page");
        require(sniffFormat(junk, 6, "audio/mpeg") == Format::Mp3 && sniffFormat(junk, 6, "audio/aac") == Format::Aac,
                "the type decides when the bytes do not");
        require(sniffFormat(nullptr, 0, "") == Format::Unknown, "nothing");
        require(isSupported(Format::Mp3) && isSupported(Format::OggVorbis) && !isSupported(Format::Aac) &&
                    !isSupported(Format::OggOpus) && !isSupported(Format::Flac),
                "what plays");
    }

    // The ICY demultiplexer gives the same audio and blocks however the bytes are cut
    template<> template<>
    void music_pipeline_object_t::test<2>()
    {
        Bytes audio(700);
        for (size_t i = 0; i < audio.size(); ++i)
        {
            audio[i] = static_cast<uint8_t>(i * 7 + 3);
        }
        const std::vector<std::string> blocks = {"StreamTitle='One';", "", "StreamTitle='Three - Longer than sixteen bytes';"};
        const Bytes framed = icyFrame(audio, 128, blocks);
        for (size_t cut : {size_t(1), size_t(5), size_t(17), size_t(129), size_t(100000)})
        {
            IcyDemux demux(128);
            Bytes got_audio;
            std::vector<std::string> got_blocks;
            for (size_t pos = 0; pos < framed.size(); pos += cut)
            {
                const size_t count = std::min(cut, framed.size() - pos);
                demux.feed(framed.data() + pos, count, got_audio, got_blocks);
            }
            require(got_audio == audio, "the audio comes out unchanged");
            require(got_blocks.size() == 2, "a block of length 0 is not a block");
            require(got_blocks[0].compare(0, 18, "StreamTitle='One';") == 0 && got_blocks[0].size() == 32, "first block, padded");
            require(got_blocks[1].find("Three - Longer") != std::string::npos, "second block");
        }
        // Without metadata the bytes pass through
        IcyDemux plain(0);
        Bytes out;
        std::vector<std::string> none;
        plain.feed(audio.data(), audio.size(), out, none);
        require(out == audio && none.empty(), "metaint 0");
    }

    // The MP3 fixture: an ID3 tag and a Xing frame in front, 22050 Hz mono, played at the same and at twice the rate
    template<> template<>
    void music_pipeline_object_t::test<3>()
    {
        std::vector<float> same_rate;
        {
            MemorySource source(mp3Fixture(), 700);
            Pipeline::Config config;
            config.contentType = "audio/mpeg";
            config.targetRate = 22050;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok && pipeline.format() == Format::Mp3, "opens as MP3");
            require(decodeAll(pipeline, same_rate), "decodes to the end");
        }
        require(same_rate.size() / 2 >= 11025 && same_rate.size() / 2 < 11025 + 3000, "half a second plus the encoder padding");
        const size_t frames = same_rate.size() / 2;
        require(frequencyOf(same_rate, 2000, 8000, 22050) > 420.0 && frequencyOf(same_rate, 2000, 8000, 22050) < 460.0, "440 Hz");
        const float peak = peakOf(same_rate, 2000, 8000);
        require(peak > 0.08f && peak < 0.18f, "the tone's level");
        for (size_t i = 0; i < frames; ++i)
        {
            require(same_rate[2 * i] == same_rate[2 * i + 1], "mono is on both channels");
        }

        std::vector<float> twice;
        {
            MemorySource source(mp3Fixture(), 4096);
            Pipeline::Config config;
            config.contentType = "audio/mpeg";
            config.targetRate = 44100;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens");
            require(decodeAll(pipeline, twice), "decodes");
        }
        const double ratio = static_cast<double>(twice.size() / 2) / static_cast<double>(frames);
        require(ratio > 1.98 && ratio < 2.02, "twice the frames at twice the rate");
        const double tone = frequencyOf(twice, 4000, 16000, 44100);
        require(tone > 420.0 && tone < 460.0, "still 440 Hz after the resampler");

        // However the bytes are cut, the same samples come out
        std::vector<float> one_byte;
        {
            MemorySource source(mp3Fixture(), 1);
            Pipeline::Config config;
            config.contentType = "";
            config.targetRate = 22050;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens from single bytes");
            require(decodeAll(pipeline, one_byte), "decodes from single bytes");
        }
        require(one_byte == same_rate, "the same samples from one-byte chunks");
    }

    // ICY metadata inside the MP3 stream: the audio is unchanged, the titles arrive decoded and split
    template<> template<>
    void music_pipeline_object_t::test<4>()
    {
        std::vector<float> plain;
        {
            MemorySource source(mp3Fixture(), 512);
            Pipeline::Config config;
            config.targetRate = 22050;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens");
            require(decodeAll(pipeline, plain), "decodes");
        }

        const std::string latin1 = "StreamTitle='Beyonc\xE9 - Halo';";
        const Bytes framed = icyFrame(mp3Fixture(), 256, {"StreamTitle='Band - Tune';StreamUrl='';", "", latin1, "StreamTitle='';"});
        std::vector<float> with_icy;
        std::vector<Title> titles;
        {
            MemorySource source(framed, 100);
            Pipeline::Config config;
            config.contentType = "audio/mpeg";
            config.icyMetaInt = 256;
            config.targetRate = 22050;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens with ICY");
            require(decodeAll(pipeline, with_icy), "decodes with ICY");
            pipeline.takeTitles(titles);
        }
        require(with_icy == plain, "the metadata does not change the audio");
        require(titles.size() == 3, "three titles");
        require(titles[0].artist == "Band" && titles[0].title == "Tune", "split at the separator");
        require(titles[1].artist == "Beyonc\xC3\xA9" && titles[1].title == "Halo", "Windows-1252 becomes utf-8");
        require(titles[2].artist.empty() && titles[2].title.empty(), "an empty title clears");
    }

    // A chained Ogg Vorbis stream: two links with their own rates, channels and tags, played at 48000 Hz
    template<> template<>
    void music_pipeline_object_t::test<5>()
    {
        const Bytes ogg = chainedOgg();
        for (size_t chunk : {size_t(1500), size_t(7)})
        {
            MemorySource source(ogg, chunk);
            Pipeline::Config config;
            config.contentType = "application/ogg";
            config.targetRate = 48000;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok && pipeline.format() == Format::OggVorbis, "opens as Ogg Vorbis");
            std::vector<float> frames;
            require(decodeAll(pipeline, frames), "decodes both links");
            std::vector<Title> titles;
            pipeline.takeTitles(titles);

            require(titles.size() == 2, "a title for each link");
            require(titles[0].artist == "First Artist" && titles[0].title == "First Title", "tags of the first link");
            require(titles[1].artist == "Second Artist" && titles[1].title == "Second Title", "tags of the second link");

            const size_t total = frames.size() / 2;
            require(total > 28800 * 0.97 && total < 28800 * 1.03, "0.3 s of each link at 48000 Hz");
            const double first = frequencyOf(frames, 1500, 12500, 48000);
            const double second = frequencyOf(frames, 14400 + 1500, 28800 - 1500, 48000);
            require(first > 420.0 && first < 460.0, "440 Hz in the first link (44100 Hz stereo)");
            require(second > 840.0 && second < 920.0, "880 Hz in the second link (32000 Hz mono)");
            for (size_t i = 15000 * 2; i < 20000 * 2; i += 2)
            {
                require(frames[i] == frames[i + 1], "the mono link is on both channels");
            }
            const float peak = peakOf(frames, 1500, 12500);
            require(peak > 0.4f && peak < 0.6f, "the tone's level");
        }
    }

    // Formats that do not play, and sources that end badly
    template<> template<>
    void music_pipeline_object_t::test<6>()
    {
        auto open_with = [](const Bytes& bytes, const char* type) {
            MemorySource source(bytes, 1000);
            Pipeline::Config config;
            config.contentType = type;
            Pipeline pipeline(source, config);
            const Pipeline::OpenResult result = pipeline.open();
            return std::make_pair(result, pipeline.format());
        };
        Bytes opus = {'O', 'g', 'g', 'S', 0, 2};
        opus.resize(28, 0);
        for (char c : std::string("OpusHead"))
        {
            opus.push_back(static_cast<uint8_t>(c));
        }
        opus.resize(80, 0);
        require(open_with(opus, "audio/ogg") == std::make_pair(Pipeline::OpenResult::Unsupported, Format::OggOpus), "opus is silent");
        Bytes adts(200, 0x55);
        adts[0] = 0xFF;
        adts[1] = 0xF1;
        require(open_with(adts, "audio/aacp") == std::make_pair(Pipeline::OpenResult::Unsupported, Format::Aac), "aac is silent");
        Bytes page(200, 'x');
        require(open_with(page, "text/html").first == Pipeline::OpenResult::Unsupported, "a web page is not music");
        require(open_with(Bytes(), "audio/mpeg").first == Pipeline::OpenResult::End, "nothing at all");

        {
            MemorySource source(Bytes(), 10, ChunkSource::Status::Error);
            Pipeline pipeline(source, Pipeline::Config());
            require(pipeline.open() == Pipeline::OpenResult::Error, "an error before the first byte");
        }
        {
            MemorySource aborting(mp3Fixture(), 10, ChunkSource::Status::End, 1);
            Pipeline pipeline(aborting, Pipeline::Config());
            require(pipeline.open() == Pipeline::OpenResult::Aborted, "stopped while connecting");
        }
        // Cut off in the middle of the data: the decoder ends at what it has; an error or a stop is reported
        {
            Bytes half(mp3Fixture());
            half.resize(half.size() / 2);
            MemorySource source(half, 100);
            Pipeline::Config config;
            config.targetRate = 22050;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens");
            std::vector<float> frames;
            require(decodeAll(pipeline, frames) && !frames.empty(), "a cut file ends cleanly with what it had");
        }
        {
            MemorySource source(mp3Fixture(), 100, ChunkSource::Status::Error);
            Pipeline::Config config;
            config.targetRate = 22050;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens");
            std::vector<float> frames;
            Pipeline::Step last = Pipeline::Step::Frames;
            for (int i = 0; i < 100000 && last == Pipeline::Step::Frames; ++i)
            {
                last = pipeline.decode(frames);
            }
            require(last == Pipeline::Step::Error, "a connection error is an error, not an end");
        }
        {
            const Bytes ogg = chainedOgg();
            MemorySource source(ogg, 100, ChunkSource::Status::End, ogg.size() / 2);
            Pipeline::Config config;
            config.targetRate = 48000;
            Pipeline pipeline(source, config);
            require(pipeline.open() == Pipeline::OpenResult::Ok, "opens");
            std::vector<float> frames;
            Pipeline::Step last = Pipeline::Step::Frames;
            for (int i = 0; i < 100000 && last == Pipeline::Step::Frames; ++i)
            {
                last = pipeline.decode(frames);
            }
            require(last == Pipeline::Step::Aborted, "a stop in the middle of a stream is reported as a stop");
        }
    }

    // Surround folds to stereo without clipping; mono is on both channels
    template<> template<>
    void music_pipeline_object_t::test<7>()
    {
        const float ones[4] = {1.f, 1.f, 1.f, 1.f};
        const float zeros[4] = {0.f, 0.f, 0.f, 0.f};
        for (unsigned channels = 1; channels <= 8; ++channels)
        {
            const float* planar[8];
            for (unsigned c = 0; c < 8; ++c)
            {
                planar[c] = ones;
            }
            std::vector<float> out;
            require(foldToStereo(planar, 4, channels, out) && out.size() == 8, "folds");
            for (float sample : out)
            {
                // full scale in every channel stays at or below full scale (an LFE-less sum is exactly 1)
                require(sample <= 1.0001f && sample > 0.5f, "no clipping");
            }
        }
        // Only the centre of a 5.1 stream (Vorbis order FL C FR BL BR LFE): equal in both, below full scale
        const float* centre[6] = {zeros, ones, zeros, zeros, zeros, zeros};
        std::vector<float> out;
        require(foldToStereo(centre, 4, 6, out), "folds the centre");
        require(out[0] == out[1] && out[0] > 0.2f && out[0] < 0.4f, "centre in both channels");
        // Only the front left: only the left
        const float* left[6] = {ones, zeros, zeros, zeros, zeros, zeros};
        out.clear();
        require(foldToStereo(left, 4, 6, out) && out[0] > 0.3f && out[1] == 0.f, "front left stays left");
        std::vector<float> none;
        require(!foldToStereo(left, 4, 0, none) && !foldToStereo(left, 4, 9, none), "channel counts outside 1 to 8");
    }
}
