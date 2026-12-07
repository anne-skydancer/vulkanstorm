// Headless adapter test on SoLoud's null backend: no sound device is opened.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "llaudioengine_soloud.h"
#include "llstreamingaudio.h"

#include "../test/lltut.h"

#include <cmath>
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

// The whole adapter on the null backend at one channel count
static void run_channel_case(unsigned int channels)
{
    LLAudioEngine_SoLoud engine;
    gAudiop = &engine;
    LLSoLoudTestAccess::initChannels(engine, channels);
    auto* soloud = engine.getSoloud();
    require(soloud && soloud->getBackendId() == SoLoud::Soloud::NULLDRIVER, "no physical device");
    require(soloud->getBackendChannels() == channels, "channel count reaches the mixer");
    require(soloud->getGlobalVolume() == 1.f, "global volume stays 1");
    require(engine.getVoiceMasterGain() == 0.f, "startup must be silent");
    require(engine.createDefaultStreamingAudioImpl() == nullptr, "retain media plugin streaming");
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
    engine.shutdown();
    require(engine.getSoloud() == nullptr, "engine retirement");
    gAudiop = nullptr;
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
        gAudiop = &engine;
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

        engine.shutdown();
        gAudiop = nullptr;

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
        gAudiop = &engine;
        LLSoLoudTestAccess::initChannels(engine, 2);
        auto* soloud = engine.getSoloud();
        TestBuffer buffer;
        LLAudioSource source(LLUUID::null, LLUUID::null, 0.8f);
        source.setLoop(true);
        TestChannel channel;
        channel.bind(source, buffer);
        LLSoLoudTestAccess::setChannel(engine, 0, &channel);

        // Silent until a gain was set; the channel and the exempt voice both start at 0
        require(engine.getVoiceMasterGain() == 0.f && engine.getVoiceMasterGain(true) == 0.f, "silent before the first gain");
        engine.setMasterGain(0.5f);
        LLSoLoudTestAccess::retainBuffer(engine, &buffer); // a restart detaches its sources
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
        check(0.5f, 0.5f, "master gain reaches every voice");

        engine.setMasterGain(0.25f);
        check(0.25f, 0.25f, "master gain change reaches live voices");

        // The user mute silences everything, the exempt voice included
        engine.setMuted(true, false);
        require(engine.getMuted() && engine.getUserMuted(), "user mute");
        check(0.f, 0.f, "user mute");
        engine.setMuted(false, false);
        check(0.25f, 0.25f, "unmute");

        // The progress screen silences every voice except the exempt one
        engine.setMuted(false, true);
        require(engine.getMuted() && !engine.getUserMuted(), "progress mute");
        check(0.f, 0.25f, "progress-view mute spares the exempt voice");
        engine.setMasterGain(0.75f); // the exempt voice still follows the master gain while muted
        check(0.f, 0.75f, "master gain change during the progress screen");
        engine.setMuted(true, true);
        check(0.f, 0.f, "both reasons");
        engine.setMuted(false, true);
        check(0.f, 0.75f, "user mute lifted during the progress screen");
        engine.setMuted(false, false);
        check(0.75f, 0.75f, "progress screen gone");

        // The one-argument form is the user mute
        engine.setMuted(true);
        check(0.f, 0.f, "one-argument mute");
        engine.setMuted(false);
        check(0.75f, 0.75f, "one-argument unmute");

        // A restart drops the exempt handle; new voices read the current gain
        LLSoLoudTestAccess::restart(engine);
        soloud = engine.getSoloud();
        require(LLSoLoudTestAccess::exemptVoice(engine) == 0, "restart drops the exempt voice");
        engine.enableWind(false);
        engine.enableWind(true);
        require(near_to(soloud->getVolume(LLSoLoudTestAccess::windHandle(engine)), 0.75f), "wind gain after restart");

        LLSoLoudTestAccess::setChannel(engine, 0, nullptr);
        LLSoLoudTestAccess::retainBuffer(engine, nullptr);
        engine.shutdown();
        gAudiop = nullptr;
    }
}
