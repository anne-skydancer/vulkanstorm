// Headless adapter test on SoLoud's null backend: no sound device is opened.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "llaudioengine_soloud.h"
#include "llstreamingaudio.h"
#include "llstreamingaudio_soloud.h"
#include "llmusicvoice.h"
#include "llmusicsession.h"

#include "../test/lltut.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        tut::fail(message);
    }
}

static bool near_to(float a, float b)
{
    return std::abs(a - b) < 0.0001f;
}

struct LLSoLoudTestAccess
{
    // The layout is whatever setSpeakerLayout() stored before init, as at viewer startup
    static void init(LLAudioEngine_SoLoud& engine)
    {
        engine.LLAudioEngine::init(nullptr, "SoLoud headless test");
        engine.mBackendId = SoLoud::Soloud::NULLDRIVER;
        engine.sSoloud = new SoLoud::Soloud();
        require(engine.startBackend(), "null backend init");
    }

    static void initChannels(LLAudioEngine_SoLoud& engine, unsigned int channels)
    {
        engine.mRequestedChannels = channels;
        init(engine);
    }

    static bool tryInitChannels(LLAudioEngine_SoLoud& engine, unsigned int channels)
    {
        engine.LLAudioEngine::init(nullptr, "SoLoud headless test");
        engine.mBackendId = SoLoud::Soloud::NULLDRIVER;
        engine.mRequestedChannels = channels;
        engine.sSoloud = new SoLoud::Soloud();
        const bool started = engine.startBackend();
        delete engine.sSoloud;
        engine.sSoloud = nullptr;
        engine.sBackendReady = false;
        engine.shutdown(); // frees the listener
        return started;
    }

    static unsigned int requestedChannels(const LLAudioEngine_SoLoud& engine) { return engine.mRequestedChannels; }
    static void applyChannels(LLAudioEngine_SoLoud& engine, unsigned int channels) { engine.applyRequestedChannels(channels); }
    static SoLoud::handle windHandle(const LLAudioEngine_SoLoud& engine) { return engine.mWindHandle; }
    static SoLoud::handle exemptVoice(const LLAudioEngine_SoLoud& engine) { return engine.mExemptVoice; }
    static void setChannel(LLAudioEngine_SoLoud& engine, unsigned int index, LLAudioChannel* channel)
    {
        engine.mChannels[index] = channel;
    }

    // The music player with a stream of its own making instead of a network session
    static void injectStream(LLStreamingAudio_SoLoud& player, std::shared_ptr<LLMusicStream> stream, unsigned rate)
    {
        player.mStream = stream;
        player.mSessionRate = rate;
        player.mPlayUrl = "test";
        player.createVoice();
    }
    static SoLoud::handle playerVoice(const LLStreamingAudio_SoLoud& player) { return player.mVoice; }
    // A session that was never started: the player has a stream and a URL, as while connecting
    static void injectSession(LLStreamingAudio_SoLoud& player, std::shared_ptr<LLMusicStream> stream, unsigned rate)
    {
        LLMusicSession::Config config;
        config.url = "http://127.0.0.1:1/unused";
        player.mURL = config.url;
        player.mSession.reset(new LLMusicSession(config, stream));
        injectStream(player, stream, rate);
    }
    static size_t dyingVoices(const LLStreamingAudio_SoLoud& player) { return player.mDying.size(); }

    static void commit(LLAudioEngine_SoLoud& engine)
    {
        engine.mListenerp->commitDeferredChanges();
    }

    static void retainBuffer(LLAudioEngine_SoLoud& engine, LLAudioBuffer* buffer)
    {
        engine.mBuffers[0] = buffer;
    }

    static void restart(LLAudioEngine_SoLoud& engine)
    {
        require(engine.reinitBackend(), "null backend restart");
    }

    static void unavailable(LLAudioEngine_SoLoud& engine)
    {
        engine.sBackendReady = false;
        engine.mDeviceListTimer.reset();
    }
};

class TestStream : public LLStreamingAudioInterface
{
public:
    void start(const std::string&) override {}
    void stop() override {}
    void pause(int) override {}
    void update() override { ++updates; }
    int isPlaying() override { return 1; }
    void setGain(F32) override {}
    F32 getGain() override { return 1.f; }
    std::string getURL() override { return {}; }
    unsigned int updates = 0;
};

