// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)

#include "linden_common.h"

#include "llmusicsession.h"

#include <chrono>
#include <cstring>
#include <system_error>

#include <curl/curl.h>

#include "llmusicparse.h"
#include "llmusicpipeline.h"
#include "llproxy.h"

namespace
{

const char* const LOG_TAG = "MusicStream";
const size_t PLAYLIST_LIMIT = 64 * 1024;
const int MAX_HOPS = 3;
const int MAX_ATTEMPTS = 5;

bool startsWithHttps(const std::string& url)
{
    static const char prefix[] = "https://";
    for (size_t i = 0; i < sizeof(prefix) - 1; ++i)
    {
        if (i >= url.size() || std::tolower(static_cast<unsigned char>(url[i])) != prefix[i])
        {
            return false;
        }
    }
    return true;
}

// The viewer's curl is initialised before audio starts (LLAppCoreHttp::init). One easy handle in its own multi
// handle, polled in slices of 20 ms so that a stop request is seen quickly.
class CurlSource final : public llmusic::ChunkSource
{
public:
    CurlSource(const std::atomic<bool>& stop, const std::string& ca_file) : mStop(stop), mCaFile(ca_file) {}

    ~CurlSource() override
    {
        if (mMulti && mEasy)
        {
            curl_multi_remove_handle(mMulti, mEasy);
        }
        if (mEasy)
        {
            curl_easy_cleanup(mEasy);
        }
        if (mMulti)
        {
            curl_multi_cleanup(mMulti);
        }
        curl_slist_free_all(mRequestHeaders);
        curl_slist_free_all(mStatusAliases);
    }

