/**
 * @file llaudioengine_soloud.cpp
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

#include "linden_common.h"
#include "lldir.h"
#include "llmd5.h"

#include "llaudioengine_soloud.h"
#include "lllistener_soloud.h"
#include "llstreamingaudio_soloud.h"
#include "llwindgen.h"
#include "soloud_speaker_layout.h"

#include <array>
#include <atomic>
#include <sstream>
#include <string>
#include <vector>

// Declarations only; the implementation lives in SoLoud's miniaudio backend
#include "miniaudio.h"

namespace SoLoud
{
    // Output device override supplied by the revision 2 autobuild package
    extern ma_device_id gSoloudRequestedDeviceId;
    extern bool gSoloudUseRequestedDeviceId;
}

// Enumeration context and UUID -> miniaudio device id mapping for the
// Firestorm output device selector
static ma_context sMaContext;
static bool sMaContextInited = false;
static std::map<LLUUID, ma_device_id> sMaDeviceIds;

static bool ensure_ma_context()
{
    if (!sMaContextInited)
    {
        if (ma_context_init(NULL, 0, NULL, &sMaContext) != MA_SUCCESS)
        {
            LL_WARNS() << "miniaudio context init failed; no device enumeration" << LL_ENDL;
            return false;
        }
        sMaContextInited = true;
    }
    return true;
}

// Sounds are audible to roughly this distance; SoLoud requires an explicit
// max distance for its attenuation models (there is no unclamped mode).
static const F32 SOLOUD_MAX_AUDIBLE_DISTANCE = 512.f;

SoLoud::Soloud* LLAudioEngine_SoLoud::sSoloud = nullptr;
bool LLAudioEngine_SoLoud::sBackendReady = false;

struct LLSoLoudWindState
{
    LLWindGen<F32> generator;
    std::atomic<F32> frequency{100.f};
    std::atomic<F32> gain{0.f};
    std::atomic<F32> pan{0.5f};
};

// ------------ wind ------------

// Streams LLWindGen output into the mixer. SoLoud has no insert-DSP hook
// like FMOD, so wind is a regular (protected, non-3D) voice whose instance
// pulls samples from the generator on the audio thread.
class LLSoLoudWindInstance : public SoLoud::AudioSourceInstance
{
public:
    LLSoLoudWindInstance(LLSoLoudWindState& state)
        : mState(state)
    {
    }

    virtual unsigned int getAudio(float *aBuffer, unsigned int aSamplesToRead, unsigned int aBufferSize)
    {
        mState.generator.mTargetFreq = mState.frequency.load(std::memory_order_relaxed);
        mState.generator.mTargetGain = mState.gain.load(std::memory_order_relaxed);
        mState.generator.mTargetPanGainR = mState.pan.load(std::memory_order_relaxed);
        for (unsigned int offset = 0; offset < aSamplesToRead;)
        {
            const unsigned int frames = llmin(aSamplesToRead - offset, 512u);
            mState.generator.windGenerate(mScratch.data(), frames);
            for (unsigned int frame = 0; frame < frames; ++frame)
            {
                aBuffer[offset + frame] = mScratch[frame * 2];
                aBuffer[aBufferSize + offset + frame] = mScratch[frame * 2 + 1];
            }
            offset += frames;
        }
        return aSamplesToRead;
    }

    virtual bool hasEnded()
    {
        return false;
    }

private:
    LLSoLoudWindState& mState;
    std::array<float, 1024> mScratch;
};

class LLSoLoudWindSource : public SoLoud::AudioSource
{
public:
    LLSoLoudWindSource()
    {
        mChannels = 2;
        mBaseSamplerate = (float)mState.generator.getInputSamplingRate();
        setSingleInstance(true);
    }

    virtual ~LLSoLoudWindSource()
    {
        stop();
    }

    virtual SoLoud::AudioSourceInstance* createInstance()
    {
        return new LLSoLoudWindInstance(mState);
    }

    void setTargets(F32 freq, F32 gain, F32 pan_gain_r)
    {
        mState.frequency.store(freq, std::memory_order_relaxed);
        mState.gain.store(gain, std::memory_order_relaxed);
        mState.pan.store(pan_gain_r, std::memory_order_relaxed);
    }

private:
    LLSoLoudWindState mState;
};

// ------------ engine ------------

LLAudioEngine_SoLoud::LLAudioEngine_SoLoud()
    : mWindSource(nullptr),
      mWindHandle(0)
{
}

LLAudioEngine_SoLoud::~LLAudioEngine_SoLoud()
{
}

//virtual
LLStreamingAudioInterface* LLAudioEngine_SoLoud::createDefaultStreamingAudioImpl() const
{
    return new LLStreamingAudio_SoLoud(const_cast<LLAudioEngine_SoLoud*>(this));
}

// Stored FSMusicSpatialSound values: -1 Automatic, 0 Stereo, 21 2.1, 40 Quad, 41 4.1, 51 5.1, 71 7.1
//static
unsigned int LLAudioEngine_SoLoud::channelsForLayout(S32 layout)
{
    switch (layout)
    {
    case 0:  return 2;
    case 21: return 3;
    case 40: return 4;
    case 41: return 5;
    case 51: return 6;
    case 71: return 8;
    default: return 0; // -1 and anything unknown: as the device
    }
}

// What the package opened for the requested count, as one log line
//static
std::string LLAudioEngine_SoLoud::describeSpeakerLayout(const SoLoud::SoloudSpeakerLayout& layout)
{
    auto layout_name = [](unsigned int channels) -> const char*
    {
        switch (channels)
        {
        case 1: return "mono";
        case 2: return "stereo";
        case 3: return "2.1";
        case 4: return "quad";
        case 5: return "4.1";
        case 6: return "5.1";
        case 8: return "7.1";
        default: return "?";
        }
    };
    // miniaudio's MA_CHANNEL_* values
    auto channel_name = [](unsigned int value) -> std::string
    {
        switch (value)
        {
        case 0: return "NONE";
        case 1: return "MONO";
        case 2: return "FL";
        case 3: return "FR";
        case 4: return "FC";
        case 5: return "LFE";
        case 6: return "BL";
        case 7: return "BR";
        case 8: return "FLC";
        case 9: return "FRC";
        case 10: return "BC";
        case 11: return "SL";
        case 12: return "SR";
        case 13: return "TC";
        case 14: return "TFL";
        case 15: return "TFC";
        case 16: return "TFR";
        case 17: return "TBL";
        case 18: return "TBC";
        case 19: return "TBR";
        default: return "AUX" + std::to_string(value >= 20 ? value - 20 : value);
        }
    };

    std::ostringstream device;
    const unsigned int device_channels = llmin(layout.deviceChannels, 32u);
    for (unsigned int i = 0; i < device_channels; ++i)
    {
        device << (i ? " " : "") << channel_name(layout.deviceMap[i]);
    }

    // SoLoud's channel order per count, as the package routes it (3p-soloud miniaudio-position-routing.patch);
    // rears or sides driven by the other pair are reported
    static const unsigned char kFL = 2, kFR = 3, kFC = 4, kLFE = 5, kBL = 6, kBR = 7, kSL = 11, kSR = 12;
    std::vector<unsigned char> wanted;
    switch (layout.channels)
    {
    case 4: wanted = {kFL, kFR, kBL, kBR}; break;
    case 5: wanted = {kFL, kFR, kLFE, kBL, kBR}; break;
    case 6: wanted = {kFL, kFR, kFC, kLFE, kBL, kBR}; break;
    case 8: wanted = {kFL, kFR, kFC, kLFE, kSL, kSR, kBL, kBR}; break;
    default: break;
    }
    bool rears_on_sides = false;
    bool sides_on_rears = false;
    for (size_t i = 0; i < wanted.size(); ++i)
    {
        const unsigned int device_channel = layout.route[i];
        const unsigned int got = device_channel < 32 ? layout.deviceMap[device_channel] : 0;
        rears_on_sides |= (wanted[i] == kBL || wanted[i] == kBR) && (got == kSL || got == kSR);
        sides_on_rears |= (wanted[i] == kSL || wanted[i] == kSR) && (got == kBL || got == kBR);
    }

    std::ostringstream line;
    line << "Speaker layout: requested "
         << (layout.requested ? layout_name(layout.requested) : "automatic")
         << ", device " << device.str()
         << ", using " << layout_name(layout.channels)
         << (rears_on_sides ? " (rears on the side speakers)" : "")
         << (sides_on_rears ? " (sides on the rear speakers)" : "");
    return line.str();
}

// One line per device open
void LLAudioEngine_SoLoud::logSpeakerLayout() const
{
    SoLoud::SoloudSpeakerLayout layout;
    if (!SoLoud::soloud_get_speaker_layout(&layout))
    {
        return; // no MiniAudio device (null backend)
    }
    LL_INFOS("Audio") << describeSpeakerLayout(layout) << LL_ENDL;
}

bool LLAudioEngine_SoLoud::startBackend()
{
    sBackendReady = false;
    SoLoud::result res = sSoloud->init(SoLoud::Soloud::CLIP_ROUNDOFF,
                                       mBackendId,
                                       SoLoud::Soloud::AUTO,
                                       SoLoud::Soloud::AUTO,
                                       mRequestedChannels);
    if (res != SoLoud::SO_NO_ERROR)
    {
        LL_WARNS() << "LLAudioEngine_SoLoud backend init failed: " << res << LL_ENDL;
        return false;
    }

    // Enough active voices for all engine channels plus wind and headroom
    sSoloud->setMaxActiveVoiceCount(64);

    // The package sets the speaker positions from the device's own map. The master gain is
    // applied per voice (onVoiceGainStateChanged), so the global volume stays 1.
    sSoloud->setGlobalVolume(1.f);
    mExemptVoice = 0;
    mAppliedWindGain = -1.f;
    mAppliedExemptGain = -1.f;
    sBackendReady = true;
    logSpeakerLayout();
    mListenerp->commitDeferredChanges();

    return true;
}

bool LLAudioEngine_SoLoud::init(void* userdata, const std::string &app_title)
{
    LLAudioEngine::init(userdata, app_title);

    sSoloud = new SoLoud::Soloud();

    std::unique_lock<std::timed_mutex> lock(gAudioDeviceMutex, std::chrono::seconds(1));
    if (lock.owns_lock())
    {
        SoLoud::gSoloudUseRequestedDeviceId = false;
    }
    if (!lock.owns_lock() || !startBackend())
    {
        delete sSoloud;
        sSoloud = nullptr;
        delete mListenerp;
        mListenerp = nullptr;
        return false;
    }

    LL_INFOS() << "LLAudioEngine_SoLoud::init() SoLoud initialized: "
               << getDriverName(true) << LL_ENDL;

    return true;
}

// <FS:Ansariel> Output device selection
//virtual
LLAudioEngine_SoLoud::output_device_map_t LLAudioEngine_SoLoud::getDevices()
{
    output_device_map_t device_map;

    std::unique_lock<std::timed_mutex> lock(gAudioDeviceMutex, std::chrono::seconds(1));
    if (!lock.owns_lock())
    {
        return mKnownDevices;
    }
    if (!ensure_ma_context())
    {
        return device_map;
    }

    ma_device_info* playback_infos = nullptr;
    ma_uint32 playback_count = 0;
    if (ma_context_get_devices(&sMaContext, &playback_infos, &playback_count, NULL, NULL) != MA_SUCCESS)
    {
        LL_WARNS() << "miniaudio device enumeration failed" << LL_ENDL;
        return device_map;
    }

    sMaDeviceIds.clear();
    for (ma_uint32 i = 0; i < playback_count; ++i)
    {
        LLUUID device_uuid;
        LLMD5 md5;
        md5.update(std::string(ma_get_backend_name(sMaContext.backend)));
        const ma_device_id& device_id = playback_infos[i].id;
        switch (sMaContext.backend)
        {
        case ma_backend_wasapi:
            md5.update(reinterpret_cast<const uint8_t*>(device_id.wasapi),
                       wcslen(device_id.wasapi) * sizeof(wchar_t));
            break;
        case ma_backend_dsound:
            md5.update(device_id.dsound, sizeof(device_id.dsound));
            break;
        case ma_backend_winmm:
            md5.update(reinterpret_cast<const uint8_t*>(&device_id.winmm), sizeof(device_id.winmm));
            break;
        default:
            LL_WARNS() << "Unsupported miniaudio device identity backend" << LL_ENDL;
            continue;
        }
        md5.finalize();
        md5.raw_digest(device_uuid.mData);

        device_map.insert(std::make_pair(device_uuid, std::string(playback_infos[i].name)));
        sMaDeviceIds[device_uuid] = playback_infos[i].id;

        LL_DEBUGS("AppInit") << "LLAudioEngine_SoLoud::getDevices(): name=\"" << playback_infos[i].name
                            << "\" - uuid: " << device_uuid << LL_ENDL;
    }

    return device_map;
}

//virtual
void LLAudioEngine_SoLoud::setDevice(const LLUUID& device_uuid)
{
    if (!sSoloud)
    {
        return;
    }

    mRequestedDeviceUUID = device_uuid;
    if (sBackendReady && device_uuid == mSelectedDeviceUUID)
    {
        mDeviceChangePending = false;
        return;
    }

    ma_device_id requested_id{};
    if (!device_uuid.isNull())
    {
        getDevices();
        std::map<LLUUID, ma_device_id>::const_iterator found = sMaDeviceIds.find(device_uuid);
        if (found == sMaDeviceIds.end())
        {
            LL_WARNS() << "Requested output device " << device_uuid
                       << " not found; retaining the current output device" << LL_ENDL;
            mDeviceChangePending = false;
            return;
        }
        requested_id = found->second;
    }

    // Share the device access mutex with the voice subsystem (FIRE-36022)
    try
    {
        std::unique_lock<std::timed_mutex> lock(gAudioDeviceMutex, std::chrono::seconds(1));
        if (!lock.owns_lock())
        {
            LL_WARNS() << "Could not access the audio device mutex; device change deferred" << LL_ENDL;
            mDeviceChangePending = true;
            mDeviceRetryTimer.reset();
            return;
        }
        const ma_device_id previous_id = SoLoud::gSoloudRequestedDeviceId;
        const bool previous_override = SoLoud::gSoloudUseRequestedDeviceId;
        SoLoud::gSoloudRequestedDeviceId = requested_id;
        SoLoud::gSoloudUseRequestedDeviceId = !device_uuid.isNull();
        mDeviceChangePending = false;
        if (!reinitBackend())
        {
            LL_WARNS() << "Requested device failed; restoring previous output device" << LL_ENDL;
            SoLoud::gSoloudRequestedDeviceId = previous_id;
            SoLoud::gSoloudUseRequestedDeviceId = previous_override;
            if (!reinitBackend())
            {
                LL_WARNS() << "Previous device could not be restored; audio unavailable" << LL_ENDL;
            }
            return;
        }
        mSelectedDeviceUUID = device_uuid;
    }
    catch (const std::exception& e)
    {
        LL_WARNS() << "Exception during audio device change: " << e.what() << LL_ENDL;
        return;
    }

    LL_INFOS() << "LLAudioEngine_SoLoud::setDevice() now on: " << getDriverName(true) << LL_ENDL;
}
// </FS:Ansariel>

// The stored FSMusicSpatialSound value; applied at once through the same restart as a device change
//virtual
void LLAudioEngine_SoLoud::setSpeakerLayout(S32 layout)
{
    const unsigned int channels = channelsForLayout(layout);
    if (!sSoloud)
    {
        mRequestedChannels = channels; // before init(): the first open uses it
        return;
    }
    applyRequestedChannels(channels);
}

void LLAudioEngine_SoLoud::applyRequestedChannels(unsigned int channels)
{
    mWantedChannels = channels;
    if (sBackendReady && channels == mRequestedChannels)
    {
        mLayoutChangePending = false;
        return;
    }

    const unsigned int previous = mRequestedChannels;
    try
    {
        // Same device mutex as setDevice and WebRTC voice
        std::unique_lock<std::timed_mutex> lock(gAudioDeviceMutex, std::chrono::seconds(1));
        if (!lock.owns_lock())
        {
            LL_WARNS() << "Could not access the audio device mutex; speaker layout change deferred" << LL_ENDL;
            mLayoutChangePending = true;
            mLayoutRetryTimer.reset();
            return;
        }
        mLayoutChangePending = false;
        mRequestedChannels = channels;
        if (!reinitBackend())
        {
            LL_WARNS() << "Requested speaker layout failed; restoring the previous layout" << LL_ENDL;
            mRequestedChannels = previous;
            if (!reinitBackend())
            {
                LL_WARNS() << "Previous speaker layout could not be restored; audio unavailable" << LL_ENDL;
            }
            return;
        }
    }
    catch (const std::exception& e)
    {
        LL_WARNS() << "Exception during speaker layout change: " << e.what() << LL_ENDL;
        mRequestedChannels = previous;
    }
}

bool LLAudioEngine_SoLoud::reinitBackend()
{
    cleanupWind();
    // The music voice goes before its mixer does (main thread; the stream itself keeps running)
    LLStreamingAudio_SoLoud::backendStopping();

    sBackendReady = false;
    for (U32 i = 0; i < LL_MAX_AUDIO_CHANNELS; ++i)
    {
        if (mChannels[i])
        {
            ((LLAudioChannelSoLoud*)mChannels[i])->resetVoiceHandle();
        }
    }

    sSoloud->deinit();
    for (LLAudioBuffer* buffer : mBuffers)
    {
        if (buffer)
        {
            auto& wav = static_cast<LLAudioBufferSoLoud*>(buffer)->getWav();
            wav.mSoloud = nullptr;
            wav.mAudioSourceID = 0;
        }
    }
    delete sSoloud;
    sSoloud = nullptr;
    sSoloud = new SoLoud::Soloud();

    if (!startBackend())
    {
        return false;
    }

    if (mEnableWind)
    {
        initWind();
    }
    // The music continues on the new mixer
    LLStreamingAudio_SoLoud::backendStarted();
    return true;
}

std::string LLAudioEngine_SoLoud::getDriverName(bool verbose)
{
    std::ostringstream version;
    version << "SoLoud";

    if (verbose && sSoloud)
    {
        version << ", version " << SOLOUD_VERSION
                << ", backend " << ll_safe_string(sSoloud->getBackendString())
                << " @ " << sSoloud->getBackendSamplerate() << " Hz, "
                << sSoloud->getBackendChannels() << " channels, "
                << sSoloud->getBackendBufferSize() << " frame buffer";
    }

    return version.str();
}

void LLAudioEngine_SoLoud::allocateListener()
{
    mListenerp = (LLListener *) new LLListener_SoLoud();
    if (!mListenerp)
    {
        LL_WARNS() << "LLAudioEngine_SoLoud::allocateListener() Listener creation failed" << LL_ENDL;
    }
}

void LLAudioEngine_SoLoud::shutdown()
{
    LLAudioEngine::shutdown();

    std::lock_guard<std::timed_mutex> lock(gAudioDeviceMutex);
    sBackendReady = false;
    mDeviceChangePending = false;
    mLayoutChangePending = false;
    mExemptVoice = 0;
    if (sSoloud)
    {
        sSoloud->deinit();
        delete sSoloud;
        sSoloud = nullptr;
    }

    LL_INFOS() << "LLAudioEngine_SoLoud::shutdown() SoLoud shut down" << LL_ENDL;

    if (sMaContextInited)
    {
        ma_context_uninit(&sMaContext);
        sMaContextInited = false;
        sMaDeviceIds.clear();
    }

    delete mListenerp;
    mListenerp = nullptr;
}

void LLAudioEngine_SoLoud::idle()
{
    if (mDeviceChangePending && mDeviceRetryTimer.getElapsedTimeF32() > 1.f)
    {
        setDevice(mRequestedDeviceUUID);
    }
    if (mLayoutChangePending && mLayoutRetryTimer.getElapsedTimeF32() > 1.f)
    {
        applyRequestedChannels(mWantedChannels);
    }
    if (mDeviceListTimer.getElapsedTimeF32() > 5.f)
    {
        mDeviceListTimer.reset();
        const auto devices = getDevices();
        if (devices != mKnownDevices)
        {
            mKnownDevices = devices;
            OnOutputDeviceListChanged(devices);
        }
    }
    if (!sBackendReady)
    {
        updateInternetStream();
        return;
    }
    LLAudioEngine::idle();

    // Diagnostic heartbeat: reconcile what the engine thinks it is doing
    // with what is audible (mute/channel toggles reportedly ineffective)
    static LLFrameTimer state_log_timer;
    if (sSoloud && state_log_timer.getElapsedTimeF32() > 5.f)
    {
        state_log_timer.reset();
        LL_DEBUGS("AudioDebug") << "SoLoud state: muted=" << mMuted
                               << " voiceGain=" << getVoiceMasterGain()
                               << " userMuted=" << mUserMuted
                               << " progressMuted=" << mProgressMuted
                               << " activeVoices=" << sSoloud->getActiveVoiceCount()
                               << " voiceCount=" << sSoloud->getVoiceCount()
                               << " sfxGain=" << mSecondaryGain[AUDIO_TYPE_SFX]
                               << " uiGain=" << mSecondaryGain[AUDIO_TYPE_UI]
                               << " ambientGain=" << mSecondaryGain[AUDIO_TYPE_AMBIENT]
                               << " wind=" << (mWindHandle != 0)
                               << LL_ENDL;
    }
}

LLAudioBuffer *LLAudioEngine_SoLoud::createBuffer()
{
    return new LLAudioBufferSoLoud();
}

LLAudioChannel *LLAudioEngine_SoLoud::createChannel()
{
    return new LLAudioChannelSoLoud();
}

void LLAudioEngine_SoLoud::setInternalGain(F32 gain)
{
    // The master gain is applied per voice (onVoiceGainStateChanged); the global volume stays 1
    if (sBackendReady)
    {
        LL_DEBUGS("AudioDebug") << "SoLoud master gain -> " << gain
                                << " (muted=" << mMuted << "), active voices: "
                                << sSoloud->getActiveVoiceCount() << LL_ENDL;
    }
}

void LLAudioEngine_SoLoud::setProgressMuteExemptVoice(SoLoud::handle voice)
{
    mExemptVoice = voice;
    mAppliedExemptGain = -1.f;
    onVoiceGainStateChanged();
}

// Called from setMasterGain/setMuted (main thread, possibly every frame): pushes only real changes
void LLAudioEngine_SoLoud::onVoiceGainStateChanged()
{
    if (!sBackendReady || !sSoloud)
    {
        return;
    }

    for (U32 i = 0; i < LL_MAX_AUDIO_CHANNELS; ++i)
    {
        if (mChannels[i])
        {
            ((LLAudioChannelSoLoud*)mChannels[i])->refreshGain();
        }
    }

    const F32 gain = getVoiceMasterGain(false);
    if (mWindHandle && gain != mAppliedWindGain)
    {
        sSoloud->setVolume(mWindHandle, gain);
        mAppliedWindGain = gain;
    }

    const F32 exempt_gain = getVoiceMasterGain(true);
    if (mExemptVoice && exempt_gain != mAppliedExemptGain)
    {
        sSoloud->setVolume(mExemptVoice, exempt_gain);
        mAppliedExemptGain = exempt_gain;
    }
}

bool LLAudioEngine_SoLoud::initWind()
{
    if (!sBackendReady)
    {
        return false;
    }

    if (!mWindSource)
    {
        mWindSource = new LLSoLoudWindSource();
        mAppliedWindGain = getVoiceMasterGain(false);
        mWindHandle = sSoloud->play(*mWindSource, mAppliedWindGain);
        sSoloud->setProtectVoice(mWindHandle, true);
    }

    return true;
}

void LLAudioEngine_SoLoud::cleanupWind()
{
    if (sSoloud && mWindHandle)
    {
        sSoloud->stop(mWindHandle);
    }
    mWindHandle = 0;
    mAppliedWindGain = -1.f;

    delete mWindSource;
    mWindSource = nullptr;
}

void LLAudioEngine_SoLoud::updateWind(LLVector3 wind_vec, F32 camera_altitude)
{
    if (!mEnableWind || !mWindSource)
    {
        return;
    }

    if (mWindUpdateTimer.checkExpirationAndReset(LL_WIND_UPDATE_INTERVAL))
    {
        // wind comes in as Linden coordinate (+X = forward, +Y = left, +Z = up)
        // need to convert this to the conventional orientation DS3D and OpenAL use
        // where +X = right, +Y = up, +Z = backwards
        wind_vec.setVec(-wind_vec.mV[1], wind_vec.mV[2], -wind_vec.mV[0]);

        F64 pitch = 1.0 + mapWindVecToPitch(wind_vec);
        F64 center_freq = 80.0 * pow(pitch, 2.5 * (mapWindVecToGain(wind_vec) + 1.0));

        mWindSource->setTargets((F32)center_freq,
                                (F32)mapWindVecToGain(wind_vec) * mMaxWindGain,
                                (F32)mapWindVecToPan(wind_vec));
    }
}

// ------------ channel ------------

// Stop with a short fade instead of truncating mid-sample, which pops
static void stop_voice_declicked(SoLoud::Soloud* soloud, SoLoud::handle voice_handle)
{
    const double DECLICK_FADE_SEC = 0.02;
    soloud->fadeVolume(voice_handle, 0.f, DECLICK_FADE_SEC);
    soloud->scheduleStop(voice_handle, DECLICK_FADE_SEC);
}

LLAudioChannelSoLoud::LLAudioChannelSoLoud()
    : mHandle(0),
      mLastLoopCount(0),
      mLastGain(-1.f),
      mLastLoop(false)
{
}

LLAudioChannelSoLoud::~LLAudioChannelSoLoud()
{
    cleanup();
}

void LLAudioChannelSoLoud::cleanup()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (soloud && mHandle)
    {
        stop_voice_declicked(soloud, mHandle);
    }
    mHandle = 0;
    mLastLoopCount = 0;
    mLastGain = -1.f;

    mCurrentBufferp = nullptr;
}

// Every SoLoud call takes the global audio mutex and the mixer runs on a
// ~10ms period, so per-frame calls must be limited to actual state changes
void LLAudioChannelSoLoud::applyVoiceParams()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud || !mHandle || !mCurrentSourcep)
    {
        return;
    }

    F32 gain = mCurrentSourcep->getGain() * getSecondaryGain() * gAudiop->getVoiceMasterGain();
    if (gain != mLastGain)
    {
        soloud->setVolume(mHandle, gain);
        mLastGain = gain;
    }

    bool loop = mCurrentSourcep->isLoop();
    if (loop != mLastLoop)
    {
        soloud->setLooping(mHandle, loop);
        mLastLoop = loop;
    }
}

// Create the voice PAUSED and fully configure it before it can reach the
// mixer: any parameter applied after an unpaused create races the audio
// thread, and the first granules mix with defaults (worst: unattenuated
// full-volume starts of distant sounds - an audible thump per sound start)
void LLAudioChannelSoLoud::startVoicePaused()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    LLAudioBufferSoLoud *bufferp = (LLAudioBufferSoLoud *)mCurrentBufferp;
    if (!soloud || !bufferp || !mCurrentSourcep)
    {
        return;
    }

    F32 gain = mCurrentSourcep->getGain() * getSecondaryGain() * gAudiop->getVoiceMasterGain();

    if (mCurrentSourcep->isForcedPriority())
    {
        // UI / preview sounds play flat, no spatialization
        mHandle = soloud->play(bufferp->getWav(), gain, 0.f, true /*paused*/);
    }
    else
    {
        LLVector3 pos;
        pos.setVec(mCurrentSourcep->getPositionGlobal());

        const LLVector3& velocity = mCurrentSourcep->getVelocity();
        mHandle = soloud->play3d(bufferp->getWav(),
                                 pos.mV[0], pos.mV[1], pos.mV[2],
                     velocity.mV[0], velocity.mV[1], velocity.mV[2],
                                 gain, true /*paused*/);
        soloud->set3dSourceDopplerFactor(mHandle, gAudiop->getDopplerFactor());
        F32 rolloff = gAudiop->getRolloffFactor();
        if (rolloff != 1.f)
        {
            soloud->set3dSourceAttenuation(mHandle, SoLoud::AudioSource::INVERSE_DISTANCE, rolloff);
        }
    }

    mLastGain = gain;
    mLastLoop = mCurrentSourcep->isLoop();
    soloud->setLooping(mHandle, mLastLoop);
    // Keep inaudible voices ticking so loop timing and completion stay correct
    soloud->setInaudibleBehavior(mHandle, true, false);
    if (!mCurrentSourcep->isForcedPriority())
    {
        soloud->update3dAudio();
    }
    mLastLoopCount = 0;
}

