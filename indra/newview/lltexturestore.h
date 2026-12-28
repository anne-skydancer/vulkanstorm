// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LL_LLTEXTURESTORE_H
#define LL_LLTEXTURESTORE_H

// One file that keeps many textures by UUID: textures.store and sculpts.store (LLTextureCache).
//
//   head      4 KB: what the file is, the number of index lines, and the decoder that made the pictures
//   index     one line of 64 bytes for each entry. It is read once and stays in main memory, so "is it there?" never
//             touches the disk.
//   contents  each entry has one place of whole 4 KB steps: its picture (plain pixels), then its data
//
// textures.store: the picture is the small first version, the data is the texture as downloaded so far.
// sculpts.store: the picture is the whole sculpt map, and there is no data.
//
// The file grows in steps of 64 MB up to its limit. A new entry takes the smallest free place it fits in; when there is
// none, the entries unused for the longest time go first.
//
// Damage and crashes. Every line, picture and data stretch has a checksum, and those of the contents start with the UUID,
// so another entry's contents never pass. What fails is not there, and is downloaded again. The order on disk is: the lines
// of the entries that went, the contents of the new one, then its line. A crash at any point leaves each line either
// whole and pointing to its own contents, or gone.
//
// Threads. mWriting is held by whoever changes the file (put, flush, clear). mMutex guards what is in main memory and is
// never held during a disk access, so find() and remove() are quick on any thread. Reading holds no lock: if the place is
// given to another entry meanwhile, the checksum fails.
//
// No viewer libraries here: tests/lltexturestore_test.cpp builds on its own.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#include "llwin32headers.h"
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// A file read and written at given positions. Each call does all of it or returns false.
class LLStoreFile
{
public:
    LLStoreFile() = default;
    ~LLStoreFile() { close(); }
    LLStoreFile(const LLStoreFile&) = delete;
    LLStoreFile& operator=(const LLStoreFile&) = delete;

#ifdef _WIN32
    bool open(const std::filesystem::path& name, bool read_only)
    {
        close();
        mFile = CreateFileW(name.c_str(), read_only ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            read_only ? OPEN_EXISTING : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return isOpen();
    }

    void close()
    {
        if (isOpen())
        {
            CloseHandle(mFile);
            mFile = INVALID_HANDLE_VALUE;
        }
    }

    bool isOpen() const { return mFile != INVALID_HANDLE_VALUE; }

    bool read(std::uint64_t position, void* to, std::uint32_t bytes) const
    {
        OVERLAPPED at = overlapped(position);
        DWORD done = 0;
        return ReadFile(mFile, to, bytes, &done, &at) && done == bytes;
    }

    bool write(std::uint64_t position, const void* from, std::uint32_t bytes)
    {
        OVERLAPPED at = overlapped(position);
        DWORD done = 0;
        return WriteFile(mFile, from, bytes, &done, &at) && done == bytes;
    }

    // New room reads as zeros. False when the disk has no room.
    bool resize(std::uint64_t bytes)
    {
        FILE_END_OF_FILE_INFO end;
        end.EndOfFile.QuadPart = static_cast<LONGLONG>(bytes);
        return SetFileInformationByHandle(mFile, FileEndOfFileInfo, &end, sizeof(end)) != 0;
    }

    std::uint64_t size() const
    {
        LARGE_INTEGER bytes;
        return GetFileSizeEx(mFile, &bytes) ? static_cast<std::uint64_t>(bytes.QuadPart) : 0;
    }

private:
    static OVERLAPPED overlapped(std::uint64_t position)
    {
        OVERLAPPED at = {};
        at.Offset = static_cast<DWORD>(position);
        at.OffsetHigh = static_cast<DWORD>(position >> 32);
        return at;
    }

    HANDLE mFile = INVALID_HANDLE_VALUE;
#else
    bool open(const std::filesystem::path& name, bool read_only)
    {
        close();
        mFile = ::open(name.c_str(), (read_only ? O_RDONLY : O_RDWR | O_CREAT) | O_CLOEXEC, 0600);
        return isOpen();
    }

    void close()
    {
        if (isOpen())
        {
            ::close(mFile);
            mFile = -1;
        }
    }

    bool isOpen() const { return mFile >= 0; }

    bool read(std::uint64_t position, void* to, std::uint32_t bytes) const
    {
        return whole(bytes, [&](std::uint32_t done)
        {
            return ::pread(mFile, static_cast<char*>(to) + done, bytes - done, static_cast<off_t>(position + done));
        });
    }

    bool write(std::uint64_t position, const void* from, std::uint32_t bytes)
    {
        return whole(bytes, [&](std::uint32_t done)
        {
            return ::pwrite(mFile, static_cast<const char*>(from) + done, bytes - done, static_cast<off_t>(position + done));
        });
    }

    // New room reads as zeros. False when the disk has no room.
    bool resize(std::uint64_t bytes)
    {
        const std::uint64_t now = size();
        if (bytes > now)
        {
            const int error = ::posix_fallocate(mFile, static_cast<off_t>(now), static_cast<off_t>(bytes - now));
            if (error != EINVAL && error != EOPNOTSUPP) // a file system that cannot reserve (ZFS) only gets the new size
            {
                return error == 0;
            }
        }
        return ::ftruncate(mFile, static_cast<off_t>(bytes)) == 0;
    }

    std::uint64_t size() const
    {
        struct stat info;
        return ::fstat(mFile, &info) == 0 ? static_cast<std::uint64_t>(info.st_size) : 0;
    }

private:
    template <typename PART>
    static bool whole(std::uint32_t bytes, PART part)
    {
        std::uint32_t done = 0;
        while (done < bytes)
        {
            const ssize_t count = part(done);
            if (count > 0)
            {
                done += static_cast<std::uint32_t>(count);
            }
            else if (count == 0 || errno != EINTR)
            {
                return false;
            }
        }
        return true;
    }

    int mFile = -1;
#endif
};

// The free places of the file, in steps. Neighbours are always joined.
class LLStoreSpace
{
public:
    void clear()
    {
        mByStart.clear();
        mBySize.clear();
    }

