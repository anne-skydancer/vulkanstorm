// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "linden_common.h"

#include "llstreamingaudio_soloud.h"

#include <algorithm>
#include <cmath>

#include "llaudioengine_soloud.h"
#include "llcorehttputil.h"
#include "llcoros.h"
#include "lldir.h"
#include "llmusicparse.h"
#include "llmusicsession.h"
#include "llmusicvoice.h"

namespace
{

// The ring holds this many seconds at the device rate; the voice starts and resumes at one second
const unsigned RING_SECONDS = 2;
// A stopped voice fades to silence in 10 ms; it is removed after this
const std::chrono::milliseconds DYING_VOICE_LIFE(100);
const std::chrono::seconds VOICE_RETRY(1);

}

LLStreamingAudio_SoLoud* LLStreamingAudio_SoLoud::sInstance = nullptr;

// What a status-poll coroutine may use of this object: nothing, once the object is gone
struct LLStreamingAudio_SoLoud::Alive
{
    LLStreamingAudio_SoLoud* self;
};

LLStreamingAudio_SoLoud::LLStreamingAudio_SoLoud(LLAudioEngine_SoLoud* engine)
    : mEngine(engine),
      mControl(new LLMusicControl()),
      mAlive(new Alive{this})
{
    sInstance = this;
}

LLStreamingAudio_SoLoud::~LLStreamingAudio_SoLoud()
{
    // Callers checked: LLAudioEngine::shutdown() deletes the streaming impl before the mixer is deinitialised,
    // and every voice is stopped here on the main thread, never on the device thread.
    if (sInstance == this)
    {
        sInstance = nullptr;
    }
    mAlive->self = nullptr;
    if (mSession)
    {
        mSession->requestStop();
    }
    for (auto& session : mRetired)
    {
        session->requestStop();
    }
    dropVoices();
    // The destructors join the session threads; this is the one place the main thread waits for them
    mSession.reset();
    mRetired.clear();
    mStream.reset();
}

// ---------------------------------------------------------------- voices and sessions

void LLStreamingAudio_SoLoud::dropVoices()
{
    if (mVoice && mEngine)
    {
        mEngine->setProgressMuteExemptVoice(0);
    }
    mSource.reset();
    mVoice = 0;
    mDying.clear();
}

void LLStreamingAudio_SoLoud::retireVoice(bool declick)
{
    if (!mSource)
    {
        mVoice = 0;
        return;
    }
    if (mEngine)
    {
        mEngine->setProgressMuteExemptVoice(0);
    }
    if (declick && mStream)
    {
        mStream->fadeOut.store(true, std::memory_order_release);
        mDying.push_back({mStream, std::move(mSource), std::chrono::steady_clock::now() + DYING_VOICE_LIFE});
    }
    else
    {
        mSource.reset();
    }
    mVoice = 0;
}

void LLStreamingAudio_SoLoud::retireSession(bool declick)
{
    if (mSession)
    {
        mSession->requestStop();
        mRetired.push_back(std::move(mSession));
    }
    retireVoice(declick);
    mStream.reset();
}

void LLStreamingAudio_SoLoud::createVoice()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud || !mStream || mSource || mPaused)
    {
        return;
    }
    mVoiceTried = true;
    std::unique_ptr<LLMusicVoiceSource> source(new LLMusicVoiceSource(*mControl, *mStream, mSessionRate));
    // Created paused and configured before the mixer can reach it
    // SoLoud returns an error code (not 0) when it has no voice: only a valid voice handle counts
    const SoLoud::handle handle = mTestRefuseVoice ? 0 : soloud->play(*source, 1.f, 0.f, true);
    if (!handle || !soloud->isValidVoiceHandle(handle))
    {
        LL_WARNS("MusicStream") << "SoLoud gave no voice for the parcel music; trying again in a moment" << LL_ENDL;
        mVoiceRetryAt = std::chrono::steady_clock::now() + VOICE_RETRY;
        return;
    }
    soloud->setProtectVoice(handle, true);
    // Keep ticking when inaudible (muted), so the stream does not run dry
    soloud->setInaudibleBehavior(handle, true, false);
    mSource = std::move(source);
    mVoice = handle;
    // Music plays through progress screens (teleport); the user mute and the master gain still apply
    if (mEngine)
    {
        mEngine->setProgressMuteExemptVoice(handle);
    }
    soloud->setPause(handle, false);
}