void LLAudioChannelSoLoud::play()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud)
    {
        return;
    }

    if (isPlaying())
    {
        return;
    }

    if (!mCurrentBufferp || !mCurrentSourcep)
    {
        LL_WARNS() << "Playing without a buffer or source, aborting" << LL_ENDL;
        return;
    }

    startVoicePaused();
    if (mHandle)
    {
        soloud->setPause(mHandle, false);
    }
    mCurrentSourcep->setPlayedOnce(true);
}

void LLAudioChannelSoLoud::playSynced(LLAudioChannel *channelp)
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (soloud && channelp)
    {
        LLAudioChannelSoLoud *masterchannelp = (LLAudioChannelSoLoud*)channelp;
        if (masterchannelp->mHandle && soloud->isValidVoiceHandle(masterchannelp->mHandle))
        {
            // Stream position is monotonic across loops; reduce it to the
            // position within the master's current loop before seeking.
            double master_offset = soloud->getStreamPosition(masterchannelp->mHandle);
            LLAudioBufferSoLoud *master_bufferp = (LLAudioBufferSoLoud *)masterchannelp->mCurrentBufferp;
            if (master_bufferp)
            {
                double master_length = master_bufferp->getWav().getLength();
                if (master_length > 0.0)
                {
                    master_offset = fmod(master_offset, master_length);
                }
            }
            startVoicePaused();
            if (mHandle)
            {
                // Seek and arm the fade-in while still paused: the seek
                // lands mid-waveform past the PCM head fade, so an
                // unramped start (or any mixing before the seek) thumps
                float target_volume = mLastGain;
                soloud->setVolume(mHandle, 0.f);
                soloud->seek(mHandle, master_offset);
                soloud->fadeVolume(mHandle, target_volume, 0.02);
                soloud->setPause(mHandle, false);
            }
            if (mCurrentSourcep)
            {
                mCurrentSourcep->setPlayedOnce(true);
            }
            return;
        }
    }
    play();
}

