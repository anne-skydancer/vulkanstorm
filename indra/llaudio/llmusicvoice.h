// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The SoLoud voice of the parcel music: a custom source whose instance reads the session's ring on the
// device thread. getAudio() reads atomics and the ring only: no lock, no allocation, no SoLoud call.
//
//   prebuffer gate   silence until a second of audio is in the ring (or the stream is complete)
//   underrun         10 ms fade to silence, wait for a second again, 10 ms fade back in
//   gain and mute    smoothed over 10 ms; the mute is the viewer's hard mute
//   fade envelope    sample-timed; starts at the first real audio frame; a fade to 0 asked before anything
//                    was heard completes at once; once started it follows the output clock through underruns

#ifndef LL_MUSICVOICE_H
#define LL_MUSICVOICE_H

#include <array>
#include <atomic>

#include "soloud.h"
#include "soloud_audiosource.h"

#include "llmusicsession.h"

// Written by the main thread, read by the voice
struct LLMusicControl
{
    std::atomic<float> gain{1.f};
    std::atomic<bool> hardMute{false};
    // A fade request: target and seconds first, then the serial that publishes them
    std::atomic<unsigned> fadeSerial{0};
    std::atomic<float> fadeTarget{1.f};
    std::atomic<float> fadeSeconds{0.f};
};

class LLMusicVoiceInstance : public SoLoud::AudioSourceInstance
{
public:
    LLMusicVoiceInstance(const LLMusicControl& control, LLMusicStream& stream, unsigned rate);

    unsigned int getAudio(float* buffer, unsigned int samples_to_read, unsigned int buffer_size) override;
    bool hasEnded() override { return false; }

    // Seconds of audio the ring must hold before play starts or resumes
    static constexpr float PREBUFFER_SECONDS = 1.f;
    static constexpr float SMOOTHING_SECONDS = 0.010f;

private:
    enum class Phase { Prebuffer, Playing, Waiting, Drained };

    void process(float* left, float* right, unsigned count);
    void applyFadeRequest();
    void startRamp(float target, float seconds, unsigned serial);

    const LLMusicControl& mControl;
    LLMusicStream& mStream;
    const unsigned mRate;
    const size_t mPrebufferFrames;
    const size_t mSmoothFrames;
    const float mSmoothStep;

    Phase mPhase = Phase::Prebuffer;
    float mRamp = 0.f;      // underrun and restart ramp
    float mGain = 0.f;      // smoothed gain and mute
    bool mHeard = false;
    float mLevel = 1.f;     // fade envelope
    unsigned mSeenSerial = 0;
    unsigned mDoneSerial = 0;
    bool mEnvActive = false;
    float mEnvTarget = 1.f;
    float mEnvStep = 0.f;
    unsigned mEnvSerial = 0;
    bool mArmed = false;    // a fade to a level above 0 asked before the first audio frame
    float mArmTarget = 1.f;
    float mArmSeconds = 0.f;
    unsigned mArmSerial = 0;
    std::array<float, 256 * 2> mScratch;
};

class LLMusicVoiceSource : public SoLoud::AudioSource
{
public:
    // The control and the stream must outlive the voice
    LLMusicVoiceSource(const LLMusicControl& control, LLMusicStream& stream, unsigned rate);
    ~LLMusicVoiceSource() override { stop(); }

    SoLoud::AudioSourceInstance* createInstance() override;

private:
    const LLMusicControl& mControl;
    LLMusicStream& mStream;
    unsigned mRate;
};

#endif // LL_MUSICVOICE_H
