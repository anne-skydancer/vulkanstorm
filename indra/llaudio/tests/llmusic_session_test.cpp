// The music session against a loopback server on 127.0.0.1 (no outside network): a body that stalls and a stop that
// must not wait for it, a 404 that fails at once, a 503 that backs off and reconnects, and a playlist that points
// at an "ICY 200 OK" MP3 stream whose audio reaches the ring and whose title reaches the mailbox.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "../test/lltut.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <curl/curl.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET SocketHandle;
static const SocketHandle INVALID_HANDLE = INVALID_SOCKET;
static void closeSocket(SocketHandle s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int SocketHandle;
static const SocketHandle INVALID_HANDLE = -1;
static void closeSocket(SocketHandle s) { close(s); }
#endif

#include "../llmusicsession.h"
#include "data/llmusic_test_mp3.h"

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        tut::fail(message);
    }
}

namespace
{

typedef std::chrono::steady_clock Clock;

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

template <class Predicate>
bool waitFor(Predicate predicate, double seconds)
{
    const Clock::time_point start = Clock::now();
    while (!predicate())
    {
        if (secondsSince(start) > seconds)
        {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

// A small HTTP server: one thread accepts, one thread per connection answers by the request path
class LoopbackServer
{
public:
    LoopbackServer()
    {
#ifdef _WIN32
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
#else
        signal(SIGPIPE, SIG_IGN);
#endif
        mListen = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (mListen == INVALID_HANDLE || bind(mListen, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
            listen(mListen, 8) != 0)
        {
            tut::fail("the loopback server could not listen");
        }
        socklen_t length = sizeof(address);
        getsockname(mListen, reinterpret_cast<sockaddr*>(&address), &length);
        mPort = ntohs(address.sin_port);
        mAccepter = std::thread([this]() { acceptLoop(); });
    }

    ~LoopbackServer()
    {
        mStop.store(true);
        mAccepter.join();
        for (std::thread& handler : mHandlers)
        {
            handler.join();
        }
        closeSocket(mListen);
    }

    std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(mPort) + path; }
    int requests() const { return mRequests.load(); }

private:
    void acceptLoop()
    {
        while (!mStop.load())
        {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(mListen, &readable);
            timeval timeout = {0, 50000};
            if (select(static_cast<int>(mListen) + 1, &readable, nullptr, nullptr, &timeout) <= 0)
            {
                continue;
            }
            const SocketHandle client = accept(mListen, nullptr, nullptr);
            if (client != INVALID_HANDLE)
            {
                mHandlers.emplace_back([this, client]() { serve(client); });
            }
        }
    }

    static bool sendAll(SocketHandle client, const std::string& data)
    {
        size_t sent = 0;
        while (sent < data.size())
        {
            const int count = send(client, data.data() + sent, static_cast<int>(data.size() - sent), 0);
            if (count <= 0)
            {
                return false;
            }
            sent += static_cast<size_t>(count);
        }
        return true;
    }

    // The fixture MP3 cut into pieces of 512 bytes, each followed by an ICY metadata block
    std::string icyBody() const
    {
        const std::string mp3(reinterpret_cast<const char*>(LLMUSIC_TEST_MP3), sizeof(LLMUSIC_TEST_MP3));
        std::string body;
        bool first = true;
        for (size_t offset = 0; offset + 512 <= mp3.size(); offset += 512)
        {
            body.append(mp3, offset, 512);
            if (first)
            {
                std::string block = "StreamTitle='Band - Tune';";
                block.resize(32, '\0');
                body.push_back(static_cast<char>(2)); // 2 x 16 bytes
                body += block;
                first = false;
            }
            else
            {
                body.push_back(static_cast<char>(0));
            }
        }
        return body;
    }

    void serve(SocketHandle client)
    {
        std::string request;
        char buffer[512];
        while (request.find("\r\n\r\n") == std::string::npos && request.size() < 8192)
        {
            const int count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0)
            {
                break;
            }
            request.append(buffer, static_cast<size_t>(count));
        }
        ++mRequests;
        const size_t path_start = request.find(' ') + 1;
        const std::string path = request.substr(path_start, request.find(' ', path_start) - path_start);

        if (path == "/missing")
        {
            sendAll(client, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        }
        else if (path == "/busy")
        {
            sendAll(client, "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        }
        else if (path == "/stall.mp3")
        {
            // A live stream that delivers a little and then nothing, with the connection open
            std::string head = "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n";
            for (int copy = 0; copy < 2; ++copy) // more than the decoder buffers before it decodes (4 KiB)
            {
                head.append(reinterpret_cast<const char*>(LLMUSIC_TEST_MP3), sizeof(LLMUSIC_TEST_MP3));
            }
            sendAll(client, head);
            while (!mStop.load())
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        else if (path == "/list.pls")
        {
            const std::string body = "[playlist]\nNumberOfEntries=1\nFile1=" + url("/icy.mp3") + "\nTitle1=Test\n";
            sendAll(client, "HTTP/1.0 200 OK\r\nContent-Type: audio/x-scpls\r\n\r\n" + body);
        }
        else if (path == "/icy.mp3")
        {
            // Shoutcast v1: not an HTTP status line
            sendAll(client, "ICY 200 OK\r\nicy-name: Test\r\nicy-metaint:512\r\nContent-Type: audio/mpeg\r\n\r\n" + icyBody());
        }
        closeSocket(client);
    }

    SocketHandle mListen = INVALID_HANDLE;
    unsigned short mPort = 0;
    std::atomic<bool> mStop{false};
    std::atomic<int> mRequests{0};
    std::thread mAccepter;
    std::list<std::thread> mHandlers; // only the accepter adds; joined after it ended
};

struct SessionRig
{
    explicit SessionRig(const std::string& url)
    {
        stream = std::make_shared<LLMusicStream>(48000 * 2);
        LLMusicSession::Config config;
        config.url = url;
        config.deviceRate = 48000;
        session.reset(new LLMusicSession(config, stream));
        session->start();
    }

    // The time the destructor takes: it asks the thread to stop and waits for it
    double stop()
    {
        const Clock::time_point start = Clock::now();
        session.reset();
        return secondsSince(start);
    }

    std::shared_ptr<LLMusicStream> stream;
    std::unique_ptr<LLMusicSession> session;
};

}

namespace tut
{
    struct music_session_test
    {
        music_session_test()
        {
            static std::once_flag once;
            std::call_once(once, []() {
                curl_global_init(CURL_GLOBAL_DEFAULT);
#ifdef _WIN32
                _putenv_s("NO_PROXY", "127.0.0.1");
#else
                setenv("NO_PROXY", "127.0.0.1", 1);
#endif
            });
        }
        LoopbackServer server;
    };
    typedef test_group<music_session_test> music_session_group_t;
    typedef music_session_group_t::object music_session_object_t;
    tut::music_session_group_t music_session_instance("LLMusicSession");

    // A body that stalls: audio starts, then nothing comes; ending the session does not wait for the server
    template<> template<>
    void music_session_object_t::test<1>()
    {
        SessionRig rig(server.url("/stall.mp3"));
        require(waitFor([&]() { return rig.session->state() == LLMusicSession::State::Streaming; }, 15.0),
                "the first frames play");
        require(rig.stream->ring.readableFrames() > 0, "audio is in the ring");
        std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the stall
        require(rig.session->state() == LLMusicSession::State::Streaming, "still waiting, not failed");
        const double seconds = rig.stop();
        require(seconds < 3.0, "the session ends promptly while the server stalls");
    }

    // A client error is final at once: one request, no reconnecting
    template<> template<>
    void music_session_object_t::test<2>()
    {
        SessionRig rig(server.url("/missing"));
        require(waitFor([&]() { return rig.session->state() == LLMusicSession::State::Failed; }, 10.0), "404 is Failed");
        require(waitFor([&]() { return rig.session->finished(); }, 5.0), "the thread has ended");
        require(server.requests() == 1, "no second request");
        require(rig.stream->producerDone.load(), "the voice is told the stream is over");
    }

    // A server error is worth another try: the session backs off and keeps the thread
    template<> template<>
    void music_session_object_t::test<3>()
    {
        SessionRig rig(server.url("/busy"));
        require(waitFor([&]() { return rig.session->state() == LLMusicSession::State::Reconnecting; }, 10.0),
                "503 is Reconnecting");
        require(!rig.session->finished(), "it has not given up");
        const double seconds = rig.stop();
        require(seconds < 3.0, "ending the session does not wait for the back-off");
    }

    // A playlist, then Shoutcast's ICY status line and in-band titles
    template<> template<>
    void music_session_object_t::test<4>()
    {
        SessionRig rig(server.url("/list.pls"));
        require(waitFor([&]() { return rig.session->hasTitles(); }, 15.0), "a title arrived");
        std::vector<llmusic::Title> titles;
        rig.session->takeTitles(titles);
        require(titles.size() == 1 && titles[0].artist == "Band" && titles[0].title == "Tune", "the title of the ICY block");
        require(waitFor([&]() { return rig.stream->ring.readableFrames() > 0 || rig.session->state() == LLMusicSession::State::Failed; },
                        10.0),
                "decoded audio");
        require(rig.stream->ring.readableFrames() > 1000, "frames reached the ring at the device rate");
        require(rig.session->state() != LLMusicSession::State::Failed, "not failed");
        require(rig.stop() < 3.0, "ends promptly");
    }
}