bool LLAudioChannelSoLoud::isPlaying()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (soloud && mHandle)
    {
        return soloud->isValidVoiceHandle(mHandle);
    }
    return false;
}

bool LLAudioChannelSoLoud::updateBuffer()
{
    if (!mCurrentSourcep)
    {
        // This channel isn't associated with any source, nothing to update
        return false;
    }

    if (LLAudioChannel::updateBuffer())
    {
        // The source is switching to a different buffer; stop the old voice
        // so play() starts the new sound.
        SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
        if (soloud && mHandle)
        {
            stop_voice_declicked(soloud, mHandle);
        }
        mHandle = 0;
        mLastLoopCount = 0;
        mLastGain = -1.f;
    }

    applyVoiceParams();

    return true;
}

void LLAudioChannelSoLoud::updateLoop()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud || !mHandle)
    {
        return;
    }

    // SoLoud's stream position is monotonic and never wraps on loop, so the
    // OpenAL-style position heuristic can't work here; the engine's sync
    // master/slave and queued-sound logic depend on this flag, so use the
    // mixer's per-voice loop counter instead.
    unsigned int cur_loops = soloud->getLoopCount(mHandle);
    if (cur_loops != mLastLoopCount)
    {
        mLoopedThisFrame = true;
    }
    mLastLoopCount = cur_loops;
}

