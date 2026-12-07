// The music voice's device-thread logic without a device: prebuffer gate, gain and mute smoothing, underrun
// ramps, and the sample-timed fade envelope with its results. The rate is 1000 Hz so that a second is 1000
// frames and the 10 ms smoothing is 10 frames.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "../test/lltut.h"

#include <cmath>
#include <memory>
#include <vector>

#include "../llmusicvoice.h"

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        tut::fail(message);
    }
}

static bool near_to(float a, float b, float tolerance = 1e-4f)
{
    return std::fabs(a - b) <= tolerance;
}

namespace
{

const unsigned RATE = 1000;
const float SIGNAL = 0.5f;

struct Rig
{
    LLMusicControl control;
    LLMusicStream stream{8192};
    std::unique_ptr<LLMusicVoiceInstance> voice;
    std::vector<float> left;
    std::vector<float> right;

    // The instance reads what the stream and control hold when it is made, as a voice made by the player does
    void start() { voice.reset(new LLMusicVoiceInstance(control, stream, RATE)); }

    void feed(size_t frames, float value = SIGNAL)
    {
        std::vector<float> data(frames * 2, value);
        require(stream.ring.write(data.data(), frames) == frames, "the ring has room");
    }

    void run(unsigned frames)
    {
        std::vector<float> buffer(frames * 2, 7.f);
        require(voice->getAudio(buffer.data(), frames, frames) == frames, "the voice always fills the buffer");
        left.insert(left.end(), buffer.begin(), buffer.begin() + frames);
        right.insert(right.end(), buffer.begin() + frames, buffer.end());
    }

    void fade(float target, float seconds)
    {
        control.fadeTarget.store(target);
        control.fadeSeconds.store(seconds);
        control.fadeSerial.store(control.fadeSerial.load() + 1);
    }

    // The biggest step between two neighbouring samples from..to
    float maxStep(size_t from, size_t to) const
    {
        float biggest = 0.f;
        for (size_t i = from + 1; i < to && i < left.size(); ++i)
        {
            biggest = std::fmax(biggest, std::fabs(left[i] - left[i - 1]));
        }
        return biggest;
    }
};

}

namespace tut
{
    struct music_voice_test
    {
    };
    typedef test_group<music_voice_test> music_voice_group_t;
    typedef music_voice_group_t::object music_voice_object_t;
    tut::music_voice_group_t music_voice_instance("LLMusicVoice");

    // Nothing plays before a second is buffered; then the start ramps in over 10 ms; both channels agree
    template<> template<>
    void music_voice_object_t::test<1>()
    {
        Rig rig;
        rig.start();
        rig.feed(999);
        rig.run(100);
        for (float sample : rig.left)
        {
            require(sample == 0.f, "silence below the prebuffer");
        }
        require(!rig.stream.heard.load(), "nothing heard yet");
        rig.feed(1);
        rig.run(60);
        require(rig.stream.heard.load(), "heard");
        require(near_to(rig.left[100], 0.05f) && near_to(rig.left[104], 0.25f), "the start ramps in over 10 ms");
        require(near_to(rig.left[130], SIGNAL) && near_to(rig.left[159], SIGNAL), "then the signal at full level");
        require(rig.left == rig.right, "both channels carry the same frames");
        require(rig.maxStep(0, rig.left.size()) < 0.0501f, "no step bigger than the ramp");
    }

    // Gain and the hard mute move over 10 ms, never as a step
    template<> template<>
    void music_voice_object_t::test<2>()
    {
        Rig rig;
        rig.start();
        rig.feed(6000);
        rig.run(50);
        rig.run(1000); // past the start, the ring still holds seconds
        const size_t base = rig.left.size();
        rig.control.hardMute.store(true);
        rig.run(40);
        require(near_to(rig.left[base - 1], SIGNAL), "full level before the mute");
        require(rig.left[base + 20] == 0.f && rig.left[base + 39] == 0.f, "muted");
        require(rig.maxStep(base - 1, base + 40) < 0.0501f, "the mute is not a step");
        rig.control.hardMute.store(false);
        rig.control.gain.store(0.5f);
        rig.run(40);
        require(near_to(rig.left[base + 79], 0.25f), "half gain");
        require(rig.maxStep(base + 39, base + 80) < 0.0501f, "unmute and gain are not a step");
    }

    // A fade runs sample by sample from where the level is and reports when it has arrived
    template<> template<>
    void music_voice_object_t::test<3>()
    {
        Rig rig;
        rig.start();
        rig.feed(6000);
        rig.run(1000);
        require(rig.stream.fadeDone.load() == 0 && near_to(rig.stream.level.load(), 1.f), "no fade yet");
        rig.fade(0.f, 0.1f); // 100 frames
        rig.run(50);
        require(near_to(rig.stream.level.load(), 0.5f) && rig.stream.fadeDone.load() == 0, "half way, not done");
        rig.run(60);
        require(rig.stream.fadeDone.load() == 1 && rig.stream.level.load() == 0.f, "done at the target");
        require(rig.left.back() == 0.f, "silent");
        // And back up, with a second request
        rig.fade(1.f, 0.1f);
        rig.run(40);
        require(near_to(rig.stream.level.load(), 0.4f) && rig.stream.fadeDone.load() == 1, "second fade under way");
        rig.run(70);
        require(rig.stream.fadeDone.load() == 2 && rig.stream.level.load() == 1.f, "second fade done");
        require(near_to(rig.left.back(), SIGNAL), "audible again");
    }

