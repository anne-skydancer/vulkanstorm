// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// One parcel music stream session: a worker thread that connects with curl, follows a playlist, runs the
// pipeline (ICY, decoder, resampler) and writes device-rate stereo frames into the ring the SoLoud voice
// reads. Everything the main thread needs comes back through atomics and one small mailbox.

#ifndef LL_MUSICSESSION_H
#define LL_MUSICSESSION_H

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "llmusicdecoder.h"
#include "llmusicring.h"

// The data the session thread (producer) and the voice (consumer) share. The voice holds a plain pointer to
// it; the player keeps the object alive until the voice is stopped.
struct LLMusicStream
{
    explicit LLMusicStream(size_t ring_frames) : ring(ring_frames) {}

    LLMusicRing ring;
    // The producer will write no more (finished, failed or stopped). The voice then drains the ring.
    std::atomic<bool> producerDone{false};

    // Written by the main thread
    std::atomic<bool> fadeOut{false};       // declick to silence: the voice is about to be stopped

    // Written by the voice (device thread), read by the main thread and by the next voice of this stream
    std::atomic<float> level{1.f};          // the fade envelope now
    std::atomic<unsigned> fadeDone{0};      // the newest fade request the envelope has reached
    std::atomic<bool> heard{false};         // the first audio frame has been played
    std::atomic<bool> drained{false};       // the producer is done and the ring is empty
};

class LLMusicSession
{
public:
    enum class State : int
    {
        Connecting,     // before the first decoded audio
        Streaming,      // audio is flowing
        Reconnecting,   // the connection dropped; backing off or connecting again
        Ended,          // a finite file finished
        Failed,         // gave up (network, certificate, unusable data)
        Unsupported     // a format that does not play (AAC, Opus, HLS): silent, one log line
    };

    struct Config
    {
        std::string url;            // as given, the label already removed
        std::string caFile;         // CURLOPT_CAINFO, empty for curl's own
        unsigned deviceRate = 48000;
    };

    LLMusicSession(const Config& config, std::shared_ptr<LLMusicStream> stream);
    ~LLMusicSession();    // asks the thread to stop and waits for it

    LLMusicSession(const LLMusicSession&) = delete;
    LLMusicSession& operator=(const LLMusicSession&) = delete;

    void start();
    // Does not wait; finished() says when the thread is done
    void requestStop() { mStop.store(true, std::memory_order_release); }
    bool finished() const { return mFinished.load(std::memory_order_acquire); }

    State state() const { return static_cast<State>(mState.load(std::memory_order_acquire)); }
    // Frames were decoded at least once in this session
    bool heardAudio() const { return mHeardAudio.load(std::memory_order_acquire); }
    // Titles that arrived since the last call, oldest first (any thread; the mailbox lock is tiny)
    void takeTitles(std::vector<llmusic::Title>& titles);
    bool hasTitles() const { return mHasTitles.load(std::memory_order_acquire); }

private:
    enum class Outcome { Stopped, Finished, Dropped, Failed, Unsupported };

    void run();
    Outcome playOnce();
    void setState(State state) { mState.store(static_cast<int>(state), std::memory_order_release); }
    bool sleepInterruptibly(unsigned milliseconds);
    void postTitles(std::vector<llmusic::Title>& titles);

    Config mConfig;
    std::shared_ptr<LLMusicStream> mStream;
    std::thread mThread;
    std::atomic<bool> mStop{false};
    std::atomic<bool> mFinished{false};
    std::atomic<int> mState{static_cast<int>(State::Connecting)};
    std::atomic<bool> mHeardAudio{false};
    std::atomic<bool> mAudioSinceConnect{false};
    std::atomic<bool> mHasTitles{false};
    std::mutex mMailboxMutex;
    std::vector<llmusic::Title> mTitles;
};

#endif // LL_MUSICSESSION_H