class TestBuffer : public LLAudioBufferSoLoud
{
public:
    SoLoud::Wav& wav() { return mWav; }

    TestBuffer()
    {
        std::vector<float> waveform(512, 0.1f);
        require(mWav.loadRawWave(waveform.data(), static_cast<unsigned int>(waveform.size()), 44100.f, 1, true) == SoLoud::SO_NO_ERROR,
                "synthetic buffer");
        mWav.set3dAttenuation(SoLoud::AudioSource::INVERSE_DISTANCE, 1.f);
    }
};

class TestChannel : public LLAudioChannelSoLoud
{
public:
    using LLAudioChannelSoLoud::play;
    using LLAudioChannelSoLoud::playSynced;
    using LLAudioChannelSoLoud::cleanup;
    using LLAudioChannelSoLoud::isPlaying;
    using LLAudioChannelSoLoud::update3DPosition;
    using LLAudioChannelSoLoud::updateLoop;

    void bind(LLAudioSource& source, LLAudioBuffer& buffer)
    {
        mCurrentSourcep = &source;
        mCurrentBufferp = &buffer;
    }

    SoLoud::handle handle() const { return mHandle; }
    bool looped() const { return mLoopedThisFrame; }
};

// Owns what a test hangs on the engine and the global, so a failed require leaves nothing dangling or leaked:
// gAudiop, a stack channel in slot 0 and a stack buffer in buffer slot 0 are detached, then the engine shuts down.
class EngineGuard
{
public:
    explicit EngineGuard(LLAudioEngine_SoLoud& engine) : mEngine(engine) { gAudiop = &engine; }
    ~EngineGuard() { shutdown(); }
    EngineGuard(const EngineGuard&) = delete;
    EngineGuard& operator=(const EngineGuard&) = delete;

    void borrowChannel(LLAudioChannel* channel)
    {
        LLSoLoudTestAccess::setChannel(mEngine, 0, channel);
        mChannelBorrowed = true;
    }
    void borrowBuffer(LLAudioBuffer* buffer)
    {
        LLSoLoudTestAccess::retainBuffer(mEngine, buffer);
        mBufferBorrowed = true;
    }
    void shutdown()
    {
        if (mDown)
        {
            return;
        }
        mDown = true;
        if (mChannelBorrowed)
        {
            LLSoLoudTestAccess::setChannel(mEngine, 0, nullptr);
        }
        if (mBufferBorrowed)
        {
            LLSoLoudTestAccess::retainBuffer(mEngine, nullptr);
        }
        mEngine.shutdown();
        gAudiop = nullptr;
    }

private:
    LLAudioEngine_SoLoud& mEngine;
    bool mChannelBorrowed = false;
    bool mBufferBorrowed = false;
    bool mDown = false;
};