    void give(std::uint32_t start, std::uint32_t steps)
    {
        auto next = mByStart.lower_bound(start);
        if (next != mByStart.begin())
        {
            auto before = std::prev(next);
            if (before->first + before->second == start)
            {
                start = before->first;
                steps += before->second;
                mBySize.erase({ before->second, before->first });
                mByStart.erase(before);
            }
        }
        if (next != mByStart.end() && start + steps == next->first)
        {
            steps += next->second;
            mBySize.erase({ next->second, next->first });
            mByStart.erase(next);
        }
        mByStart.emplace(start, steps);
        mBySize.emplace(steps, start);
    }

    // The smallest free place that is large enough, the first of equals.
    bool take(std::uint32_t steps, std::uint32_t& start)
    {
        const auto best = mBySize.lower_bound({ steps, 0 });
        if (best == mBySize.end())
        {
            return false;
        }
        const std::uint32_t had = best->first;
        start = best->second;
        mBySize.erase(best);
        mByStart.erase(start);
        if (had > steps)
        {
            mByStart.emplace(start + steps, had - steps);
            mBySize.emplace(had - steps, start + steps);
        }
        return true;
    }

private:
    std::map<std::uint32_t, std::uint32_t> mByStart;            // start, steps
    std::set<std::pair<std::uint32_t, std::uint32_t>> mBySize;  // steps, start
};

// FILE_TYPE is LLStoreFile; the test puts one in its place that lives in memory and can fail.
template <class FILE_TYPE>
class LLTextureStoreOn
{
public:
    using Id = std::array<std::uint8_t, 16>;
    using Checksum = std::uint32_t (*)(std::uint32_t so_far, const void* data, std::size_t bytes);

    static constexpr std::uint32_t STEP = 4096;
    static constexpr std::uint32_t LINES_PER_PAGE = 64;             // the index is written in pages of 4 KB
    static constexpr std::uint32_t GROWTH = 64 * 1024 * 1024 / STEP; // steps

    // A line of the index, as it is in the file.
    struct Entry
    {
        Id mId = {};
        std::uint32_t mStart = 0;       // its place: the first step, counted from the start of the file
        std::uint32_t mLength = 0;      // bytes of data
        std::uint32_t mWhole = 0;       // bytes of the complete original
        std::uint16_t mWidth = 0;       // the picture
        std::uint16_t mHeight = 0;
        std::uint8_t mComponents = 0;
        std::uint8_t mLevel = 0;        // how many times it was halved from the original
        std::uint8_t mKind = FREE;
        std::uint8_t mUnused = 0;
        std::uint32_t mUsed = 0;        // last use, seconds since 1970
        std::uint32_t mPictureSum = 0;
        std::uint32_t mDataSum = 0;
        std::uint32_t mUnused2[3] = {};
        std::uint32_t mLineSum = 0;     // of all the above