    // A fade to silence asked before any audio was heard is done at once
    template<> template<>
    void music_voice_object_t::test<4>()
    {
        Rig rig;
        rig.start();
        rig.fade(0.f, 5.f);
        rig.run(10);
        require(rig.stream.fadeDone.load() == 1 && rig.stream.level.load() == 0.f, "done at once");
        rig.feed(2000);
        rig.run(1500);
        for (float sample : rig.left)
        {
            require(sample == 0.f, "the stream plays at silence");
        }
    }

    // A fade up asked before the audio starts begins with the first audio frame (the login hold)
    template<> template<>
    void music_voice_object_t::test<5>()
    {
        Rig rig;
        rig.stream.level.store(0.f);          // what the player sets for a stream that starts with a pending fade
        rig.fade(1.f, 0.1f);
        rig.stream.fadeDone.store(0);
        rig.start();
        rig.run(300);                          // connecting: nothing to play, the fade has not started
        require(rig.stream.fadeDone.load() == 0 && rig.stream.level.load() == 0.f, "armed, not running");
        rig.feed(6000);
        rig.run(50);
        require(near_to(rig.stream.level.load(), 0.5f), "the ramp starts with the audio");
        rig.run(40);
        require(rig.stream.fadeDone.load() == 0, "not yet");
        rig.run(20);
        require(rig.stream.fadeDone.load() == 1 && rig.stream.level.load() == 1.f, "done");
    }

    // The ring runs dry: 10 ms to silence, a second of waiting, 10 ms back in; no step on the way
    template<> template<>
    void music_voice_object_t::test<6>()
    {
        Rig rig;
        rig.start();
        rig.feed(1100);
        rig.run(1300);
        require(rig.left[600] == SIGNAL, "playing");
        require(near_to(rig.left[1099], 0.f, 1e-6f) && rig.left[1250] == 0.f, "silent when dry");
        require(rig.maxStep(0, rig.left.size()) < 0.0501f, "the underrun is a ramp, not a step");
        rig.feed(500);
        rig.run(100);
        require(rig.left.back() == 0.f, "still waiting at half a second");
        rig.feed(500);
        rig.run(100);
        require(near_to(rig.left.back(), SIGNAL), "resumed at a second");
        require(rig.maxStep(1250, rig.left.size()) < 0.0501f, "the resume is a ramp");
    }

    // Once running, the envelope follows the output clock even while there is no audio
    template<> template<>
    void music_voice_object_t::test<7>()
    {
        Rig rig;
        rig.start();
        rig.feed(1000);
        rig.run(1100); // plays, then runs dry
        rig.fade(0.f, 0.2f);
        rig.run(150);
        require(rig.stream.fadeDone.load() == 0 && near_to(rig.stream.level.load(), 0.25f), "under way while starved");
        rig.run(100);
        require(rig.stream.fadeDone.load() == 1 && rig.stream.level.load() == 0.f, "done while starved");
    }

    // A finite stream plays out even when it is shorter than the prebuffer, then reports it is drained
    template<> template<>
    void music_voice_object_t::test<8>()
    {
        Rig rig;
        rig.start();
        rig.feed(300);
        rig.stream.producerDone.store(true);
        rig.run(500);
        require(near_to(rig.left[200], SIGNAL), "plays below the prebuffer once the producer is done");
        require(near_to(rig.left[299], SIGNAL), "no ramp down at the end of a finished stream");
        require(rig.left[300] == 0.f && rig.left[499] == 0.f, "then silence");
        require(rig.stream.drained.load(), "drained");

        Rig empty;
        empty.start();
        empty.stream.producerDone.store(true);
        empty.run(10);
        require(empty.stream.drained.load(), "a stream that produced nothing drains");
    }

    // The player's declick before it stops a voice, and a new voice on the same stream
    template<> template<>
    void music_voice_object_t::test<9>()
    {
        Rig rig;
        rig.start();
        rig.feed(6000);
        rig.run(1200);
        rig.stream.fadeOut.store(true);
        rig.run(30);
        require(rig.left.back() == 0.f, "faded to silence");
        require(rig.maxStep(1190, rig.left.size()) < 0.0501f, "the declick is a ramp");

        // A mixer restart: the next voice continues the stream. The finished fade does not run again, a
        // request the old voice never finished does.
        Rig again;
        again.start();
        again.feed(3000);
        again.run(1100);
        again.fade(0.f, 0.1f);
        again.run(120);
        require(again.stream.fadeDone.load() == 1 && again.stream.level.load() == 0.f, "faded out");
        again.voice.reset();
        again.start();
        again.run(10);
        require(again.stream.fadeDone.load() == 1 && again.stream.level.load() == 0.f, "the finished fade stays finished");
        again.fade(1.f, 0.1f); // the stream was heard: the ramp starts at once, even before the new voice plays
        again.run(40);
        require(near_to(again.stream.level.load(), 0.4f), "ramp from the old level");
    }
}
