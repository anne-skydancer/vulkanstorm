// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "llmusicvoice.h"

#include <algorithm>

namespace
{

// Moves value toward target by at most step
float approach(float value, float target, float step)
{
    const float difference = target - value;
    if (difference > step)
    {
        return value + step;
    }
    if (difference < -step)
    {
        return value - step;
    }
    return target;
}

}

LLMusicVoiceInstance::LLMusicVoiceInstance(const LLMusicControl& control, LLMusicStream& stream, unsigned rate)
    : mControl(control),
      mStream(stream),
      mRate(rate),
      mPrebufferFrames(static_cast<size_t>(PREBUFFER_SECONDS * static_cast<float>(rate))),
      mSmoothFrames((std::max<size_t>)(1, static_cast<size_t>(SMOOTHING_SECONDS * static_cast<float>(rate)))),
      mSmoothStep(1.f / static_cast<float>((std::max<size_t>)(1, static_cast<size_t>(SMOOTHING_SECONDS * static_cast<float>(rate)))))
{
    // A voice that continues a stream (a mixer restart) takes over the envelope where the last one stopped
    mLevel = mStream.level.load(std::memory_order_acquire);
    mDoneSerial = mSeenSerial = mStream.fadeDone.load(std::memory_order_acquire);
    mHeard = mStream.heard.load(std::memory_order_acquire);
    mGain = mControl.hardMute.load(std::memory_order_relaxed) ? 0.f : std::clamp(mControl.gain.load(std::memory_order_relaxed), 0.f, 1.f);
}

unsigned int LLMusicVoiceInstance::getAudio(float* buffer, unsigned int samples_to_read, unsigned int buffer_size)
{
    float* left = buffer;
    float* right = buffer + buffer_size;
    const unsigned chunk_frames = static_cast<unsigned>(mScratch.size() / 2);
    for (unsigned done = 0; done < samples_to_read;)
    {
        const unsigned count = (std::min)(samples_to_read - done, chunk_frames);
        process(left + done, right + done, count);
        done += count;
    }
    mStream.level.store(mLevel, std::memory_order_release);
    mStream.fadeDone.store(mDoneSerial, std::memory_order_release);
    return samples_to_read;
}

void LLMusicVoiceInstance::startRamp(float target, float seconds, unsigned serial)
{
    target = std::clamp(target, 0.f, 1.f);
    const float frames = seconds * static_cast<float>(mRate);
    if (!(frames >= 1.f) || mLevel == target)
    {
        mLevel = target;
        mEnvActive = false;
        mDoneSerial = serial;
        return;
    }
    mEnvTarget = target;
    mEnvStep = (target - mLevel) / frames;
    mEnvActive = true;
    mEnvSerial = serial;
}

void LLMusicVoiceInstance::applyFadeRequest()
{
    const unsigned serial = mControl.fadeSerial.load(std::memory_order_acquire);
    if (serial == mSeenSerial)
    {
        return;
    }
    mSeenSerial = serial;
    const float target = std::clamp(mControl.fadeTarget.load(std::memory_order_relaxed), 0.f, 1.f);
    const float seconds = mControl.fadeSeconds.load(std::memory_order_relaxed);
    if (!mHeard)
    {
        mEnvActive = false;
        if (target == 0.f)
        {
            // Nothing was heard: a fade to silence is done as it is asked
            mLevel = 0.f;
            mArmed = false;
            mDoneSerial = serial;
        }
        else
        {
            // The ramp starts with the first audio frame
            mArmed = true;
            mArmTarget = target;
            mArmSeconds = seconds;
            mArmSerial = serial;
        }
        return;
    }
    startRamp(target, seconds, serial);
}

void LLMusicVoiceInstance::process(float* left, float* right, unsigned count)
{
    applyFadeRequest();

    // The producer's flag first: when it is set every frame it wrote is visible to the read below
    const bool producer_done = mStream.producerDone.load(std::memory_order_acquire);
    const size_t available = mStream.ring.readableFrames();

    if (mPhase == Phase::Prebuffer || mPhase == Phase::Waiting)
    {
        if (available >= mPrebufferFrames || (producer_done && available > 0))
        {
            mPhase = Phase::Playing;
            mRamp = 0.f;
            if (!mHeard)
            {
                mHeard = true;
                mStream.heard.store(true, std::memory_order_release);
                if (mArmed)
                {
                    mArmed = false;
                    startRamp(mArmTarget, mArmSeconds, mArmSerial);
                }
            }
        }
        else if (producer_done)
        {
            mPhase = Phase::Drained;
        }
    }

    size_t take = 0;
    if (mPhase == Phase::Playing)
    {
        take = mStream.ring.read(mScratch.data(), (std::min<size_t>)(count, available));
    }

    const float gain_target = (mControl.hardMute.load(std::memory_order_relaxed) || mStream.fadeOut.load(std::memory_order_relaxed))
                                  ? 0.f
                                  : std::clamp(mControl.gain.load(std::memory_order_relaxed), 0.f, 1.f);

    for (unsigned i = 0; i < count; ++i)
    {
        mGain = approach(mGain, gain_target, mSmoothStep);
        if (mEnvActive)
        {
            mLevel += mEnvStep;
            if ((mEnvStep > 0.f && mLevel >= mEnvTarget) || (mEnvStep < 0.f && mLevel <= mEnvTarget))
            {
                mLevel = mEnvTarget;
                mEnvActive = false;
                mDoneSerial = mEnvSerial;
            }
        }

        float l = 0.f;
        float r = 0.f;
        if (i < take)
        {
            // Fewer than the smoothing time of audio left in an unfinished stream: fade out to silence so that
            // the ring runs dry at zero
            const size_t remaining = available - i;
            const float ramp_target = (producer_done || remaining > mSmoothFrames) ? 1.f : 0.f;
            mRamp = approach(mRamp, ramp_target, mSmoothStep);
            const float g = mRamp * mGain * mLevel;
            l = mScratch[2 * i] * g;
            r = mScratch[2 * i + 1] * g;
        }
        left[i] = l;
        right[i] = r;
    }

    if (mPhase == Phase::Playing && take < count)
    {
        mPhase = producer_done ? Phase::Drained : Phase::Waiting;
        mRamp = 0.f;
    }
    if (mPhase == Phase::Drained)
    {
        mStream.drained.store(true, std::memory_order_release);
    }
}

LLMusicVoiceSource::LLMusicVoiceSource(const LLMusicControl& control, LLMusicStream& stream, unsigned rate)
    : mControl(control), mStream(stream), mRate(rate)
{
    mChannels = 2;
    mBaseSamplerate = static_cast<float>(rate);
}

SoLoud::AudioSourceInstance* LLMusicVoiceSource::createInstance()
{
    return new LLMusicVoiceInstance(mControl, mStream, mRate);
}