void LLStreamingAudio_SoLoud::startSession(F32 level, unsigned fade_done)
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud || mPlayUrl.empty())
    {
        return; // update() starts it when the mixer is up
    }
    const unsigned rate = static_cast<unsigned>(soloud->getBackendSamplerate());
    mSessionRate = rate;
    mStream = std::make_shared<LLMusicStream>(static_cast<size_t>(rate) * RING_SECONDS);
    mStream->level.store(level, std::memory_order_relaxed);
    mStream->fadeDone.store(fade_done, std::memory_order_relaxed);

    LLMusicSession::Config config;
    config.url = mPlayUrl;
    config.deviceRate = rate;
    if (gDirUtilp)
    {
        const std::string ca_file = gDirUtilp->getCAFile();
        if (gDirUtilp->fileExists(ca_file))
        {
            config.caFile = ca_file;
        }
    }
    mSession.reset(new LLMusicSession(config, mStream));
    mSession->start();
    mVoiceTried = false;
    createVoice();
}

// A new stream: a fade asked before it started sets its initial envelope (the login hold at silence)
void LLStreamingAudio_SoLoud::startFreshSession()
{
    if (!LLAudioEngine_SoLoud::getSoloud() || mPlayUrl.empty())
    {
        return; // update() starts it when the mixer is up; the pending fade waits
    }
    if (mPendingFade)
    {
        mPendingFade = false;
        issueFade(mFadeTarget, mFadeDuration);
        startSession(0.f, mFadeSerial - 1);
    }
    else
    {
        startSession(1.f, mFadeSerial);
    }
}

void LLStreamingAudio_SoLoud::issueFade(F32 target, F32 duration)
{
    mControl->fadeTarget.store(target, std::memory_order_relaxed);
    mControl->fadeSeconds.store(duration, std::memory_order_relaxed);
    ++mFadeSerial;
    mControl->fadeSerial.store(mFadeSerial, std::memory_order_release);
}

// ---------------------------------------------------------------- mixer restarts

// static
void LLStreamingAudio_SoLoud::backendStopping()
{
    if (sInstance)
    {
        sInstance->dropVoices();
        sInstance->mVoiceTried = false;
    }
}

// static
void LLStreamingAudio_SoLoud::backendStarted()
{
    if (sInstance)
    {
        sInstance->onBackendStarted();
    }
}

void LLStreamingAudio_SoLoud::onBackendStarted()
{
    SoLoud::Soloud* soloud = LLAudioEngine_SoLoud::getSoloud();
    if (!soloud || !mStream)
    {
        return;
    }
    const unsigned rate = static_cast<unsigned>(soloud->getBackendSamplerate());
    if (rate == mSessionRate)
    {
        // The same ring continues on the new mixer: a gap of about the restart
        createVoice();
        return;
    }
    // Another device rate: the stream reconnects at the new rate and keeps the envelope
    LL_INFOS("MusicStream") << "Device rate " << mSessionRate << " -> " << rate << ": restarting the music stream" << LL_ENDL;
    const F32 level = mStream->level.load(std::memory_order_acquire);
    const unsigned fade_done = mStream->fadeDone.load(std::memory_order_acquire);
    retireSession(false);
    startSession(level, fade_done);
}

// ---------------------------------------------------------------- the streaming audio interface

