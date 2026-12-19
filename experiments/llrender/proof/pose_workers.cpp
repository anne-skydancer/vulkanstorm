// SPDX-License-Identifier: GPL-3.0-or-later
// Warm CPU-only benchmark. No live viewer objects or GL context are linked.
#define LLPROXY_GEOMETRY_FIXTURE
#include "llproxygeometry.h"
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace
{
using llproxy::Point;
using llproxy::Positions;
using Matrix = std::array<float, 16>;
struct Bind
{
    Point position;
    std::array<std::uint32_t, 4> joints;
    std::array<float, 4> weights;
};
static_assert(sizeof(Bind) == 44 && sizeof(Matrix) == 64 && sizeof(Point) == 12);
struct Packet
{
    std::vector<Bind> vertices;
    std::vector<Matrix> palette;
};
constexpr size_t lanes = 4;

void check(bool valid)
{
    if (!valid) throw std::runtime_error("invalid input or divergent output");
}

template<typename T> void read(T* dst, size_t count)
{
    check(std::fread(dst, sizeof(T), count, stdin) == count);
}

bool valid(const Point& p)
{
    return llproxy::bounded(p[0]) && llproxy::bounded(p[1]) && llproxy::bounded(p[2]);
}

bool pose(const Packet& src, Positions& dst, size_t first, size_t end)
{
    const auto matrix = [&](unsigned j) -> const float* {
        return j < src.palette.size() ? src.palette[j].data() : nullptr;
    };
    for (size_t i = first; i < end; ++i)
    {
        const auto& v = src.vertices[i];
        if (!valid(v.position) || !llproxy::skin(v.position.data(), v, matrix, dst[i]) ||
            !valid(dst[i])) return false;
    }
    return true;
}

// One generation outstanding. The caller retains both buffers until every
// worker has relinquished its disjoint output range, including on failure.
class Pool
{
    std::mutex mutex;
    std::condition_variable start, finished;
    const Packet* src = nullptr;
    Positions* dst = nullptr;
    unsigned generation = 0;
    size_t pending = 0;
    bool stop = false, ok = false;
    std::array<std::thread, lanes> threads;

    void worker(size_t id)
    {
        unsigned seen = 0;
        std::unique_lock lock(mutex);
        for (;;)
        {
            start.wait(lock, [&]{ return stop || generation != seen; });
            if (stop) return;
            seen = generation;
            const auto* packet = src;
            auto* positions = dst;
            const size_t n = packet->vertices.size();
            lock.unlock();
            const bool success = pose(*packet, *positions, n * id / lanes, n * (id + 1) / lanes);
            lock.lock();
            ok &= success;
            if (!--pending) finished.notify_one();
        }
    }

    void close()
    {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        start.notify_all();
        for (auto& t : threads) if (t.joinable()) t.join();
    }
public:
    Pool()
    {
        try
        {
            for (size_t id = 0; id < lanes; ++id) threads[id] = std::thread(&Pool::worker, this, id);
        }
        catch (...) { close(); throw; }
    }
    ~Pool() { close(); }
    bool run(const Packet& input, Positions& output)
    {
        std::unique_lock lock(mutex);
        src = &input;
        dst = &output;
        ok = true;
        pending = lanes;
        ++generation;
        start.notify_all();
        finished.wait(lock, [&]{return !pending;});
        src = nullptr;
        dst = nullptr;
        return ok;
    }
};

struct Frame
{
    Packet src;
    Positions expected;
};

void copy(const Packet& src, Packet& dst)
{
    std::memcpy(dst.palette.data(), src.palette.data(), src.palette.size() * sizeof(Matrix));
    std::memcpy(dst.vertices.data(), src.vertices.data(), src.vertices.size() * sizeof(Bind));
}
}

int main()
try
{
#ifdef _WIN32
    check(_setmode(_fileno(stdin), _O_BINARY) != -1);
#endif
    std::array<Frame, 6> frames;
    Pool pool;
    size_t differences = 0;
    double maxError = 0;
    for (Frame& f : frames)
    {
        std::uint32_t n, count;
        read(&n, 1);
        read(&count, 1);
        check(n > lanes && n <= 200000 && count > 0 && count <= 200000);
        f.src.vertices.resize(n);
        f.src.palette.resize(count);
        f.expected.resize(n);
        Positions independent(n), output(n);
        read(f.src.vertices.data(), n);
        read(f.src.palette.data(), count);
        read(independent.data(), n);
        check(pose(f.src, f.expected, 0, n));
        check(pool.run(f.src, output));
        check(std::memcmp(output.data(), f.expected.data(), n * sizeof(Point)) == 0);
        for (size_t i = 0; i < n; ++i)
        {
            for (size_t k = 0; k < 3; ++k)
            {
                const float x = output[i][k], y = independent[i][k];
                check(std::isfinite(y) && (x == y || std::nextafter(x, y) == y));
                differences += x != y;
                maxError = std::max(maxError, std::abs(double(x) - y));
            }
        }
        // A bad palette lookup in the last worker must reject the entire batch.
        auto& bad = f.src.vertices.back();
        Bind old = bad;
        bad.joints[0] = count;
        bad.weights[0] = 1.f;
        check(!pool.run(f.src, output));
        bad = old;
    }
    check(std::fgetc(stdin) == EOF);
    std::cout << "checked " << lanes << ' ' << differences << ' ' << maxError << '\n';
    Packet scratch;
    Positions output;
    for (int pass = -6; pass < 48; ++pass)
    {
        for (const Frame& f : frames)
        {
            const size_t n = f.src.vertices.size();
            output.resize(n);
            scratch.vertices.resize(n);
            scratch.palette.resize(f.src.palette.size());
            // Cycle first variant. Check all results outside the timed interval.
            std::array<double, 3> ms;
            for (size_t j = 0; j < ms.size(); ++j)
            {
                const size_t variant = (size_t(pass + 6) + j) % ms.size();
                std::fill(output.begin(), output.end(), Point{});
                const auto t = std::chrono::steady_clock::now();
                if (variant == 2) copy(f.src, scratch);
                const bool success = variant == 0 ? pose(f.src, output, 0, n)
                                                  : pool.run(variant == 2 ? scratch : f.src, output);
                ms[variant] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
                check(success && std::memcmp(output.data(), f.expected.data(), n * sizeof(Point)) == 0);
            }
            if (pass >= 0) std::cout << ms[0] << ' ' << ms[1] << ' ' << ms[2] << '\n';
        }
    }
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