// The whole adapter on the null backend at one channel count
static void run_channel_case(unsigned int channels)
{
    LLAudioEngine_SoLoud engine;
    EngineGuard guard(engine);
    LLSoLoudTestAccess::initChannels(engine, channels);
    auto* soloud = engine.getSoloud();
    require(soloud && soloud->getBackendId() == SoLoud::Soloud::NULLDRIVER, "no physical device");
    require(soloud->getBackendChannels() == channels, "channel count reaches the mixer");
    require(soloud->getGlobalVolume() == 1.f, "global volume stays 1");
    require(engine.getVoiceMasterGain() == 0.f, "startup must be silent");
    std::unique_ptr<LLStreamingAudioInterface> player(engine.createDefaultStreamingAudioImpl());
    require(player && player->hasAudioFade() && player->isPlaying() == 0, "the SoLoud music player");
    engine.setMasterGain(0.5f);
    require(soloud->getGlobalVolume() == 1.f, "master gain is per voice");
    require(engine.getVoiceMasterGain() == 0.5f, "master gain");

    engine.setListener(LLVector3::zero, LLVector3(1.f, 2.f, 3.f),
                       LLVector3(0.f, 0.f, 1.f), LLVector3(1.f, 0.f, 0.f));
    LLSoLoudTestAccess::commit(engine);
    require(soloud->m3dVelocity[0] == 1.f && soloud->m3dVelocity[2] == 3.f, "listener velocity");

    require(engine.initWind(), "wind initialization");
    engine.enableWind(true);
    engine.updateWind(LLVector3(5.f, 0.f, 0.f), 0.f);
    const unsigned int frames = 1024;
    std::vector<float> samples(frames * channels + 2, 12345.f);
    soloud->mix(samples.data() + 1, frames);
    require(samples.front() == 12345.f && samples.back() == 12345.f, "mix bounds");
    for (unsigned int sample = 1; sample <= frames * channels; ++sample)
    {
        require(std::isfinite(samples[sample]), "finite wind output");
    }
    engine.cleanupWind();
    require(soloud->getVoiceCount() == 0, "wind retirement");
    {
        TestBuffer buffer;
        LLAudioSource source(LLUUID::null, LLUUID::null, 0.8f);
        source.setLoop(true);
        source.setPositionGlobal(LLVector3d(10.0, 0.0, 0.0));
        TestChannel master;
        master.bind(source, buffer);
        master.setSecondaryGain(0.5f);
        engine.setRolloffFactor(2.f);
        engine.setDopplerFactor(0.f);
        master.play();
        require(master.isPlaying() && soloud->getLooping(master.handle()), "looping channel start");
        // source 0.8 x category 0.5 x master 0.5
        require(near_to(soloud->getVolume(master.handle()), 0.2f), "category and master gain at start");
        require(near_to(soloud->getOverallVolume(master.handle()), 0.2f / 19.f),
                "rolloff committed before unpause");
        master.setSecondaryGain(0.25f);
        engine.setRolloffFactor(1.f);
        master.update3DPosition();
        LLSoLoudTestAccess::commit(engine);
        require(near_to(soloud->getOverallVolume(master.handle()), 0.01f),
                "live category gain and rolloff");
        soloud->mix(samples.data() + 1, frames);
        master.updateLoop();
        require(master.looped(), "loop completion detection");
        TestChannel slave;
        slave.bind(source, buffer);
        slave.playSynced(&master);
        require(slave.isPlaying(), "synchronized channel start");
        source.setLoop(false);
        master.update3DPosition();
        require(!soloud->getLooping(master.handle()), "loop toggle");
        master.cleanup();
        slave.cleanup();
        require(!master.isPlaying() && !slave.isPlaying(), "channel handle retirement");
    }
    require(soloud->getVoiceCount() == 0, "buffer destruction retires faded voices");
    engine.enableWind(false);
    auto* retained_buffer = new TestBuffer();
    LLSoLoudTestAccess::retainBuffer(engine, retained_buffer);
    for (unsigned int restart = 0; restart < 5; ++restart)
    {
        const auto voice = soloud->play(retained_buffer->wav());
        require(soloud->isValidVoiceHandle(voice), "retained WAV playback");
        LLSoLoudTestAccess::restart(engine);
        soloud = engine.getSoloud();
        require(soloud->getVoiceCount() == 0, "restart retires old voices");
        require(retained_buffer->wav().mSoloud == nullptr && retained_buffer->wav().mAudioSourceID == 0,
                "restart detaches WAV ownership and source IDs");
        require(soloud->getGlobalVolume() == 1.f, "restart keeps the global volume at 1");
        require(engine.getVoiceMasterGain() == 0.5f, "restart keeps the master gain");
        require(soloud->getBackendChannels() == channels, "restart keeps the layout");
    }
    auto* stream = new TestStream();
    engine.setStreamingAudioImpl(stream);
    LLSoLoudTestAccess::unavailable(engine);
    engine.idle();
    require(stream->updates == 1, "media updates survive unavailable effects device");
    guard.shutdown();
    require(engine.getSoloud() == nullptr, "engine retirement");
}

namespace tut
{
    struct soloud_adapter_test
    {
    };
    typedef test_group<soloud_adapter_test> soloud_adapter_group_t;
    typedef soloud_adapter_group_t::object soloud_adapter_object_t;
    tut::soloud_adapter_group_t soloud_adapter_instance("LLAudioEngine_SoLoud");

