/**
 * @file llaudioengine_soloud.h
 * @brief Implementation of the audio engine using SoLoud
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2026, Firestorm Viewer Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 * $/LicenseInfo$
 */

#ifndef LL_AUDIOENGINE_SOLOUD_H
#define LL_AUDIOENGINE_SOLOUD_H

#include "llaudioengine.h"
#include "lllistener_soloud.h"

// AL/al.h leaks an empty OPENAL macro that clobbers the OPENAL enumerator
// in SoLoud's BACKENDS enum when both headers end up in one translation unit
#ifdef OPENAL
#undef OPENAL
#endif

#include "soloud.h"
#include "soloud_wav.h"
#include "soloud_speaker_layout.h"

class LLSoLoudWindSource;

class LLAudioEngine_SoLoud : public LLAudioEngine
{
public:
    LLAudioEngine_SoLoud();
    virtual ~LLAudioEngine_SoLoud();

    virtual bool init(void *user_data, const std::string &app_title);
    virtual std::string getDriverName(bool verbose);
    // The parcel music player (llstreamingaudio_soloud.h); the caller owns it
    virtual LLStreamingAudioInterface* createDefaultStreamingAudioImpl() const;
    virtual void allocateListener();

    virtual void shutdown();

    void setInternalGain(F32 gain);

    LLAudioBuffer* createBuffer();
    LLAudioChannel* createChannel();

    /*virtual*/ bool initWind();
    /*virtual*/ void cleanupWind();
    /*virtual*/ void updateWind(LLVector3 direction, F32 camera_altitude);

    virtual void idle();

    // <FS:Ansariel> Output device selection
    virtual output_device_map_t getDevices();
    virtual void setDevice(const LLUUID& device_uuid);
    // </FS:Ansariel>

    // Stored FSMusicSpatialSound value -> SoLoud requested channel count (0 = as the device)
    static unsigned int channelsForLayout(S32 layout);
    void setSpeakerLayout(S32 layout) override;
    // The log line for what the package opened (pure; tested)
    static std::string describeSpeakerLayout(const SoLoud::SoloudSpeakerLayout& layout);

    // The master gain is applied per voice (SoLoud's global volume stays 1), so a voice can be
    // exempt from the progress-screen mute. This voice follows getVoiceMasterGain(true): a factor of 1
    // that the user mute turns to 0, and nothing else (its own gain carries master x music, applied once).
    // The handle is dropped when the backend restarts.
    void setProgressMuteExemptVoice(SoLoud::handle voice);

    static SoLoud::Soloud* getSoloud() { return sBackendReady ? sSoloud : nullptr; }

private:
    friend struct LLSoLoudTestAccess;
    bool startBackend();
    bool reinitBackend();
    void applyRequestedChannels(unsigned int channels);
    void logSpeakerLayout() const;
    void onVoiceGainStateChanged() override;

    static SoLoud::Soloud* sSoloud;
    static bool sBackendReady;

    LLSoLoudWindSource* mWindSource;
    SoLoud::handle mWindHandle;
    unsigned int mBackendId = SoLoud::Soloud::MINIAUDIO;   // the null backend in the headless test
    unsigned int mRequestedChannels = 0;   // 0 = as the device
    unsigned int mWantedChannels = 0;
    bool mLayoutChangePending = false;
    LLFrameTimer mLayoutRetryTimer;
    SoLoud::handle mExemptVoice = 0;
    F32 mAppliedWindGain = -1.f;
    F32 mAppliedExemptGain = -1.f;
    LLUUID mSelectedDeviceUUID;
    LLUUID mRequestedDeviceUUID;
    bool mDeviceChangePending = false;
    LLFrameTimer mDeviceRetryTimer;
    LLFrameTimer mDeviceListTimer;
    output_device_map_t mKnownDevices;
};

class LLAudioChannelSoLoud : public LLAudioChannel
{
public:
    LLAudioChannelSoLoud();
    virtual ~LLAudioChannelSoLoud();

    // Voice handles do not survive a backend reinit (device switch); the
    // engine calls this on every channel to drop them safely
    void resetVoiceHandle() { cleanup(); }

    // Re-applies the gain after a master gain or mute change
    void refreshGain() { applyVoiceParams(); }
protected:
    /*virtual*/ void play();
    /*virtual*/ void playSynced(LLAudioChannel *channelp);
    /*virtual*/ void cleanup();
    /*virtual*/ bool isPlaying();

    /*virtual*/ bool updateBuffer();
    /*virtual*/ void update3DPosition();
    /*virtual*/ void updateLoop();

    void applyVoiceParams();
    void startVoicePaused();

    SoLoud::handle mHandle;
    unsigned int mLastLoopCount;
    F32 mLastGain;
    bool mLastLoop;
};

class LLAudioBufferSoLoud : public LLAudioBuffer
{
public:
    LLAudioBufferSoLoud();
    virtual ~LLAudioBufferSoLoud();

    bool loadWAV(const std::string& filename);
    U32 getLength();

    friend class LLAudioChannelSoLoud;
    friend class LLAudioEngine_SoLoud;
protected:
    SoLoud::Wav& getWav() { return mWav; }

    SoLoud::Wav mWav;
};

#endif