        std::uint64_t pictureBytes() const { return std::uint64_t(mWidth) * mHeight * mComponents; }
        std::uint64_t bytes() const { return pictureBytes() + mLength; }
        std::uint64_t steps() const { return (bytes() + STEP - 1) / STEP; }
    };
    static_assert(sizeof(Entry) == 64 && LINES_PER_PAGE * sizeof(Entry) == STEP, "a line of the index is 64 bytes in the file");

    static constexpr std::uint8_t FREE = 0;
    static constexpr std::uint8_t STORED = 1;   // a line of another kind is dropped when the file is opened

    struct Picture
    {
        std::uint16_t mWidth = 0;
        std::uint16_t mHeight = 0;
        std::uint8_t mComponents = 0;
        std::uint8_t mLevel = 0;
        const std::uint8_t* mPixels = nullptr;
    };

    explicit LLTextureStoreOn(Checksum checksum) : mChecksum(checksum) {}
    LLTextureStoreOn(const LLTextureStoreOn&) = delete;
    LLTextureStoreOn& operator=(const LLTextureStoreOn&) = delete;

    // Before any other call. A file that is missing, damaged in its head, or made by another version or decoder is started
    // anew; one that is larger than the limit is cut, and what lay beyond goes. Read only (a second viewer): the index is
    // read as it is at that moment, nothing is changed, and a file that cannot be used stays closed.
    bool open(const std::filesystem::path& name, std::uint64_t limit, std::uint32_t lines, const std::string& made_with,
              std::uint32_t now, bool read_only)
    {
        std::lock_guard<std::mutex> writing(mWriting);
        std::lock_guard<std::mutex> lock(mMutex);
        mPictures.close();
        mReadOnly = read_only;
        mHead = Head();
        mHead.mLines = (lines + LINES_PER_PAGE - 1) / LINES_PER_PAGE * LINES_PER_PAGE;
        made_with.copy(mHead.mMadeWith, sizeof(mHead.mMadeWith) - 1);
        mHead.mSum = mChecksum(0, &mHead, offsetof(Head, mSum));
        mFirst = 1 + mHead.mLines / LINES_PER_PAGE;
        mLimit = static_cast<std::uint32_t>(std::min<std::uint64_t>(limit / STEP, UINT32_MAX / 2));
        if (mLimit <= mFirst || !mFile.open(name, read_only))
        {
            return false;
        }
        if (!(load(now) || (!read_only && start())) || !mPictures.open(name, true))
        {
            mFile.close();
            return false;
        }
        return true;
    }

    bool isOpen() const { return mPictures.isOpen(); }

    // Everything goes.
    bool clear()
    {
        std::lock_guard<std::mutex> writing(mWriting);
        std::lock_guard<std::mutex> lock(mMutex);
        return isOpen() && !mReadOnly && start();
    }

    // The entry's line, and a note that it was used now.
    bool find(const Id& id, std::uint32_t now, Entry& entry)
    {
        std::lock_guard<std::mutex> lock(mMutex);
        const auto found = mIndex.find(id);
        if (found == mIndex.end())
        {
            return false;
        }
        Entry& line = mLines[found->second];
        if (line.mUsed != now)
        {
            mOldest.erase({ line.mUsed, found->second });
            line.mUsed = now;
            mOldest.emplace(now, found->second);
            changed(found->second, TIMES);
        }
        entry = line;
        return true;
    }

    // The contents of a line from find(). False when they are damaged (the entry goes) or were replaced since.
    // `to` holds entry.pictureBytes() or entry.mLength bytes. The pictures have a file handle of their own: Windows lets one
    // read or write at a time through a handle, and the main thread must not wait for the cache thread's.
    bool readPicture(const Entry& entry, std::uint8_t* to)
    {
        return read(mPictures, entry, 0, static_cast<std::uint32_t>(entry.pictureBytes()), entry.mPictureSum, to);
    }

    bool readData(const Entry& entry, std::uint8_t* to)
    {
        return read(mFile, entry, entry.pictureBytes(), entry.mLength, entry.mDataSum, to);
    }