    // Null backend at every channel count SoLoud accepts, 3 (2.1) and 5 (4.1) included
    template<> template<>
    void soloud_adapter_object_t::test<1>()
    {
        for (const unsigned int channels : {1u, 2u, 3u, 4u, 5u, 6u, 8u})
        {
            run_channel_case(channels);
        }
    }

    // 7 channels is no layout: SoLoud rejects it, and no setting maps to it
    template<> template<>
    void soloud_adapter_object_t::test<2>()
    {
        LLAudioEngine_SoLoud engine;
        require(!LLSoLoudTestAccess::tryInitChannels(engine, 7), "7 channels are rejected");
        for (const S32 layout : {-1, 0, 21, 40, 41, 51, 71, 99, -7})
        {
            require(LLAudioEngine_SoLoud::channelsForLayout(layout) != 7, "no setting maps to 7 channels");
        }
    }

    // The stored setting -> SoLoud's requested count, applied before init and at once afterwards
    template<> template<>
    void soloud_adapter_object_t::test<3>()
    {
        require(LLAudioEngine_SoLoud::channelsForLayout(-1) == 0, "Automatic is 0");
        require(LLAudioEngine_SoLoud::channelsForLayout(0) == 2, "Stereo is 2");
        require(LLAudioEngine_SoLoud::channelsForLayout(21) == 3, "2.1 is 3");
        require(LLAudioEngine_SoLoud::channelsForLayout(40) == 4, "Quad is 4");
        require(LLAudioEngine_SoLoud::channelsForLayout(41) == 5, "4.1 is 5");
        require(LLAudioEngine_SoLoud::channelsForLayout(51) == 6, "5.1 is 6");
        require(LLAudioEngine_SoLoud::channelsForLayout(71) == 8, "7.1 is 8");
        require(LLAudioEngine_SoLoud::channelsForLayout(99) == 0, "an unknown value is Automatic");

        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        engine.setSpeakerLayout(41); // before init(), as llstartup does
        require(LLSoLoudTestAccess::requestedChannels(engine) == 5, "layout stored before init");
        LLSoLoudTestAccess::init(engine);
        require(engine.getSoloud()->getBackendChannels() == 5, "the first open uses the layout");

        engine.setSpeakerLayout(51); // a running engine restarts at once
        require(engine.getSoloud() && engine.getSoloud()->getBackendChannels() == 6, "layout applied at once");
        engine.setSpeakerLayout(51);
        require(engine.getSoloud()->getBackendChannels() == 6, "the same layout changes nothing");

        // A device change restarts the backend and keeps the layout
        LLSoLoudTestAccess::restart(engine);
        require(engine.getSoloud()->getBackendChannels() == 6, "restart keeps the layout");

        // A layout that cannot be opened is restored
        LLSoLoudTestAccess::applyChannels(engine, 7);
        require(LLSoLoudTestAccess::requestedChannels(engine) == 6, "failed layout restores the previous one");
        require(engine.getSoloud() && engine.getSoloud()->getBackendChannels() == 6, "previous layout reopened");

        guard.shutdown();

        // Automatic requests 0 (the null backend itself cannot open 0 channels, so only the request is checked)
        LLAudioEngine_SoLoud automatic;
        automatic.setSpeakerLayout(-1);
        require(LLSoLoudTestAccess::requestedChannels(automatic) == 0, "Automatic requests 0");
    }