void LLAudioChannelSoLoud::update3DPosition()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud || !mHandle || !mCurrentSourcep)
    {
        return;
    }

    if (!mCurrentSourcep->isForcedPriority())
    {
        LLVector3 pos;
        pos.setVec(mCurrentSourcep->getPositionGlobal());
        const LLVector3& velocity = mCurrentSourcep->getVelocity();
        soloud->set3dSourceParameters(mHandle,
                                      pos.mV[0], pos.mV[1], pos.mV[2],
                          velocity.mV[0], velocity.mV[1], velocity.mV[2]);
        soloud->set3dSourceDopplerFactor(mHandle, gAudiop->getDopplerFactor());
        soloud->set3dSourceAttenuation(mHandle, SoLoud::AudioSource::INVERSE_DISTANCE,
                         gAudiop->getRolloffFactor());
    }

    applyVoiceParams();
}

// ------------ buffer ------------

LLAudioBufferSoLoud::LLAudioBufferSoLoud()
{
}

LLAudioBufferSoLoud::~LLAudioBufferSoLoud()
{
    // ~Wav stops any voices still playing this buffer
}

bool LLAudioBufferSoLoud::loadWAV(const std::string& filename)
{
    SoLoud::result res = mWav.load(filename.c_str());
    if (res == SoLoud::SO_NO_ERROR)
    {
        // Voices inherit these at creation, which matters because play3d()
        // computes the voice's initial volume internally BEFORE any
        // per-voice setters can run: without source-level defaults the
        // first frames play UNATTENUATED (SoLoud's default is no
        // attenuation) and every distant sound start is an audible thump.
        mWav.set3dAttenuation(SoLoud::AudioSource::INVERSE_DISTANCE, 1.f);
        mWav.set3dMinMaxDistance(1.f, SOLOUD_MAX_AUDIBLE_DISTANCE);

        // Many sound assets start or end off a zero crossing; FMOD masked
        // the resulting step with its built-in play/stop volume ramps, which
        // SoLoud does not have, so the raw step is audible as a pop or thud.
        // Bake a ~1.5ms fade into the head and tail of the decoded PCM
        // (planar layout: channel c at mData + c * mSampleCount).
        const unsigned int FADE_SAMPLES = 64;
        if (mWav.mData && mWav.mSampleCount > FADE_SAMPLES * 4)
        {
            for (unsigned int ch = 0; ch < mWav.mChannels; ++ch)
            {
                float* chan_data = mWav.mData + ch * mWav.mSampleCount;
                for (unsigned int i = 0; i < FADE_SAMPLES; ++i)
                {
                    float fade_gain = (float)i / (float)FADE_SAMPLES;
                    chan_data[i] *= fade_gain;
                    chan_data[mWav.mSampleCount - 1 - i] *= fade_gain;
                }
            }
        }
    }
    else
    {
        if (gDirUtilp->fileExists(filename))
        {
            LL_WARNS() << "LLAudioBufferSoLoud::loadWAV() Error loading "
                       << filename << " (" << res << ")" << LL_ENDL;
        }
        else
        {
            // It's common for the file to not actually exist.
            LL_DEBUGS() << "LLAudioBufferSoLoud::loadWAV() Error loading "
                        << filename << " (" << res << ")" << LL_ENDL;
        }
        return false;
    }

    return true;
}

U32 LLAudioBufferSoLoud::getLength()
{
    return mWav.mSampleCount;
}
