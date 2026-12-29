// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>
#include <vector>

// Loading is streamed, not dumped (owner, 2026-12-28). The buffer between the download and the viewer: what has arrived
// waits here and is taken out at a steady pace, the most urgent first. Whoever asks for more counts what waits, so a
// full buffer slows the asking down. Only what nobody waits for any more is dropped. One thread only.
namespace llmeshstream
{
// What one frame takes in. The bytes stand for the work that follows: shapes are built and sent to the card from them.
struct Pace
{
    double seconds = 0.004;
    std::size_t bytes = 16 * 1024 * 1024;

    // The pace belongs to the clock, not to the frame: this is the share of a frame of a twentieth of a second, a
    // shorter one takes in less and a longer one more. Otherwise people would come in slowest while the frames are
    // slow. Two seconds' worth at most.
    static Pace after(double frame_seconds)
    {
        const double frames = std::clamp(frame_seconds / 0.05, 0.01, 40.);
        return { 0.004 * frames, (std::size_t)(16. * 1024. * 1024. * frames) };
    }
};

// Optional development counters. A subscriber can disappear before sorting
// or during a preceding callback. Neither case consumes a delivery share.
struct Consumption
{
    std::size_t served = 0, bytes = 0, discarded_bytes = 0;
};

template<class T>
class Buffer
{
public:
    void add(T what, std::size_t bytes, double now) { mPieces.push_back({ std::move(what), bytes, now, 0.f }); }

    std::size_t size() const { return mPieces.size(); }

    template<class Test>
    bool any(Test test) const
    {
        return std::any_of(mPieces.begin(), mPieces.end(), [&](const Piece& piece) { return test(piece.what); });
    }

    template<class Test>
    void drop(Test test, Consumption* sample = nullptr)
    {
        std::erase_if(mPieces, [&](const Piece& piece)
        {
            if (!test(piece.what)) return false;
            if (sample) sample->discarded_bytes += piece.bytes;
            return true;
        });
    }

    // One frame's share. The first piece always goes, however big. Pieces of one person that arrived together are
    // equally urgent and go together; a piece that waits becomes more urgent, so someone far away gets a turn too.
    template<class Clock, class Urgency, class Abandoned, class Give>
    void play(const Pace& pace, Clock clock, Urgency urgency, Abandoned abandoned, Give give,
              Consumption* sample = nullptr)
    {
        if (mPieces.empty())
        {
            return;
        }
        const double begin = clock();
        for (Piece& piece : mPieces)
        {
            piece.urgency = (std::max(urgency(piece.what), 0.f) + 0.01f) * (1.f + (float)(begin - piece.since));
        }
        std::stable_sort(mPieces.begin(), mPieces.end(), [](const Piece& a, const Piece& b) { return a.urgency > b.urgency; });
        std::size_t count = 0, remaining = pace.bytes;
        while (count < mPieces.size())
        {
            const auto& piece = mPieces[count];
            // A previous callback can cancel an entire pending result. Charge
            // one decoded payload for each result that still has subscribers.
            if (count && abandoned(piece.what))
            {
                if (sample) sample->discarded_bytes += piece.bytes;
                ++count;
                continue;
            }
            if (count && (piece.bytes > remaining || clock() - begin >= pace.seconds)) break;
            remaining -= (std::min)(remaining, piece.bytes);
            if (sample)
            {
                ++sample->served;
                sample->bytes += piece.bytes;
            }
            give(piece.what);
            ++count;
        }
        mPieces.erase(mPieces.begin(), std::next(mPieces.begin(), (std::ptrdiff_t)count));
    }

private:
    struct Piece
    {
        T what;
        std::size_t bytes;
        double since;
        float urgency;
    };
    std::vector<Piece> mPieces;
};
}