void LLStreamingAudio_SoLoud::start(const std::string& url)
{
    if (url.empty())
    {
        LL_INFOS("MusicStream") << "setting stream to NULL" << LL_ENDL;
        mURL.clear();
        stop();
        return;
    }

    LL_INFOS("MusicStream") << "Starting internet stream: " << llmusic::loggableUrl(url) << LL_ENDL;
    retireSession(true);
    mURL = url; // the original, with its label, for comparison
    mPlayUrl = llmusic::stripUrlLabel(url);
    mFailed = false;
    mPaused = false;
    mWantPlay = true;
    resetMetadata();
    startFreshSession();
}

void LLStreamingAudio_SoLoud::stop()
{
    mPendingFade = false;
    LL_INFOS("MusicStream") << "Stopping internet stream." << LL_ENDL;
    retireSession(true);
    mURL.clear();
    mPlayUrl.clear();
    mWantPlay = false;
    mPaused = false;
    mFailed = false;
    resetMetadata();
}

void LLStreamingAudio_SoLoud::pause(int pause)
{
    if (mURL.empty())
    {
        return;
    }
    if (pause)
    {
        if (!mPaused)
        {
            LL_INFOS("MusicStream") << "Pausing internet stream." << LL_ENDL;
            mPaused = true;
            mWantPlay = false;
            // A live stream has nothing to resume: the session ends, resume connects again
            retireSession(true);
        }
    }
    else if (mPaused)
    {
        LL_INFOS("MusicStream") << "Unpausing internet stream." << LL_ENDL;
        mPaused = false;
        mWantPlay = true;
        mFailed = false;
        startSession(1.f, mFadeSerial);
    }
}

void LLStreamingAudio_SoLoud::update()
{
    mRetired.erase(std::remove_if(mRetired.begin(), mRetired.end(),
                                  [](const std::unique_ptr<LLMusicSession>& session) { return session->finished(); }),
                   mRetired.end());
    if (!mDying.empty())
    {
        const auto now = std::chrono::steady_clock::now();
        // Deadlines grow in insertion order. Elements are popped, never moved over each other: a move assignment
        // would release the stream before the source (the voice) is stopped.
        while (!mDying.empty() && now >= mDying.front().deadline)
        {
            mDying.pop_front();
        }
    }

    if (!mSession && mWantPlay && !mPaused && LLAudioEngine_SoLoud::getSoloud())
    {
        startFreshSession(); // the mixer was down when start() came
    }

    if (mSession)
    {
        if (mSession->hasTitles())
        {
            std::vector<llmusic::Title> titles;
            mSession->takeTitles(titles);
            for (const llmusic::Title& title : titles)
            {
                // The status page wins once it has delivered track data for this stream
                if (!mStatusValid)
                {
                    emitMetadata(title.artist, title.title);
                }
            }
        }
        const LLMusicSession::State state = mSession->state();
        if (state == LLMusicSession::State::Failed || state == LLMusicSession::State::Unsupported)
        {
            mFailed = true;
        }
        if (!mSource && !mPaused && LLAudioEngine_SoLoud::getSoloud() &&
            (!mVoiceTried || std::chrono::steady_clock::now() >= mVoiceRetryAt))
        {
            createVoice();
        }
    }

    pollStreamStatus();
}

int LLStreamingAudio_SoLoud::isPlaying()
{
    if (mURL.empty())
    {
        return 0;
    }
    if (mPaused)
    {
        return 2;
    }
    if (mFailed)
    {
        return 0;
    }
    if (mSession)
    {
        const LLMusicSession::State state = mSession->state();
        if (state == LLMusicSession::State::Failed || state == LLMusicSession::State::Unsupported)
        {
            return 0;
        }
        if (state == LLMusicSession::State::Ended)
        {
            return (mStream && mStream->drained.load(std::memory_order_acquire)) ? 0 : 1;
        }
    }
    return 1; // connecting, buffering or playing
}

void LLStreamingAudio_SoLoud::setGain(F32 vol)
{
    mGain = vol;
    mControl->gain.store(llclamp(vol, 0.f, 1.f), std::memory_order_relaxed);
}