    // Stores an entry in place of the one it had. When it fails, the old one stays, unless it had to go to make room.
    bool put(const Id& id, const Picture& picture, const std::uint8_t* data, std::uint32_t length, std::uint32_t whole,
             std::uint32_t now)
    {
        std::lock_guard<std::mutex> writing(mWriting);
        Entry line;
        line.mId = id;
        line.mLength = length;
        line.mWhole = whole;
        line.mWidth = picture.mWidth;
        line.mHeight = picture.mHeight;
        line.mComponents = picture.mComponents;
        line.mLevel = picture.mLevel;
        line.mKind = STORED;
        line.mUsed = now;
        if (!isOpen() || mReadOnly || !line.bytes() || !makeRoom(line))
        {
            return false;
        }

        // Whole steps in one go: a part of a 4 KB page would have to be read before it can be written.
        const std::uint32_t picture_bytes = static_cast<std::uint32_t>(line.pictureBytes());
        const std::uint32_t steps = static_cast<std::uint32_t>(line.steps());
        mBuffer.assign(std::size_t(steps) * STEP, 0);
        if (picture_bytes)
        {
            std::memcpy(mBuffer.data(), picture.mPixels, picture_bytes);
        }
        if (length)
        {
            std::memcpy(mBuffer.data() + picture_bytes, data, length);
        }
        line.mPictureSum = contentsSum(id, mBuffer.data(), picture_bytes);
        line.mDataSum = contentsSum(id, mBuffer.data() + picture_bytes, length);
        const bool written = writePages(GONE) && mFile.write(std::uint64_t(line.mStart) * STEP, mBuffer.data(), steps * STEP);
        if (mBuffer.capacity() > KEEP_BUFFER)
        {
            std::vector<std::uint8_t>().swap(mBuffer);
        }

        std::uint32_t number;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            if (!written)
            {
                mSpace.give(line.mStart, steps);
                return false;
            }
            if (const auto had = mIndex.find(id); had != mIndex.end())
            {
                number = had->second;
                giveUp(number);
            }
            else
            {
                number = mFreeLines.back();
                mFreeLines.pop_back();
                mIndex.emplace(id, number);
            }
            mLines[number] = line;
            mOldest.emplace(now, number);
            mUsedSteps += steps;
            changed(number, TIMES);
        }
        writePage(number / LINES_PER_PAGE);
        return true;
    }

    // Quick on any thread: the line on disk goes with the next put() or flush().
    bool remove(const Id& id)
    {
        std::lock_guard<std::mutex> lock(mMutex);
        const auto found = mIndex.find(id);
        if (found == mIndex.end())
        {
            return false;
        }
        drop(found->second);
        return true;
    }

    // Writes what changed in the index: the last uses, and entries that went.
    void flush()
    {
        std::lock_guard<std::mutex> writing(mWriting);
        if (isOpen() && !mReadOnly)
        {
            writePages(TIMES);
        }
    }

    std::uint32_t entries() const
    {
        std::lock_guard<std::mutex> lock(mMutex);
        return static_cast<std::uint32_t>(mIndex.size());
    }

    std::uint64_t bytesUsed() const
    {
        std::lock_guard<std::mutex> lock(mMutex);
        return mUsedSteps * STEP;
    }

    std::uint64_t bytesLimit() const
    {
        std::lock_guard<std::mutex> lock(mMutex);
        return isOpen() ? std::uint64_t(mLimit - mFirst) * STEP : 0;
    }

private:
    struct Head
    {
        char mWhat[8] = { 'V', 'K', 'S', 'T', 'O', 'R', 'E', '1' };
        std::uint32_t mLines = 0;
        std::uint32_t mUnused = 0;
        char mMadeWith[64] = {};
        std::uint32_t mSum = 0;
    };

    struct IdHash
    {
        std::size_t operator()(const Id& id) const
        {
            std::uint64_t half[2];
            std::memcpy(half, id.data(), sizeof(half));
            return static_cast<std::size_t>(half[0] ^ half[1]);
        }
    };

    // What a page of the index waits for
    enum : std::uint8_t
    {
        CLEAN = 0,
        TIMES = 1,  // the next flush
        GONE = 2    // before the next contents are written: they may take the place of an entry that went
    };

    static constexpr std::size_t KEEP_BUFFER = 4 * 1024 * 1024;

    std::uint32_t contentsSum(const Id& id, const std::uint8_t* data, std::uint32_t bytes) const
    {
        return mChecksum(mChecksum(0, id.data(), id.size()), data, bytes);
    }

    std::uint32_t lineSum(const Entry& line) const { return mChecksum(0, &line, offsetof(Entry, mLineSum)); }