    bool open(const std::string& url)
    {
        mEasy = curl_easy_init();
        mMulti = curl_multi_init();
        if (!mEasy || !mMulti)
        {
            return false;
        }
        // A Shoutcast v1 server answers "ICY 200 OK"; curl takes only "HTTP/" status lines otherwise
        mStatusAliases = curl_slist_append(nullptr, "ICY");
        mRequestHeaders = curl_slist_append(nullptr, "Icy-MetaData: 1");

        curl_easy_setopt(mEasy, CURLOPT_URL, url.c_str());
        curl_easy_setopt(mEasy, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
        curl_easy_setopt(mEasy, CURLOPT_HTTP200ALIASES, mStatusAliases);
        curl_easy_setopt(mEasy, CURLOPT_HTTPHEADER, mRequestHeaders);
        // A product name without "Mozilla": Shoutcast v1 serves a web page to browsers
        curl_easy_setopt(mEasy, CURLOPT_USERAGENT, "Vulkanstorm-Music/1");
        curl_easy_setopt(mEasy, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(mEasy, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(mEasy, CURLOPT_PROTOCOLS_STR, "http,https");
        // A redirect never leaves https for http: the first URL's scheme is the floor
        curl_easy_setopt(mEasy, CURLOPT_REDIR_PROTOCOLS_STR, startsWithHttps(url) ? "https" : "http,https");
        curl_easy_setopt(mEasy, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(mEasy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(mEasy, CURLOPT_CONNECTTIMEOUT, 10L);
        // A stall: under 1 byte a second for 15 seconds
        curl_easy_setopt(mEasy, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(mEasy, CURLOPT_LOW_SPEED_TIME, 15L);
        // Certificates are always checked
        curl_easy_setopt(mEasy, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(mEasy, CURLOPT_SSL_VERIFYHOST, 2L);
        if (!mCaFile.empty())
        {
            curl_easy_setopt(mEasy, CURLOPT_CAINFO, mCaFile.c_str());
        }
        LLProxy::applyProxySettings(mEasy);
        curl_easy_setopt(mEasy, CURLOPT_WRITEFUNCTION, &CurlSource::writeCallback);
        curl_easy_setopt(mEasy, CURLOPT_WRITEDATA, this);
        curl_easy_setopt(mEasy, CURLOPT_HEADERFUNCTION, &CurlSource::headerCallback);
        curl_easy_setopt(mEasy, CURLOPT_HEADERDATA, this);
        return curl_multi_add_handle(mMulti, mEasy) == CURLM_OK;
    }

    // Blocks until the body starts (the headers are then complete) or the transfer ends
    Status waitHeaders()
    {
        while (mIncoming.empty() && !mDone)
        {
            if (mStop.load(std::memory_order_acquire))
            {
                return Status::Aborted;
            }
            pumpOnce();
        }
        if (!mIncoming.empty())
        {
            return Status::Data;
        }
        return mResult == CURLE_OK ? Status::End : Status::Error;
    }

    Status fetch(std::vector<uint8_t>& chunk) override
    {
        while (true)
        {
            if (!mIncoming.empty())
            {
                chunk.swap(mIncoming);
                mIncoming.clear();
                return Status::Data;
            }
            if (mDone)
            {
                return mResult == CURLE_OK ? Status::End : Status::Error;
            }
            if (mStop.load(std::memory_order_acquire))
            {
                return Status::Aborted;
            }
            pumpOnce();
        }
    }

    std::string contentType() const { return mContentType; }
    size_t icyMetaInt() const { return mIcyMetaInt; }
    CURLcode result() const { return mResult; }
    long httpStatus() const
    {
        long status = 0;
        curl_easy_getinfo(mEasy, CURLINFO_RESPONSE_CODE, &status);
        return status;
    }
    // A body with a length is a file; without one it is a live stream
    bool finite() const
    {
        curl_off_t length = -1;
        curl_easy_getinfo(mEasy, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
        return length >= 0;
    }

private:
    static size_t writeCallback(char* data, size_t size, size_t count, void* user)
    {
        CurlSource* self = static_cast<CurlSource*>(user);
        self->mIncoming.insert(self->mIncoming.end(), reinterpret_cast<uint8_t*>(data),
                               reinterpret_cast<uint8_t*>(data) + size * count);
        return size * count;
    }

    static size_t headerCallback(char* data, size_t size, size_t count, void* user)
    {
        CurlSource* self = static_cast<CurlSource*>(user);
        std::string line(data, size * count);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        {
            line.pop_back();
        }
        if (line.compare(0, 5, "HTTP/") == 0 || line.compare(0, 4, "ICY ") == 0)
        {
            // A new response (a redirect has its own headers)
            self->mContentType.clear();
            self->mIcyMetaInt = 0;
            return size * count;
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos)
        {
            return size * count;
        }
        std::string name = line.substr(0, colon);
        for (char& c : name)
        {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        const std::string value = line.substr(colon + 1);
        if (name == "content-type")
        {
            self->mContentType = value;
        }
        else if (name == "icy-metaint")
        {
            self->mIcyMetaInt = llmusic::parseIcyMetaInt(value);
        }
        return size * count;
    }

    void pumpOnce()
    {
        int running = 0;
        curl_multi_perform(mMulti, &running);
        int queued = 0;
        while (CURLMsg* message = curl_multi_info_read(mMulti, &queued))
        {
            if (message->msg == CURLMSG_DONE)
            {
                mDone = true;
                mResult = message->data.result;
            }
        }
        if (running == 0 && !mDone)
        {
            mDone = true;
            mResult = CURLE_RECV_ERROR;
        }
        if (mIncoming.empty() && !mDone)
        {
            curl_multi_poll(mMulti, nullptr, 0, 20, nullptr);
        }
    }

    const std::atomic<bool>& mStop;
    std::string mCaFile;
    CURL* mEasy = nullptr;
    CURLM* mMulti = nullptr;
    curl_slist* mRequestHeaders = nullptr;
    curl_slist* mStatusAliases = nullptr;
    std::vector<uint8_t> mIncoming;
    std::string mContentType;
    size_t mIcyMetaInt = 0;
    bool mDone = false;
    CURLcode mResult = CURLE_OK;
};

// What cannot get better by trying again: a refused certificate, or a client error of the server
bool permanentFailure(const CurlSource& source)
{
    switch (source.result())
    {
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_UNSUPPORTED_PROTOCOL:
    case CURLE_URL_MALFORMAT:
    case CURLE_TOO_MANY_REDIRECTS:
        return true;
    case CURLE_HTTP_RETURNED_ERROR:
    {
        const long status = source.httpStatus();
        return status >= 400 && status < 500 && status != 408 && status != 429;
    }
    default:
        return false;
    }
}

}

LLMusicSession::LLMusicSession(const Config& config, std::shared_ptr<LLMusicStream> stream)
    : mConfig(config), mStream(std::move(stream))
{
}

LLMusicSession::~LLMusicSession()
{
    requestStop();
    if (mThread.joinable())
    {
        mThread.join();
    }
}

void LLMusicSession::start()
{
    try
    {
        mThread = std::thread([this]() { run(); });
    }
    catch (const std::system_error& e)
    {
        LL_WARNS(LOG_TAG) << "Could not start the music thread: " << e.what() << LL_ENDL;
        setState(State::Failed);
        mStream->producerDone.store(true, std::memory_order_release);
        mFinished.store(true, std::memory_order_release);
    }
}

void LLMusicSession::takeTitles(std::vector<llmusic::Title>& titles)
{
    std::lock_guard<std::mutex> lock(mMailboxMutex);
    titles.insert(titles.end(), mTitles.begin(), mTitles.end());
    mTitles.clear();
    mHasTitles.store(false, std::memory_order_release);
}

void LLMusicSession::postTitles(std::vector<llmusic::Title>& titles)
{
    if (titles.empty())
    {
        return;
    }
    std::lock_guard<std::mutex> lock(mMailboxMutex);
    mTitles.insert(mTitles.end(), titles.begin(), titles.end());
    mHasTitles.store(true, std::memory_order_release);
    titles.clear();
}

bool LLMusicSession::sleepInterruptibly(unsigned milliseconds)
{
    for (unsigned waited = 0; waited < milliseconds; waited += 20)
    {
        if (mStop.load(std::memory_order_acquire))
        {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return !mStop.load(std::memory_order_acquire);
}

void LLMusicSession::run()
{
    try
    {
        int attempts = 0;
        while (!mStop.load(std::memory_order_acquire))
        {
            mAudioSinceConnect.store(false, std::memory_order_relaxed);
            const Outcome outcome = playOnce();
            if (outcome == Outcome::Stopped)
            {
                break;
            }
            if (outcome == Outcome::Finished)
            {
                setState(State::Ended);
                break;
            }
            if (outcome == Outcome::Unsupported)
            {
                setState(State::Unsupported);
                break;
            }
            if (outcome == Outcome::Failed)
            {
                setState(State::Failed);
                break;
            }
            // Dropped: connection lost, stalled, or a live stream ended. Back off 1, 2, 4, 8, 16 s; audio since the
            // last connect starts the count again.
            if (mAudioSinceConnect.load(std::memory_order_relaxed))
            {
                attempts = 0;
            }
            if (attempts >= MAX_ATTEMPTS)
            {
                LL_WARNS(LOG_TAG) << "Giving up on " << llmusic::loggableUrl(mConfig.url) << " after " << attempts << " attempts" << LL_ENDL;
                setState(State::Failed);
                break;
            }
            setState(State::Reconnecting);
            const unsigned wait_ms = 1000u << attempts;
            ++attempts;
            LL_INFOS(LOG_TAG) << "Reconnecting to " << llmusic::loggableUrl(mConfig.url) << " in " << wait_ms / 1000 << " s" << LL_ENDL;
            if (!sleepInterruptibly(wait_ms))
            {
                break;
            }
        }
    }
    catch (const std::exception& e)
    {
        LL_WARNS(LOG_TAG) << "Music session ended by an exception: " << e.what() << LL_ENDL;
        setState(State::Failed);
    }
    mStream->producerDone.store(true, std::memory_order_release);
    mFinished.store(true, std::memory_order_release);
}

// One connection: resolve a playlist (at most MAX_HOPS), then decode into the ring until it ends
LLMusicSession::Outcome LLMusicSession::playOnce()
{
    std::unique_ptr<CurlSource> source;
    std::string url = mConfig.url;
    std::string content_type;
    for (int hop = 0;; ++hop)
    {
        if (hop > MAX_HOPS)
        {
            LL_WARNS(LOG_TAG) << "Too many playlists in a row at " << llmusic::loggableUrl(mConfig.url) << LL_ENDL;
            return Outcome::Failed;
        }
        source.reset(new CurlSource(mStop, mConfig.caFile));
        if (!source->open(url))
        {
            LL_WARNS(LOG_TAG) << "Could not start the transfer for " << llmusic::loggableUrl(url) << LL_ENDL;
            return Outcome::Failed;
        }
        const llmusic::ChunkSource::Status status = source->waitHeaders();
        if (status == llmusic::ChunkSource::Status::Aborted)
        {
            return Outcome::Stopped;
        }
        if (status != llmusic::ChunkSource::Status::Data)
        {
            LL_WARNS(LOG_TAG) << "Could not connect to " << llmusic::loggableUrl(url) << ": " << curl_easy_strerror(source->result())
                              << " (HTTP " << source->httpStatus() << ")" << LL_ENDL;
            return permanentFailure(*source) ? Outcome::Failed : Outcome::Dropped;
        }
        content_type = source->contentType();
        const llmusic::PlaylistKind kind = llmusic::classifyPlaylist(content_type, url);
        if (kind == llmusic::PlaylistKind::Audio)
        {
            break;
        }
        if (kind == llmusic::PlaylistKind::Hls)
        {
            LL_INFOS(LOG_TAG) << "The stream " << llmusic::loggableUrl(url) << " is an HLS playlist; HLS does not play, so it stays silent" << LL_ENDL;
            return Outcome::Unsupported;
        }

        std::string body;
        std::vector<uint8_t> chunk;
        while (true)
        {
            const llmusic::ChunkSource::Status next = source->fetch(chunk);
            if (next == llmusic::ChunkSource::Status::Aborted)
            {
                return Outcome::Stopped;
            }
            if (next == llmusic::ChunkSource::Status::Error)
            {
                LL_WARNS(LOG_TAG) << "The playlist " << llmusic::loggableUrl(url) << " was cut off; not using what arrived" << LL_ENDL;
                return Outcome::Dropped;
            }
            if (next != llmusic::ChunkSource::Status::Data)
            {
                break;
            }
            body.append(reinterpret_cast<const char*>(chunk.data()), chunk.size());
            if (body.size() > PLAYLIST_LIMIT)
            {
                LL_WARNS(LOG_TAG) << "The playlist " << llmusic::loggableUrl(url) << " is larger than " << PLAYLIST_LIMIT << " bytes" << LL_ENDL;
                return Outcome::Failed;
            }
        }
        if (llmusic::looksLikeHls(body))
        {
            LL_INFOS(LOG_TAG) << "The stream " << llmusic::loggableUrl(url) << " is an HLS playlist; HLS does not play, so it stays silent" << LL_ENDL;
            return Outcome::Unsupported;
        }
        const std::vector<std::string> entries = llmusic::parsePlaylist(body);
        if (entries.empty())
        {
            LL_WARNS(LOG_TAG) << "The playlist " << llmusic::loggableUrl(url) << " has no http or https entry" << LL_ENDL;
            return Outcome::Failed;
        }
        LL_INFOS(LOG_TAG) << "Playlist " << llmusic::loggableUrl(url) << " -> " << llmusic::loggableUrl(entries[0]) << LL_ENDL;
        url = entries[0];
    }

    llmusic::Pipeline::Config config;
    config.contentType = content_type;
    config.icyMetaInt = source->icyMetaInt();
    config.targetRate = mConfig.deviceRate;
    llmusic::Pipeline pipeline(*source, config);
    switch (pipeline.open())
    {
    case llmusic::Pipeline::OpenResult::Ok:
        break;
    case llmusic::Pipeline::OpenResult::Aborted:
        return Outcome::Stopped;
    case llmusic::Pipeline::OpenResult::Unsupported:
        LL_INFOS(LOG_TAG) << "The stream " << llmusic::loggableUrl(url) << " is " << llmusic::formatName(pipeline.format()) << " (content type '"
                          << content_type << "'); only MP3 and Ogg Vorbis play, so it stays silent" << LL_ENDL;
        return Outcome::Unsupported;
    default:
        return Outcome::Dropped;
    }
    LL_INFOS(LOG_TAG) << "Playing " << llmusic::loggableUrl(url) << " as " << llmusic::formatName(pipeline.format())
                      << (config.icyMetaInt ? ", with ICY metadata" : "") << LL_ENDL;
    const bool finite = source->finite();

    std::vector<float> frames;
    std::vector<llmusic::Title> titles;
    size_t offset = 0; // in frames
    while (!mStop.load(std::memory_order_acquire))
    {
        if (offset * 2 >= frames.size())
        {
            frames.clear();
            offset = 0;
            const llmusic::Pipeline::Step step = pipeline.decode(frames);
            pipeline.takeTitles(titles);
            postTitles(titles);
            if (step == llmusic::Pipeline::Step::Aborted)
            {
                return Outcome::Stopped;
            }
            if (step == llmusic::Pipeline::Step::End)
            {
                return finite ? Outcome::Finished : Outcome::Dropped;
            }
            if (step == llmusic::Pipeline::Step::Error)
            {
                LL_WARNS(LOG_TAG) << "Decoding " << llmusic::loggableUrl(url) << " failed" << LL_ENDL;
                return Outcome::Dropped;
            }
            if (frames.empty())
            {
                continue;
            }
            mAudioSinceConnect.store(true, std::memory_order_relaxed);
            setState(State::Streaming);
        }
        const size_t written = mStream->ring.write(frames.data() + offset * 2, frames.size() / 2 - offset);
        offset += written;
        if (written == 0)
        {
            // The ring holds seconds of audio: wait for room in slices
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    return Outcome::Stopped;
}