    // Master gain and both mute reasons are applied per voice; the global volume stays 1
    template<> template<>
    void soloud_adapter_object_t::test<4>()
    {
        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        TestBuffer buffer;
        guard.borrowBuffer(&buffer); // a restart detaches its sources
        LLAudioSource source(LLUUID::null, LLUUID::null, 0.8f);
        source.setLoop(true);
        TestChannel channel;
        channel.bind(source, buffer);
        guard.borrowChannel(&channel);

        // Started before the first gain: silent, then audible
        require(engine.getVoiceMasterGain() == 0.f && engine.getVoiceMasterGain(true) == 0.f, "silent before the first gain");
        channel.play();
        require(channel.isPlaying() && soloud->getVolume(channel.handle()) == 0.f, "a voice started before the first gain is silent");
        engine.setMasterGain(0.5f);
        require(near_to(soloud->getVolume(channel.handle()), 0.4f), "...and audible once the gain is set");
        channel.cleanup();
        channel.bind(source, buffer); // cleanup() unbinds

        // Started while user-muted: silent, then audible
        engine.setMuted(true, false);
        channel.play();
        require(channel.isPlaying() && soloud->getVolume(channel.handle()) == 0.f, "a voice started while muted is silent");
        engine.setMuted(false, false);
        require(near_to(soloud->getVolume(channel.handle()), 0.4f), "...and audible after the unmute");
        channel.cleanup();
        channel.bind(source, buffer); // cleanup() unbinds

        engine.enableWind(true);
        require(LLSoLoudTestAccess::windHandle(engine) != 0, "wind");
        const SoLoud::handle exempt = soloud->play(buffer.wav());
        engine.setProgressMuteExemptVoice(exempt);
        channel.play();
        require(channel.isPlaying(), "channel playing");

        auto check = [&](float regular, float exempt_gain, const char* what)
        {
            require(soloud->getGlobalVolume() == 1.f, what);
            require(near_to(soloud->getVolume(channel.handle()), 0.8f * regular), what);
            // Wind is switched off while muted, as before, and comes back at the current gain
            const SoLoud::handle wind = LLSoLoudTestAccess::windHandle(engine);
            require(regular == 0.f ? wind == 0 : (wind != 0 && near_to(soloud->getVolume(wind), regular)), what);
            require(near_to(soloud->getVolume(exempt), exempt_gain), what);
        };
        check(0.5f, 1.f, "master gain reaches every voice, the exempt voice has only the mute factor");

        engine.setMasterGain(0.25f);
        check(0.25f, 1.f, "master gain change reaches live voices");

        // The user mute silences everything, the exempt voice included
        engine.setMuted(true, false);
        require(engine.getMuted() && engine.getUserMuted(), "user mute");
        check(0.f, 0.f, "user mute");
        engine.setMuted(false, false);
        check(0.25f, 1.f, "unmute");

        // The progress screen silences every voice except the exempt one
        engine.setMuted(false, true);
        require(engine.getMuted() && !engine.getUserMuted(), "progress mute");
        check(0.f, 1.f, "progress-view mute spares the exempt voice");
        engine.setMasterGain(0.75f); // the exempt voice does not take the master gain at all
        check(0.f, 1.f, "master gain change during the progress screen");
        engine.setMuted(true, true);
        check(0.f, 0.f, "both reasons");
        engine.setMuted(false, true);
        check(0.f, 1.f, "user mute lifted during the progress screen");
        engine.setMuted(false, false);
        check(0.75f, 1.f, "progress screen gone");

        // The one-argument form is the user mute
        engine.setMuted(true);
        check(0.f, 0.f, "one-argument mute");
        engine.setMuted(false);
        check(0.75f, 1.f, "one-argument unmute");

        // A restart drops the exempt handle; new voices read the current gain
        LLSoLoudTestAccess::restart(engine);
        soloud = engine.getSoloud();
        require(LLSoLoudTestAccess::exemptVoice(engine) == 0, "restart drops the exempt voice");
        engine.enableWind(false);
        engine.enableWind(true);
        require(near_to(soloud->getVolume(LLSoLoudTestAccess::windHandle(engine)), 0.75f), "wind gain after restart");
    }

    // A 2D (forced priority: UI and preview) voice takes the master gain and both mute reasons too
    template<> template<>
    void soloud_adapter_object_t::test<5>()
    {
        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        TestBuffer buffer;
        guard.borrowBuffer(&buffer);
        LLAudioSource source(LLUUID::null, LLUUID::null, 0.8f);
        source.setForcedPriority(true);
        source.setLoop(true);
        TestChannel channel;
        channel.bind(source, buffer);
        guard.borrowChannel(&channel);

        engine.setMasterGain(0.5f);
        channel.play();
        require(channel.isPlaying(), "2D voice playing");
        require(near_to(soloud->getVolume(channel.handle()), 0.4f), "2D voice master gain");
        engine.setMasterGain(0.25f);
        require(near_to(soloud->getVolume(channel.handle()), 0.2f), "2D voice follows a master gain change");
        engine.setMuted(true, false);
        require(soloud->getVolume(channel.handle()) == 0.f, "2D voice user mute");
        engine.setMuted(false, true);
        require(soloud->getVolume(channel.handle()) == 0.f, "2D voice progress mute");
        engine.setMuted(false, false);
        require(near_to(soloud->getVolume(channel.handle()), 0.2f), "2D voice unmuted");
    }

