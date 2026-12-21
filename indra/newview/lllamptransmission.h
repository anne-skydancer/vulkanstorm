// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <vector>

// The index passed in a lamp packet belongs to one fixed producer, not
// an atlas position. A repack changes neither its UVs nor its lifetime.
namespace lltint
{
using Word = std::uint32_t;
constexpr Word slots = 2048;
constexpr Word buckets = 4096 + 2048; // probe masks and separate overflow bits
constexpr Word hits = 1u << 22;
constexpr Word heapWords = slots + slots * buckets + 4 * hits;
constexpr Word binding = 6; // SSBO 7 belongs to the display's skin palette

class Directory
{
    struct Pair { Word live = 0, pending = 0; };
    std::map<Word, Pair> mFaces;
    std::vector<Word> mSpare;
    std::array<Word, slots> mOwners{};
    std::array<Word, slots> mGeneration{};
    Word mNext = 1;
    Word mFirst = slots, mPast = 0;
    bool mWrapped = false;
    void owner(Word index, Word token)
    {
        mOwners[index] = token;
        mFirst = std::min(mFirst, index);
        mPast = std::max(mPast, index + 1);
    }
    void give(Word index)
    {
        if (!index) return;
        owner(index, 0);
        mSpare.push_back(index);
    }
public:
    Word handle(Word key) const
    {
        const auto it = mFaces.find(key);
        return it == mFaces.end() ? 0 : it->second.live;
    }
    void begin(Word key)
    {
        auto& p = mFaces[key];
        give(p.pending);
        p.pending = 0;
    }
    Word reserve(Word key)
    {
        auto& dst = mFaces.at(key).pending;
        if (dst) return dst;
        while (!mSpare.empty() || mNext < slots)
        {
            Word index;
            if (mSpare.empty()) index = mNext++;
            else
            {
                index = mSpare.back();
                mSpare.pop_back();
            }
            if (mGeneration[index] == ~Word(0)/slots)
            {
                // Retire this slot until a complete reset. Other slots remain usable.
                mWrapped = true;
                continue;
            }
            owner(index, ++mGeneration[index] * slots + index);
            dst = index;
            break;
        }
        return dst;
    }
    template<class Upload> void flush(Upload upload)
    {
        if (mFirst < mPast) upload(mFirst, mPast - mFirst, mOwners.data() + mFirst);
        mFirst = slots;
        mPast = 0;
    }
    void publish(Word key)
    {
        const auto it = mFaces.find(key);
        if (it == mFaces.end()) return;
        auto& pair = it->second;
        give(pair.live);
        pair.live = pair.pending;
        pair.pending = 0;
        if (!pair.live) mFaces.erase(it);
    }
    void drop(Word key)
    {
        const auto it = mFaces.find(key);
        if (it == mFaces.end()) return;
        give(it->second.live);
        give(it->second.pending);
        mFaces.erase(it);
    }
    // When true, erase all old hits before reusing a generation.
    bool clear()
    {
        mFaces.clear();
        mSpare.clear();
        mNext = 1;
        mFirst = slots;
        mPast = 0;
        mOwners.fill(0);
        if (!mWrapped) return false;
        mWrapped = false;
        mGeneration.fill(0);
        return true;
    }
};

class Cache
{
public:
    class Binding
    {
        const Cache* mCache;
        int mGeneric = 0, mIndex = 0;
        std::int64_t mOffset = 0, mSize = 0;
    public:
        explicit Binding(const Cache& cache);
        ~Binding();
        Binding(const Binding&) = delete;
        Binding& operator=(const Binding&) = delete;
    };
    void prepare(bool enabled);
    void release();
    void begin(Word key, Word x, Word y);
    Word writer();
    void end();
    void publish(Word key) { mDirectory.publish(key); }
    void drop(Word key) { mDirectory.drop(key); }
    void clear();
    Word handle(Word key) const { return mStorage ? mDirectory.handle(key) : 0; }
    Word x() const { return mX; }
    Word y() const { return mY; }
private:
    Directory mDirectory;
    Word mStorage = 0;
    Word mKey = 0, mIndex = 0, mX = 0, mY = 0;
    bool mRecording = false, mAttempted = false;
};
}