void LLStreamingAudio_SoLoud::setAudioHardMute(bool muted)
{
    mHardMuted = muted;
    mControl->hardMute.store(muted, std::memory_order_relaxed);
}

bool LLStreamingAudio_SoLoud::beginAudioFade(F32 target, F32 duration)
{
    if (!std::isfinite(target) || !std::isfinite(duration) || target < 0.f || target > 1.f || duration < 0.f ||
        duration > 60.f)
    {
        return false;
    }
    mFadeTarget = target;
    mFadeDuration = duration;
    if (!mSession || mURL.empty())
    {
        mPendingFade = true; // the next stream starts with it
        return true;
    }
    mPendingFade = false;
    issueFade(target, duration);
    return true;
}

LLStreamingAudioInterface::AudioFadeResult LLStreamingAudio_SoLoud::getAudioFadeResult() const
{
    if (mFailed)
    {
        return AudioFadeResult::Failed;
    }
    if (!mSession || !mStream)
    {
        return mPendingFade ? AudioFadeResult::Pending : AudioFadeResult::Cancelled;
    }
    if (mFadeSerial == 0)
    {
        return AudioFadeResult::Complete;
    }
    if (!mSource && mVoiceTried && !mPaused && LLAudioEngine_SoLoud::getSoloud())
    {
        // The mixer gave no voice: only a live voice advances the envelope, so the fade cannot finish. Failed
        // makes the caller stop this stream and go on; update() keeps trying to get a voice meanwhile.
        return AudioFadeResult::Failed;
    }
    return mStream->fadeDone.load(std::memory_order_acquire) == mFadeSerial ? AudioFadeResult::Complete
                                                                             : AudioFadeResult::Pending;
}

// ---------------------------------------------------------------- stream metadata

void LLStreamingAudio_SoLoud::resetMetadata()
{
    // Tell listeners the previous stream's information no longer applies; otherwise it stays displayed until the
    // next stream sends its own
    const bool had_metadata = !mMetadata.isUndefined() && mMetadata.size() > 0;
    mArtist.clear();
    mTitle.clear();
    mStatusUrl.clear();
    mMetadata.clear();
    mStatusValid = false;
    mStatusPollDone = false;
    mStatusProbeFails = 0;
    mStatusPollTimer.reset();

    if (had_metadata)
    {
        mMetadataUpdateSignal(mMetadata);
    }
}

void LLStreamingAudio_SoLoud::emitMetadata(const std::string& artist, const std::string& title)
{
    if (artist == mArtist && title == mTitle)
    {
        return;
    }

    mArtist = artist;
    mTitle = title;
    mMetadata.clear();
    mMetadata["ARTIST"] = mArtist;
    mMetadata["TITLE"] = mTitle;

    LL_INFOS("StreamMetadata") << "Stream metadata changed: artist='" << mArtist << "' title='" << mTitle << "'" << LL_ENDL;

    mMetadataUpdateSignal(mMetadata);
}

// Many stream servers (Icecast, AzuraCast, ...) publish per-mount metadata at /status-json.xsl regardless of
// codec. It is the only reliable track source for chained-Ogg streams where the server does not repeat the tags.
void LLStreamingAudio_SoLoud::pollStreamStatus()
{
    const F32 FIRST_POLL_DELAY = 5.f;
    const F32 POLL_INTERVAL = 20.f;
    const S32 MAX_PROBE_FAILS = 3;

    if (mPlayUrl.empty() || !mSession || isPlaying() != 1)
    {
        return;
    }
    if (mStatusProbeFails >= MAX_PROBE_FAILS)
    {
        return; // this server has no reachable status endpoint; stop asking
    }
    if (mStatusPollTimer.getElapsedTimeF32() < (mStatusPollDone ? POLL_INTERVAL : FIRST_POLL_DELAY))
    {
        return;
    }
    mStatusPollDone = true;
    mStatusPollTimer.reset();

    std::string mount;
    std::vector<std::string> candidates = llmusic::statusCandidates(mPlayUrl, mStatusUrl, mount);
    if (candidates.empty())
    {
        return;
    }

    std::weak_ptr<Alive> alive = mAlive;
    std::string stream_url = mPlayUrl;
    LLCoros::instance().launch("StreamStatusPoll",
                               [alive, candidates, mount, stream_url]()
                               { return streamStatusCoro(alive, candidates, mount, stream_url); });
}

