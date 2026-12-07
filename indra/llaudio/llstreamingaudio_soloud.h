// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Parcel music played by SoLoud (doc/soloud_audio.md). The main-thread side: the streaming audio
// interface the viewer talks to, one session thread per stream (llmusicsession), one SoLoud voice per
// stream that reads the session's ring on the device thread.
//
// The main thread never calls SoLoud per frame: gain, hard mute and fades are atomics the voice reads;
// SoLoud is called only to create or stop a voice and to register it as exempt from the progress-screen
// mute.

#ifndef LL_STREAMINGAUDIO_SOLOUD_H
#define LL_STREAMINGAUDIO_SOLOUD_H

#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "llsd.h"
#include "lltask.h"
#include "lltimer.h"
#include "llstreamingaudio.h"

class LLAudioEngine_SoLoud;
class LLMusicSession;
struct LLMusicStream;
struct LLMusicControl;
class LLMusicVoiceSource;

class LLStreamingAudio_SoLoud final : public LLStreamingAudioInterface
{
public:
    explicit LLStreamingAudio_SoLoud(LLAudioEngine_SoLoud* engine);
    ~LLStreamingAudio_SoLoud() override;

    void start(const std::string& url) override;
    void stop() override;
    void pause(int pause) override;
    void update() override;
    int isPlaying() override;
    void setGain(F32 vol) override;
    F32 getGain() override { return mGain; }
    std::string getURL() override { return mURL; }

    bool hasAudioFade() const override { return true; }
    bool beginAudioFade(F32 target, F32 duration) override;
    bool isAudioFadeComplete() const override { return getAudioFadeResult() == AudioFadeResult::Complete; }
    AudioFadeResult getAudioFadeResult() const override;
    void setAudioHardMute(bool muted) override;

    LLSD getCurrentMetadata() const noexcept override { return mMetadata; }

    // The engine restarts its mixer on a device or layout change: every voice goes before the old mixer is
    // deleted, and the music continues on the new one (a changed device rate restarts the stream). Main thread.
    static void backendStopping();
    static void backendStarted();

private:
    friend struct LLSoLoudTestAccess;
    struct DyingVoice
    {
        // The stream is declared first so that it is destroyed last: destroying the source stops its voice,
        // and the device thread reads the stream until that has happened
        std::shared_ptr<LLMusicStream> stream;
        std::unique_ptr<LLMusicVoiceSource> source;
        std::chrono::steady_clock::time_point deadline;
    };
    struct Alive;

    void startSession(F32 level, unsigned fade_done);
    void startFreshSession();
    void retireSession(bool declick);
    void retireVoice(bool declick);
    void dropVoices();
    void createVoice();
    void onBackendStarted();
    void issueFade(F32 target, F32 duration);

    // titles
    void emitMetadata(const std::string& artist, const std::string& title);
    void resetMetadata();
    void pollStreamStatus();
    void onStreamStatus(const std::string& artist, const std::string& title, const std::string& status_url);
    void onStreamStatusFailed();
    static LL::Task<void> streamStatusCoro(std::weak_ptr<Alive> alive, std::vector<std::string> candidates,
                                           std::string mount, std::string stream_url);

    LLAudioEngine_SoLoud* mEngine;
    static LLStreamingAudio_SoLoud* sInstance;

    std::string mURL;           // as given, with its label
    std::string mPlayUrl;       // without the label
    bool mWantPlay = false;     // a URL is set and not paused: a session runs once the backend is up
    bool mPaused = false;
    bool mFailed = false;       // the session gave up or the format does not play

    std::unique_ptr<LLMusicControl> mControl;
    std::shared_ptr<LLMusicStream> mStream;
    std::unique_ptr<LLMusicSession> mSession;
    std::vector<std::unique_ptr<LLMusicSession>> mRetired;
    std::unique_ptr<LLMusicVoiceSource> mSource;
    unsigned int mVoice = 0;            // SoLoud::handle
    unsigned mSessionRate = 0;
    bool mVoiceTried = false;           // a voice was attempted on this mixer
    bool mTestRefuseVoice = false;      // set by tests only: play() is not called, as if the mixer gave no voice
    std::chrono::steady_clock::time_point mVoiceRetryAt; // after a failed play(): when to try again
    // A deque: elements are never moved, so a voice is stopped (source destroyed) before its stream is released
    std::deque<DyingVoice> mDying;

    F32 mGain = 1.f;
    bool mHardMuted = false;
    bool mPendingFade = false;
    F32 mFadeTarget = 1.f;
    F32 mFadeDuration = 0.f;
    unsigned mFadeSerial = 0;

    // Stream metadata: two sources feed it. In-band data (ICY, Vorbis comments) and the server's Icecast
    // status-json.xsl, which also works for chained Ogg; once the status page has answered it wins.
    std::string mArtist;        // last emitted pair
    std::string mTitle;
    std::string mStatusUrl;
    bool mStatusValid = false;
    bool mStatusPollDone = false;
    S32 mStatusProbeFails = 0;
    LLTimer mStatusPollTimer;
    LLSD mMetadata;
    std::shared_ptr<Alive> mAlive;
};

#endif // LL_STREAMINGAUDIO_SOLOUD_H