    bool read(const FILE_TYPE& file, const Entry& entry, std::uint64_t offset, std::uint32_t bytes, std::uint32_t sum,
              std::uint8_t* to)
    {
        if (!bytes)
        {
            return false;
        }
        if (file.read(std::uint64_t(entry.mStart) * STEP + offset, to, bytes) && contentsSum(entry.mId, to, bytes) == sum)
        {
            return true;
        }
        std::lock_guard<std::mutex> lock(mMutex);
        const auto found = mIndex.find(entry.mId);
        if (found != mIndex.end())
        {
            const Entry& line = mLines[found->second];
            if (line.mStart == entry.mStart && line.mDataSum == entry.mDataSum && line.mPictureSum == entry.mPictureSum)
            {
                drop(found->second);
            }
        }
        return false;
    }

    // Below: with mWriting and mMutex held.

    void forget()
    {
        mLines.assign(mHead.mLines, Entry());
        mPages.assign(mHead.mLines / LINES_PER_PAGE, CLEAN);
        mIndex.clear();
        mOldest.clear();
        mSpace.clear();
        mFreeLines.clear();
        mUsedSteps = 0;
        mEnd = 0;
    }

    void freeLines()
    {
        for (std::uint32_t number = mHead.mLines; number-- > 0;)
        {
            if (mLines[number].mKind == FREE)
            {
                mFreeLines.push_back(number);
            }
        }
    }

    // An empty file. The new room reads as zeros, and a line of zeros is free.
    bool start()
    {
        forget();
        freeLines();
        mEnd = std::min(mFirst + GROWTH, mLimit);
        if (!mFile.resize(0) || !mFile.resize(std::uint64_t(mEnd) * STEP) || !mFile.write(0, &mHead, sizeof(mHead)))
        {
            mEnd = mFirst;
            mLimit = mFirst; // the disk has no room, or takes no writes: nothing is stored
            return false;
        }
        mSpace.give(mFirst, mEnd - mFirst);
        return true;
    }

    bool load(std::uint32_t now)
    {
        forget();
        const std::uint64_t size = mFile.size() / STEP;
        Head head;
        if (size <= mFirst || !mFile.read(0, &head, sizeof(head)) || std::memcmp(&head, &mHead, sizeof(head)) != 0
            || !mFile.read(STEP, mLines.data(), mHead.mLines * static_cast<std::uint32_t>(sizeof(Entry))))
        {
            return false;
        }
        mEnd = static_cast<std::uint32_t>(std::min<std::uint64_t>(size, mLimit));
        if (!mReadOnly && size > mEnd)
        {
            mFile.resize(std::uint64_t(mEnd) * STEP);
        }

        // The lines that can be right, by their place
        std::vector<std::uint32_t> numbers;
        for (std::uint32_t number = 0; number < mHead.mLines; ++number)
        {
            Entry& line = mLines[number];
            if (line.mKind == STORED && line.mLineSum == lineSum(line) && line.mStart >= mFirst && line.mStart < mEnd
                && line.steps() > 0 && line.steps() <= mEnd - line.mStart)
            {
                line.mUsed = std::min(line.mUsed, now);
                numbers.push_back(number);
            }
            else if (line.mKind != FREE)
            {
                line = Entry();
                changed(number, GONE);
            }
        }
        std::sort(numbers.begin(), numbers.end(),
                  [this](std::uint32_t a, std::uint32_t b) { return mLines[a].mStart < mLines[b].mStart; });

        // Two lines that share a step cannot both be right, and nothing here says which one is: both go.
        std::vector<bool> shared(numbers.size(), false);
        std::uint64_t reach = 0;
        std::size_t furthest = 0;
        for (std::size_t i = 0; i < numbers.size(); ++i)
        {
            const Entry& line = mLines[numbers[i]];
            if (line.mStart < reach)
            {
                shared[i] = shared[furthest] = true;
            }
            if (line.mStart + line.steps() > reach)
            {
                reach = line.mStart + line.steps();
                furthest = i;
            }
        }

        std::uint32_t free_from = mFirst;
        for (std::size_t i = 0; i < numbers.size(); ++i)
        {
            const std::uint32_t number = numbers[i];
            Entry& line = mLines[number];
            if (shared[i] || !mIndex.emplace(line.mId, number).second)
            {
                line = Entry();
                changed(number, GONE);
                continue;
            }
            mOldest.emplace(line.mUsed, number);
            mUsedSteps += line.steps();
            if (line.mStart > free_from)
            {
                mSpace.give(free_from, line.mStart - free_from);
            }
            free_from = line.mStart + static_cast<std::uint32_t>(line.steps());
        }
        if (mEnd > free_from)
        {
            mSpace.give(free_from, mEnd - free_from);
        }
        freeLines();
        return true;
    }