// static
LL::Task<void> LLStreamingAudio_SoLoud::streamStatusCoro(std::weak_ptr<Alive> alive, std::vector<std::string> candidates,
                                                         std::string mount, std::string stream_url)
{
    LLCore::HttpRequest::policy_t httpPolicy(LLCore::HttpRequest::DEFAULT_POLICY_ID);
    LLCoreHttpUtil::HttpCoroutineAdapter::ptr_t httpAdapter(
        new LLCoreHttpUtil::HttpCoroutineAdapter("StreamStatusPoll", httpPolicy));
    LLCore::HttpRequest::ptr_t httpRequest(new LLCore::HttpRequest);

    LLSD result;
    std::string status_url;
    bool got_status = false;
    for (const std::string& candidate : candidates)
    {
        status_url = candidate;
        result = co_await httpAdapter->getJsonAndSuspend(httpRequest, status_url);

        LLSD httpResults = result[LLCoreHttpUtil::HttpCoroutineAdapter::HTTP_RESULTS];
        if (httpResults[LLCoreHttpUtil::HttpCoroutineAdapter::HTTP_RESULTS_SUCCESS].asBoolean() && result.has("icestats"))
        {
            got_status = true;
            break;
        }
    }

    // The requests ran while the stream may have changed or the player gone
    std::shared_ptr<Alive> token = alive.lock();
    if (!token || !token->self || token->self->mPlayUrl != stream_url)
    {
        co_return;
    }
    LLStreamingAudio_SoLoud* self = token->self;

    if (!got_status)
    {
        self->onStreamStatusFailed();
        co_return;
    }

    // icestats.source is a map for a single mount, an array for several
    std::vector<llmusic::StatusSource> sources;
    auto read_source = [](const LLSD& entry)
    {
        llmusic::StatusSource source;
        source.listenurl = entry["listenurl"].asString();
        source.artist = entry["artist"].asString();
        source.title = entry["title"].asString();
        return source;
    };
    const LLSD& listed = result["icestats"]["source"];
    if (listed.isArray())
    {
        for (LLSD::array_const_iterator it = listed.beginArray(); it != listed.endArray(); ++it)
        {
            sources.push_back(read_source(*it));
        }
    }
    else if (listed.isMap())
    {
        sources.push_back(read_source(listed));
    }

    std::string artist;
    std::string title;
    if (!llmusic::pickStatusSource(sources, mount, artist, title))
    {
        co_return;
    }
    self->onStreamStatus(artist, title, status_url);
}

void LLStreamingAudio_SoLoud::onStreamStatus(const std::string& artist, const std::string& title,
                                             const std::string& status_url)
{
    if (mStatusUrl != status_url)
    {
        LL_INFOS("StreamMetadata") << "Using stream status endpoint " << llmusic::loggableUrl(status_url) << LL_ENDL;
        mStatusUrl = status_url;
    }
    mStatusProbeFails = 0;

    if (artist.empty() && title.empty())
    {
        return;
    }

    mStatusValid = true;
    emitMetadata(artist, title);
}

void LLStreamingAudio_SoLoud::onStreamStatusFailed()
{
    // A previously working endpoint failing may be transient; forget it and re-probe. Repeated full-probe failures
    // disable the sidechannel for this stream.
    mStatusUrl.clear();
    ++mStatusProbeFails;
}
