// The music ring: wrap-around, bounds, and a producer and a consumer on two threads (TSan runs this one).
// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "../test/lltut.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#include "../llmusicring.h"

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        tut::fail(message);
    }
}

namespace tut
{
    struct music_ring_test
    {
    };
    typedef test_group<music_ring_test> music_ring_group_t;
    typedef music_ring_group_t::object music_ring_object_t;
    tut::music_ring_group_t music_ring_instance("LLMusicRing");

    template<> template<>
    void music_ring_object_t::test<1>()
    {
        // The capacity is a power of two, at least the request
        LLMusicRing ring(100);
        require(ring.capacityFrames() == 128, "capacity rounds up to a power of two");
        require(ring.readableFrames() == 0 && ring.writableFrames() == 128, "starts empty");

        std::vector<float> in(200 * 2), out(200 * 2);
        for (size_t i = 0; i < 200; ++i)
        {
            in[2 * i] = static_cast<float>(i);
            in[2 * i + 1] = -static_cast<float>(i);
        }
        // More than fits: the rest is refused, nothing is overwritten
        require(ring.write(in.data(), 200) == 128, "a full ring takes its capacity");
        require(ring.write(in.data(), 1) == 0, "a full ring takes no more");
        require(ring.readableFrames() == 128, "readable");
        require(ring.read(out.data(), 100) == 100, "read part");
        for (size_t i = 0; i < 100; ++i)
        {
            require(out[2 * i] == static_cast<float>(i) && out[2 * i + 1] == -static_cast<float>(i), "frames in order");
        }
        // Wrap around the end of the storage
        require(ring.write(in.data() + 128 * 2, 60) == 60, "write across the end");
        require(ring.readableFrames() == 88, "88 frames");
        require(ring.read(out.data(), 200) == 88, "read what is there");
        for (size_t i = 0; i < 28; ++i)
        {
            require(out[2 * i] == static_cast<float>(100 + i), "first part after the wrap");
        }
        for (size_t i = 28; i < 88; ++i)
        {
            require(out[2 * i] == static_cast<float>(128 + (i - 28)), "second part after the wrap");
        }
        require(ring.read(out.data(), 1) == 0, "an empty ring gives nothing");
    }

    // A producer and a consumer on two threads with different chunk sizes: every frame arrives once, in order
    template<> template<>
    void music_ring_object_t::test<2>()
    {
        const uint32_t TOTAL = 1500000; // frame values stay exact in a float (below 2^24)
        LLMusicRing ring(1024);
        std::atomic<bool> failed{false};
        std::atomic<uint32_t> received{0};

        std::thread producer([&]() {
            std::vector<float> chunk(1000 * 2);
            uint32_t next = 0;
            uint32_t seed = 12345;
            while (next < TOTAL)
            {
                seed = seed * 1664525u + 1013904223u;
                const uint32_t want = 1 + (seed >> 16) % 999;
                const uint32_t count = want < TOTAL - next ? want : TOTAL - next;
                for (uint32_t i = 0; i < count; ++i)
                {
                    chunk[2 * i] = static_cast<float>(next + i);
                    chunk[2 * i + 1] = -static_cast<float>(next + i);
                }
                uint32_t done = 0;
                while (done < count)
                {
                    const size_t written = ring.write(chunk.data() + 2 * done, count - done);
                    done += static_cast<uint32_t>(written);
                    if (written == 0)
                    {
                        if (failed.load())
                        {
                            return; // the consumer gave up
                        }
                        std::this_thread::yield();
                    }
                }
                next += count;
            }
        });

        std::thread consumer([&]() {
            std::vector<float> chunk(700 * 2);
            uint32_t expect = 0;
            uint32_t seed = 987;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (expect < TOTAL && !failed.load())
            {
                seed = seed * 1664525u + 1013904223u;
                const size_t want = 1 + (seed >> 16) % 699;
                const size_t got = ring.read(chunk.data(), want);
                for (size_t i = 0; i < got; ++i)
                {
                    if (chunk[2 * i] != static_cast<float>(expect) || chunk[2 * i + 1] != -static_cast<float>(expect))
                    {
                        failed = true;
                        break;
                    }
                    ++expect;
                }
                received.store(expect);
                if (got == 0)
                {
                    if (std::chrono::steady_clock::now() > deadline)
                    {
                        failed = true;
                    }
                    std::this_thread::yield();
                }
            }
        });

        producer.join();
        consumer.join();
        require(!failed.load(), "frames lost, repeated or out of order");
        require(received.load() == TOTAL, "every frame arrived");
        require(ring.readableFrames() == 0, "nothing is left");
    }
}