    // A one-shot 3D sound that ends while muted still retires: an inaudible voice keeps ticking
    template<> template<>
    void soloud_adapter_object_t::test<6>()
    {
        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        TestBuffer buffer;
        guard.borrowBuffer(&buffer);
        LLAudioSource source(LLUUID::null, LLUUID::null, 0.8f);
        source.setLoop(false);
        source.setPositionGlobal(LLVector3d(5.0, 0.0, 0.0));
        TestChannel channel;
        channel.bind(source, buffer);
        guard.borrowChannel(&channel);

        engine.setMasterGain(0.5f);
        engine.setMuted(true, false);
        channel.play();
        require(channel.isPlaying(), "one-shot started while muted");
        std::vector<float> samples(1024 * 2);
        for (unsigned int round = 0; round < 4 && channel.isPlaying(); ++round)
        {
            soloud->mix(samples.data(), 1024);
            LLSoLoudTestAccess::commit(engine);
        }
        require(!channel.isPlaying(), "a muted one-shot retires");
    }

    // The log line for what the package opened
    template<> template<>
    void soloud_adapter_object_t::test<7>()
    {
        using SoLoud::SoloudSpeakerLayout;
        auto make = [](unsigned int requested, std::vector<unsigned char> map, unsigned int channels,
                       std::vector<unsigned int> route)
        {
            SoloudSpeakerLayout layout = {};
            layout.requested = requested;
            layout.deviceChannels = static_cast<unsigned int>(map.size());
            for (size_t i = 0; i < map.size(); ++i)
            {
                layout.deviceMap[i] = map[i];
            }
            layout.channels = channels;
            for (size_t i = 0; i < route.size(); ++i)
            {
                layout.route[i] = route[i];
            }
            return layout;
        };
        const unsigned char FL = 2, FR = 3, FC = 4, LFE = 5, BL = 6, BR = 7, SL = 11, SR = 12;
        auto line = [](const SoloudSpeakerLayout& layout) { return LLAudioEngine_SoLoud::describeSpeakerLayout(layout); };

        // Standard 7.1 (FL FR FC LFE BL BR SL SR on the device): SoLoud's 8 is FL FR FC LFE SL SR BL BR, no swap
        require(line(make(0, {FL, FR, FC, LFE, BL, BR, SL, SR}, 8, {0, 1, 2, 3, 6, 7, 4, 5}))
                    == "Speaker layout: requested automatic, device FL FR FC LFE BL BR SL SR, using 7.1",
                "standard 7.1 has no swap note");
        // 5.1 on side speakers (device FL FR FC LFE SL SR)
        require(line(make(5, {FL, FR, FC, LFE, SL, SR}, 5, {0, 1, 3, 4, 5}))
                    == "Speaker layout: requested 4.1, device FL FR FC LFE SL SR, using 4.1 (rears on the side speakers)",
                "4.1 on side speakers");
        require(line(make(6, {FL, FR, FC, LFE, SL, SR}, 6, {0, 1, 2, 3, 4, 5}))
                    == "Speaker layout: requested 5.1, device FL FR FC LFE SL SR, using 5.1 (rears on the side speakers)",
                "5.1 on side speakers");
        // 5.1 on rear speakers
        require(line(make(6, {FL, FR, FC, LFE, BL, BR}, 6, {0, 1, 2, 3, 4, 5}))
                    == "Speaker layout: requested 5.1, device FL FR FC LFE BL BR, using 5.1",
                "5.1 on rear speakers");
        // 7.1 on a device whose pairs are swapped: the sides land on the rears
        require(line(make(8, {FL, FR, FC, LFE, SL, SR, BL, BR}, 8, {0, 1, 2, 3, 6, 7, 4, 5}))
                    .find("(rears on the side speakers)") != std::string::npos,
                "7.1 with the pairs swapped");
        // Quad, 2.1, stereo
        require(line(make(4, {FL, FR, BL, BR}, 4, {0, 1, 2, 3}))
                    == "Speaker layout: requested quad, device FL FR BL BR, using quad", "quad");
        require(line(make(3, {FL, FR, LFE}, 3, {0, 1, 2}))
                    == "Speaker layout: requested 2.1, device FL FR LFE, using 2.1", "2.1");
        require(line(make(6, {FL, FR}, 2, {0, 1}))
                    == "Speaker layout: requested 5.1, device FL FR, using stereo", "5.1 on headphones");
        // A device with AUX channels, 7.1.4-like: the extra channels are named, SoLoud drives the first eight
        require(line(make(0, {FL, FR, FC, LFE, BL, BR, SL, SR, 20, 21}, 8, {0, 1, 2, 3, 6, 7, 4, 5}))
                    == "Speaker layout: requested automatic, device FL FR FC LFE BL BR SL SR AUX0 AUX1, using 7.1",
                "AUX channels are named");
    }
    // The music voice: exempt from the progress mute, user mute applies, and the master volume is applied once
    // (the viewer gives the stream master x music; the engine adds only the mute factor)
    template<> template<>
    void soloud_adapter_object_t::test<8>()
    {
        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        const unsigned rate = static_cast<unsigned>(soloud->getBackendSamplerate());
        std::unique_ptr<LLStreamingAudio_SoLoud> player(new LLStreamingAudio_SoLoud(&engine));
        auto stream = std::make_shared<LLMusicStream>(static_cast<size_t>(rate) * 2);
        {
            // Up to 2.9 seconds, as much as the ring holds (its size is a power of two, whatever the device rate)
            const size_t frames = (std::min)(static_cast<size_t>(rate) * 29 / 10, stream->ring.writableFrames());
            std::vector<float> loud(frames * 2, 0.1f); // low, so that SoLoud's soft clip stays linear
            require(stream->ring.write(loud.data(), frames) == frames, "ring filled");
        }
        stream->producerDone.store(false);

        const float master = 0.5f;
        const float music = 0.8f;
        engine.setMuted(false, false);
        player->setAudioHardMute(false);

        auto level = [&]() {
            std::vector<float> samples(2048 * 2);
            for (int i = 0; i < 4; ++i)
            {
                soloud->mix(samples.data(), 2048); // the voice ramps in over 10 ms; the last buffer is steady
            }
            return samples[2 * 2047];
        };
        auto close = [](float a, float b) { return std::fabs(a - b) <= 0.03f * std::fabs(b) + 1e-6f; };

        // The reference: master 1 and music 1 (SoLoud's own centre pan and clip scale the output)
        engine.setMasterGain(1.f);
        player->setGain(1.f);
        LLSoLoudTestAccess::injectStream(*player, stream, rate);
        const SoLoud::handle voice = LLSoLoudTestAccess::playerVoice(*player);
        require(voice != 0 && soloud->isValidVoiceHandle(voice), "the music voice exists");
        require(LLSoLoudTestAccess::exemptVoice(engine) == voice, "registered as exempt from the progress mute");
        const float reference = level();
        require(reference > 0.01f, "the voice is audible");

        // What audio_update_volume passes: master x music. Applied once: 0.4 of the reference, not 0.2
        engine.setMasterGain(master);
        player->setGain(master * music);
        const float want = 0.4f * reference;
        require(close(level(), want), "master 0.5 x music 0.8 reaches the output as 0.4 of the reference, not 0.2");
        require(near_to(soloud->getVolume(voice), 1.f), "the engine adds no master factor to the music voice");
        engine.setMuted(false, true);
        require(close(level(), want), "the progress screen does not touch the music");
        engine.setMuted(true, false);
        require(near_to(level(), 0.f), "the user mute silences it");
        engine.setMuted(false, false);
        require(close(level(), want), "unmuted");

        // A mixer restart: the same ring continues on a new voice, exempt again
        LLSoLoudTestAccess::restart(engine);
        soloud = engine.getSoloud();
        const SoLoud::handle next = LLSoLoudTestAccess::playerVoice(*player);
        require(next != 0 && soloud->isValidVoiceHandle(next), "a new voice after the restart");
        require(LLSoLoudTestAccess::exemptVoice(engine) == next, "exempt again");
        require(close(level(), want), "same level after the restart");
    }