    // Below: with mMutex held.

    void changed(std::uint32_t number, std::uint8_t how)
    {
        std::uint8_t& page = mPages[number / LINES_PER_PAGE];
        page = std::max(page, how);
    }

    // The entry's place is free again; its line stays.
    void giveUp(std::uint32_t number)
    {
        const Entry& line = mLines[number];
        const std::uint32_t steps = static_cast<std::uint32_t>(line.steps());
        mSpace.give(line.mStart, steps);
        mUsedSteps -= steps;
        mOldest.erase({ line.mUsed, number });
    }

    void drop(std::uint32_t number)
    {
        giveUp(number);
        mIndex.erase(mLines[number].mId);
        mLines[number] = Entry();
        mFreeLines.push_back(number);
        changed(number, GONE);
    }

    // Below: with mWriting held.

    // A place for the entry, and a line if it has none.
    bool makeRoom(Entry& line)
    {
        std::unique_lock<std::mutex> lock(mMutex);
        while (line.steps() <= mLimit - mFirst && mFreeLines.empty() && !mIndex.count(line.mId))
        {
            drop(mOldest.begin()->second);
        }
        while (line.steps() > mLimit - mFirst || !mSpace.take(static_cast<std::uint32_t>(line.steps()), line.mStart))
        {
            if (line.steps() > mLimit - mFirst)
            {
                return false; // larger than the whole file: nothing goes for it
            }
            if (mEnd < mLimit)
            {
                const std::uint32_t end = std::min(mEnd + GROWTH, mLimit);
                lock.unlock();
                const bool grown = mFile.resize(std::uint64_t(end) * STEP);
                lock.lock();
                if (grown)
                {
                    mSpace.give(mEnd, end - mEnd);
                    mEnd = end;
                }
                else
                {
                    mLimit = mEnd; // the disk is full: until the next start the file stays as large as it is
                }
            }
            else
            {
                drop(mOldest.begin()->second); // there is one: an empty file has room for everything it can hold
            }
        }
        return true;
    }

    // What is in main memory is right at any moment: an entry gets its line there only after its contents are written.
    bool writePage(std::uint32_t page)
    {
        std::array<Entry, LINES_PER_PAGE> lines;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            std::copy_n(mLines.begin() + std::size_t(page) * LINES_PER_PAGE, LINES_PER_PAGE, lines.begin());
            mPages[page] = CLEAN;
        }
        for (Entry& line : lines)
        {
            line.mLineSum = line.mKind == FREE ? 0 : lineSum(line);
        }
        if (mFile.write(std::uint64_t(1 + page) * STEP, lines.data(), STEP))
        {
            return true;
        }
        std::lock_guard<std::mutex> lock(mMutex);
        changed(page * LINES_PER_PAGE, GONE);
        return false;
    }

    // The pages that wait for this, or for more
    bool writePages(std::uint8_t least)
    {
        std::vector<std::uint32_t> pages;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            for (std::uint32_t page = 0; page < mPages.size(); ++page)
            {
                if (mPages[page] >= least)
                {
                    pages.push_back(page);
                }
            }
        }
        bool written = true;
        for (const std::uint32_t page : pages)
        {
            written = writePage(page) && written;
        }
        return written;
    }

    const Checksum mChecksum;

    std::mutex mWriting;            // taken before mMutex
    FILE_TYPE mFile;
    FILE_TYPE mPictures;          // the same file, for readPicture
    std::vector<std::uint8_t> mBuffer;
    Head mHead;
    bool mReadOnly = true;
    std::uint32_t mFirst = 0;       // the step after the index
    std::uint32_t mEnd = 0;         // the step after the end of the file

    mutable std::mutex mMutex;
    std::uint32_t mLimit = 0;       // the step after the end of the largest file allowed
    std::vector<Entry> mLines;
    std::vector<std::uint8_t> mPages;
    std::unordered_map<Id, std::uint32_t, IdHash> mIndex;       // the line's number
    std::set<std::pair<std::uint32_t, std::uint32_t>> mOldest;  // last use, line
    std::vector<std::uint32_t> mFreeLines;
    LLStoreSpace mSpace;
    std::uint64_t mUsedSteps = 0;
};

class LLTextureStore : public LLTextureStoreOn<LLStoreFile>
{
public:
    using LLTextureStoreOn::LLTextureStoreOn;
};

#endif // LL_LLTEXTURESTORE_H