    // A voice that dies while the mixer runs on another thread: the stream outlives the voice (ASan and TSan
    // would catch the device thread reading a freed ring)
    template<> template<>
    void soloud_adapter_object_t::test<9>()
    {
        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        const unsigned rate = static_cast<unsigned>(soloud->getBackendSamplerate());
        std::atomic<bool> running{true};
        std::thread mixer([&]() {
            std::vector<float> samples(256 * 2);
            while (running.load())
            {
                soloud->mix(samples.data(), 256); // what the device thread does
            }
        });
        for (int round = 0; round < 20; ++round)
        {
            std::unique_ptr<LLStreamingAudio_SoLoud> player(new LLStreamingAudio_SoLoud(&engine));
            std::weak_ptr<LLMusicStream> watch[2];
            // Two voices die about 60 ms apart (they live 100 ms): the first expires while the second is still
            // dying, and each stream is owned by its dying voice alone
            for (int voice = 0; voice < 2; ++voice)
            {
                auto stream = std::make_shared<LLMusicStream>(static_cast<size_t>(rate) * 2);
                std::vector<float> data(static_cast<size_t>(rate), 0.5f);
                stream->ring.write(data.data(), data.size() / 2);
                watch[voice] = stream;
                LLSoLoudTestAccess::injectStream(*player, stream, rate);
                stream.reset();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                player->stop(); // the voice declicks for a moment and the player lets go of the stream
                require(LLSoLoudTestAccess::dyingVoices(*player) == static_cast<size_t>(voice + 1), "the voice is dying");
                if (voice == 0)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(60));
                }
            }
            for (int wait = 0; wait < 400 && LLSoLoudTestAccess::dyingVoices(*player) != 0; ++wait)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                player->update();
            }
            require(LLSoLoudTestAccess::dyingVoices(*player) == 0, "the dying voices are gone");
            require(watch[0].expired() && watch[1].expired(), "each stream is released after its voice");
        }
        running = false;
        mixer.join();
    }

    // A mixer that gives no voice must not leave a fade pending forever (the viewer would wait in FADE_OUT)
    template<> template<>
    void soloud_adapter_object_t::test<10>()
    {
        LLAudioEngine_SoLoud engine;
        EngineGuard guard(engine);
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        const unsigned rate = static_cast<unsigned>(soloud->getBackendSamplerate());

        // Take every voice of the mixer, protected so that none can be stolen
        LLMusicControl filler_control;
        LLMusicStream filler_stream(1024);
        LLMusicVoiceSource filler(filler_control, filler_stream, rate);
        std::vector<SoLoud::handle> taken;
        for (int i = 0; i < 4096; ++i)
        {
            const SoLoud::handle handle = soloud->play(filler, 1.f, 0.f, true);
            if (!handle)
            {
                break;
            }
            soloud->setProtectVoice(handle, true);
            taken.push_back(handle);
        }
        require(!taken.empty() && soloud->play(filler, 1.f, 0.f, true) == 0, "the mixer is out of voices");

        std::unique_ptr<LLStreamingAudio_SoLoud> player(new LLStreamingAudio_SoLoud(&engine));
        auto stream = std::make_shared<LLMusicStream>(static_cast<size_t>(rate) * 2);
        LLSoLoudTestAccess::injectSession(*player, stream, rate);
        require(LLSoLoudTestAccess::playerVoice(*player) == 0, "no voice was given");
        require(player->beginAudioFade(0.f, 1.f), "a fade is accepted");
        require(player->getAudioFadeResult() == LLStreamingAudioInterface::AudioFadeResult::Failed,
                "the fade fails instead of waiting for a voice that does not exist");

        // Voices free up: the player gets one on its next try
        for (const SoLoud::handle handle : taken)
        {
            soloud->stop(handle);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        player->update();
        require(LLSoLoudTestAccess::playerVoice(*player) != 0, "the voice is created once the mixer has room");
        require(player->getAudioFadeResult() != LLStreamingAudioInterface::AudioFadeResult::Failed, "the fade is no longer failed");
        player.reset();
    }
}
