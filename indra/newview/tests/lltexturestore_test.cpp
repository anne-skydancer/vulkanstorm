// SPDX-License-Identifier: GPL-3.0-or-later
//
// Standalone check of lltexturestore.h (no viewer libraries):
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/lltexturestore_test.cpp
// Run as `lltexturestore_test <empty folder>`. It writes its files there and removes them.
//
// What must hold, whatever happens: an entry gives back exactly what was stored under its UUID, or it is not there.

#include "lltexturestore.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <thread>

namespace
{
    namespace fs = std::filesystem;
    using Store = LLTextureStore;
    using Bytes = std::vector<std::uint8_t>;

    int failures = 0;

    void check(bool cond, const char* what)
    {
        if (!cond)
        {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    // The CRC-32 of zlib, which the viewer uses
    std::uint32_t crc(std::uint32_t so_far, const void* data, std::size_t bytes)
    {
        static const std::array<std::uint32_t, 256> table = []
        {
            std::array<std::uint32_t, 256> t{};
            for (std::uint32_t i = 0; i < 256; ++i)
            {
                std::uint32_t c = i;
                for (int bit = 0; bit < 8; ++bit)
                {
                    c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                }
                t[i] = c;
            }
            return t;
        }();
        std::uint32_t c = ~so_far;
        const std::uint8_t* p = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < bytes; ++i)
        {
            c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
        }
        return ~c;
    }

    constexpr std::uint64_t MB = 1024 * 1024;
    constexpr std::uint32_t LINES = 1024;
    constexpr std::uint32_t INDEX_STEPS = 1 + LINES / Store::LINES_PER_PAGE; // head and index
    const std::string MADE_WITH = "test decoder 1";

    Store::Id makeId(std::uint32_t number)
    {
        std::mt19937 random(number * 2654435761u + 7);
        Store::Id id;
        for (std::uint8_t& byte : id)
        {
            byte = static_cast<std::uint8_t>(random());
        }
        std::memcpy(id.data(), &number, sizeof(number));
        return id;
    }

    // The contents that belong to an entry: its number and a version decide every byte.
    Bytes makeBytes(std::uint32_t number, std::uint32_t version, std::size_t size)
    {
        std::mt19937 random(number * 31 + version * 1009 + 1);
        Bytes bytes(size);
        for (std::size_t i = 0; i < size; i += 4)
        {
            const std::uint32_t word = random();
            std::memcpy(bytes.data() + i, &word, std::min<std::size_t>(4, size - i));
        }
        return bytes;
    }

    bool put(Store& store, std::uint32_t number, std::uint32_t version, std::uint32_t length, std::uint32_t now,
             std::uint16_t side = 16)
    {
        const Bytes pixels = makeBytes(number, version + 1000, std::size_t(side) * side * 3);
        const Bytes data = makeBytes(number, version, length);
        Store::Picture picture;
        picture.mWidth = picture.mHeight = side;
        picture.mComponents = 3;
        picture.mLevel = 5;
        picture.mPixels = pixels.data();
        return store.put(makeId(number), picture, data.data(), length, length + 1, now);
    }

    enum Result { ABSENT, RIGHT, WRONG };

    Result get(Store& store, std::uint32_t number, std::uint32_t version, std::uint32_t length, std::uint32_t now)
    {
        Store::Entry entry;
        if (!store.find(makeId(number), now, entry))
        {
            return ABSENT;
        }
        Bytes data(entry.mLength);
        if (!store.readData(entry, data.data()))
        {
            return ABSENT;
        }
        Bytes pixels(entry.pictureBytes());
        if (!pixels.empty() && !store.readPicture(entry, pixels.data()))
        {
            return ABSENT;
        }
        return data == makeBytes(number, version, length) && pixels == makeBytes(number, version + 1000, pixels.size())
                       && entry.mWhole == length + 1
                   ? RIGHT
                   : WRONG;
    }

    bool open(Store& store, const fs::path& name, std::uint64_t limit = 256 * MB, std::uint32_t now = 1000000,
              bool read_only = false, const std::string& made_with = MADE_WITH)
    {
        return store.open(name, limit, LINES, made_with, now, read_only);
    }

    void damage(const fs::path& name, std::uint64_t position, std::uint8_t with = 0x5A)
    {
        std::fstream file(name, std::ios::in | std::ios::out | std::ios::binary);
        file.seekg(static_cast<std::streamoff>(position));
        const char byte = static_cast<char>(file.get() ^ with);
        file.seekp(static_cast<std::streamoff>(position));
        file.put(byte);
    }

    std::uint64_t place(Store& store, std::uint32_t number)
    {
        Store::Entry entry;
        return store.find(makeId(number), 1, entry) ? std::uint64_t(entry.mStart) * Store::STEP : 0;
    }

    // The line of an entry in the file
    std::uint64_t linePosition(const fs::path& name, std::uint32_t number)
    {
        std::ifstream file(name, std::ios::binary);
        std::vector<Store::Entry> lines(LINES);
        file.seekg(Store::STEP);
        file.read(reinterpret_cast<char*>(lines.data()), static_cast<std::streamsize>(LINES * sizeof(Store::Entry)));
        for (std::uint32_t i = 0; i < LINES; ++i)
        {
            if (lines[i].mKind != Store::FREE && lines[i].mId == makeId(number))
            {
                return Store::STEP + i * sizeof(Store::Entry);
            }
        }
        return 0;
    }

    void testBasics(const fs::path& name)
    {
        Store store(crc);
        check(!store.isOpen() && !put(store, 1, 0, 100, 1) && store.bytesLimit() == 0, "a closed store takes nothing");
        check(open(store, name), "a new file");
        check(fs::file_size(name) == std::uint64_t(INDEX_STEPS + Store::GROWTH) * Store::STEP, "it starts at 64 MB and the index");
        check(get(store, 1, 0, 100, 1) == ABSENT, "nothing is there at first");
        for (const std::uint32_t length : { 1u, 600u, 3327u, 3328u, 3329u, 4096u, 100000u, 3000000u })
        {
            check(put(store, length, 0, length, 5) && get(store, length, 0, length, 5) == RIGHT, "stored and read back");
        }
        check(store.entries() == 8, "eight entries");

        // Only a picture (a sculpt map), only data
        const Bytes map = makeBytes(77, 0, 64 * 64 * 3);
        check(store.put(makeId(77), { 64, 64, 3, 0, map.data() }, nullptr, 0, 0, 5), "a picture without data");
        Store::Entry entry;
        Bytes back(map.size());
        check(store.find(makeId(77), 5, entry) && entry.pictureBytes() == map.size() && store.readPicture(entry, back.data())
                  && back == map && !store.readData(entry, back.data()) && store.find(makeId(77), 5, entry),
              "its pixels come back, and asking for data does not remove it");
        check(store.put(makeId(78), {}, map.data(), 500, 501, 5) && store.find(makeId(78), 5, entry) && entry.pictureBytes() == 0
                  && store.readData(entry, back.data()) && std::equal(map.begin(), map.begin() + 500, back.begin()),
              "data without a picture");
        check(!store.put(makeId(79), {}, nullptr, 0, 0, 5), "nothing at all is not stored");

        // A growing texture takes the place of its shorter version
        const std::uint64_t used = store.bytesUsed();
        check(put(store, 500, 0, 600, 6) && put(store, 500, 1, 90000, 6) && get(store, 500, 1, 90000, 6) == RIGHT, "a texture grows");
        check(store.entries() == 11 && store.bytesUsed() == used + (90000 + 768 + 4095) / 4096 * 4096, "with one entry and one place");
        check(put(store, 500, 2, 90000, 6) && get(store, 500, 2, 90000, 6) == RIGHT && store.entries() == 11, "same length, new contents");

        check(store.remove(makeId(500)) && !store.remove(makeId(500)) && get(store, 500, 2, 90000, 6) == ABSENT, "removed");
        check(store.bytesUsed() == used, "and its place is free");
        check(store.clear() && store.entries() == 0 && store.bytesUsed() == 0 && get(store, 600, 0, 600, 1) == ABSENT, "cleared");
        check(put(store, 1, 0, 600, 1) && get(store, 1, 0, 600, 1) == RIGHT, "and usable again");
    }

    void testReopen(const fs::path& name)
    {
        {
            Store store(crc);
            open(store, name);
            for (std::uint32_t n = 0; n < 50; ++n)
            {
                put(store, n, n, 500 + n * 777, 1000 + n);
            }
            store.remove(makeId(7));
            store.flush();
        }
        {
            Store store(crc);
            check(open(store, name) && store.entries() == 49, "all entries are there after a restart");
            bool right = true;
            for (std::uint32_t n = 0; n < 50; ++n)
            {
                right = right && get(store, n, n, 500 + n * 777, 2000) == (n == 7 ? ABSENT : RIGHT);
            }
            check(right, "with the same contents");
            const std::uint64_t used = store.bytesUsed();
            check(put(store, 60, 0, 20000, 2000) && store.bytesUsed() > used, "and new ones find room beside them");
            for (std::uint32_t n = 0; n < 50; ++n)
            {
                right = right && get(store, n, n, 500 + n * 777, 2000) == (n == 7 ? ABSENT : RIGHT);
            }
            check(right, "without touching the old ones");
        }
        {
            Store store(crc);
            check(open(store, name, 256 * MB, 3000, false, "test decoder 2") && store.entries() == 0, "another decoder starts anew");
            put(store, 1, 0, 600, 1);
        }
        {
            Store store(crc);
            check(store.open(name, 256 * MB, LINES * 2, "test decoder 2", 3000, false) && store.entries() == 0,
                  "another size of index starts anew");
        }
        for (const std::uint64_t size : { std::uint64_t(0), std::uint64_t(3), std::uint64_t(Store::STEP), std::uint64_t(INDEX_STEPS) * Store::STEP })
        {
            fs::resize_file(name, size);
            Store store(crc);
            check(open(store, name) && store.entries() == 0 && put(store, 1, 0, 600, 1) && get(store, 1, 0, 600, 1) == RIGHT,
                  "a file cut short starts anew");
        }
        {
            Store store(crc);
            check(!store.open(name.parent_path() / "no such folder" / "x.store", 256 * MB, LINES, MADE_WITH, 1, false) && !store.isOpen(),
                  "no folder, no store");
            check(!store.open(name, 16 * Store::STEP, LINES, MADE_WITH, 1, false) && !store.isOpen(), "a limit below the index");
        }
    }

    void testDamage(const fs::path& name)
    {
        std::uint64_t at = 0;
        {
            Store store(crc);
            open(store, name);
            for (std::uint32_t n = 0; n < 6; ++n)
            {
                put(store, n, 0, 9000, 10);
            }
            at = place(store, 1);
            damage(name, at + 768 + 4000);          // the data of 1
            damage(name, place(store, 2) + 5);      // the picture of 2
            check(get(store, 1, 0, 9000, 11) == ABSENT && !store.remove(makeId(1)), "damaged data: not there, and gone");
            Store::Entry entry;
            Bytes back(9000);
            check(store.find(makeId(2), 11, entry) && store.readData(entry, back.data()), "a damaged picture leaves the data readable");
            check(!store.readPicture(entry, back.data()) && !store.find(makeId(2), 11, entry), "but not the picture");
            check(put(store, 1, 3, 9000, 12) && get(store, 1, 3, 9000, 12) == RIGHT, "stored again, it is right again");
            check(get(store, 0, 0, 9000, 12) == RIGHT && get(store, 3, 0, 9000, 12) == RIGHT, "the neighbours are untouched");
            store.flush();
        }
        // Another entry's contents under a line that is itself right
        {
            std::fstream file(name, std::ios::in | std::ios::out | std::ios::binary);
            std::uint64_t from, to;
            {
                Store store(crc);
                open(store, name);
                from = place(store, 3);
                to = place(store, 4);
            }
            Bytes bytes(3 * Store::STEP);
            file.seekg(static_cast<std::streamoff>(from));
            file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            file.seekp(static_cast<std::streamoff>(to));
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        damage(name, linePosition(name, 5) + 20);   // the length in the line of 5
        {
            Store store(crc);
            check(open(store, name) && store.entries() == 4, "a damaged line is dropped at the start");
            check(get(store, 5, 0, 9000, 13) == ABSENT, "it is not there");
            check(get(store, 4, 0, 9000, 13) == ABSENT, "another entry's contents never pass");
            check(get(store, 3, 0, 9000, 13) == RIGHT, "while that entry is right");
        }
        damage(name, 20);                           // the head
        {
            Store store(crc);
            check(open(store, name) && store.entries() == 0, "a damaged head starts anew");
        }
    }

    void testOverlap(const fs::path& name)
    {
        {
            Store store(crc);
            open(store, name);
            for (std::uint32_t n = 0; n < 5; ++n)
            {
                put(store, n, 0, 9000, 10);
            }
        }
        // Line 1 gets the place of 2, with a right checksum of its own (as after a power cut that kept an old line)
        const std::uint64_t one = linePosition(name, 1);
        const std::uint64_t two = linePosition(name, 2);
        {
            std::fstream file(name, std::ios::in | std::ios::out | std::ios::binary);
            Store::Entry a, b;
            file.seekg(static_cast<std::streamoff>(one));
            file.read(reinterpret_cast<char*>(&a), sizeof(a));
            file.seekg(static_cast<std::streamoff>(two));
            file.read(reinterpret_cast<char*>(&b), sizeof(b));
            a.mStart = b.mStart + 1;
            a.mLineSum = crc(0, &a, offsetof(Store::Entry, mLineSum));
            file.seekp(static_cast<std::streamoff>(one));
            file.write(reinterpret_cast<const char*>(&a), sizeof(a));
        }
        {
            Store store(crc);
            // 1 now covers the last two steps of 2 and the first of 3
            check(open(store, name) && store.entries() == 2, "lines that share a place all go");
            check(get(store, 0, 0, 9000, 11) == RIGHT && get(store, 4, 0, 9000, 11) == RIGHT, "the others stay");
            for (std::uint32_t n = 10; n < 40; ++n)
            {
                put(store, n, 0, 9000, 12);
            }
            bool right = get(store, 0, 0, 9000, 13) == RIGHT && get(store, 4, 0, 9000, 13) == RIGHT;
            for (std::uint32_t n = 10; n < 40; ++n)
            {
                right = right && get(store, n, 0, 9000, 13) == RIGHT;
            }
            check(right, "and their room is used without harm");
        }
        {
            Store store(crc);
            check(open(store, name) && store.entries() == 32, "the dropped lines do not come back");
        }
    }

    // The index line of an entry with an unknown kind, as a later version may write
    void testOtherKind(const fs::path& name)
    {
        {
            Store store(crc);
            open(store, name);
            put(store, 1, 0, 9000, 10);
            put(store, 2, 0, 9000, 10);
        }
        {
            const std::uint64_t at = linePosition(name, 1);
            std::fstream file(name, std::ios::in | std::ios::out | std::ios::binary);
            Store::Entry line;
            file.seekg(static_cast<std::streamoff>(at));
            file.read(reinterpret_cast<char*>(&line), sizeof(line));
            line.mKind = 9;
            line.mLineSum = crc(0, &line, offsetof(Store::Entry, mLineSum));
            file.seekp(static_cast<std::streamoff>(at));
            file.write(reinterpret_cast<const char*>(&line), sizeof(line));
        }
        Store store(crc);
        check(open(store, name) && store.entries() == 1 && get(store, 2, 0, 9000, 11) == RIGHT, "a line of an unknown kind is dropped");
    }

    void testOldestFirst(const fs::path& name)
    {
        Store store(crc);
        const std::uint64_t limit = std::uint64_t(INDEX_STEPS) * Store::STEP + 4 * MB;
        open(store, name, limit);
        check(store.bytesLimit() == 4 * MB && fs::file_size(name) == limit, "a small limit is the whole file");
        for (std::uint32_t n = 0; n < 64; ++n)      // 16 steps each: 4 MB
        {
            put(store, n, 0, 16 * 4096 - 768, 100 + n);
        }
        check(store.entries() == 64 && store.bytesUsed() == 4 * MB, "it fills up to the last step");
        get(store, 0, 0, 16 * 4096 - 768, 500);     // 0 was used again
        check(put(store, 100, 0, 16 * 4096 - 768, 501), "one more");
        check(get(store, 1, 0, 1, 502) == ABSENT && get(store, 0, 0, 16 * 4096 - 768, 502) == RIGHT && store.entries() == 64,
              "the one unused for the longest time went for it");
        check(put(store, 101, 0, 40 * 4096, 503), "a larger one");
        check(get(store, 2, 0, 1, 504) == ABSENT && get(store, 5, 0, 16 * 4096 - 768, 504) == RIGHT, "takes as many as it needs");
        check(fs::file_size(name) == limit, "the file never passes its limit");
        const std::uint32_t before = store.entries();
        check(!put(store, 102, 0, 5 * MB, 505) && store.entries() == before, "one larger than the file: refused, and nothing goes for it");

        // The index is full
        Store many(crc);
        const fs::path other = name.parent_path() / "many.store";
        open(many, other);
        for (std::uint32_t n = 0; n < LINES + 10; ++n)
        {
            put(many, n, 0, 100, 100 + n);
        }
        check(many.entries() == LINES && get(many, 9, 0, 100, 5000) == ABSENT && get(many, 10, 0, 100, 5000) == RIGHT
                  && get(many, LINES + 9, 0, 100, 5000) == RIGHT,
              "a full index: the oldest goes too");
        check(put(many, 10, 1, 200, 5001) && many.entries() == LINES, "a new version needs no new line");
    }

    void testGrowthAndLimit(const fs::path& name)
    {
        std::vector<std::uint32_t> there;
        {
            Store store(crc);
            open(store, name, 200 * MB);
            for (std::uint32_t n = 0; n < 50; ++n)
            {
                put(store, n, 0, 3 * MB, 100 + n);
            }
            check(store.entries() == 50 && fs::file_size(name) > 128 * MB && fs::file_size(name) <= 200 * MB, "the file grows with its contents");
        }
        {
            Store store(crc);
            check(open(store, name, 100 * MB) && fs::file_size(name) == 100 * MB, "a lower limit cuts the file");
            bool right = true;
            std::uint32_t found = 0;
            for (std::uint32_t n = 0; n < 50; ++n)
            {
                const Result result = get(store, n, 0, 3 * MB, 1000);
                right = right && result != WRONG;
                found += result == RIGHT;
            }
            check(right && found == store.entries() && found > 25, "what lies inside stays, the rest is gone");
        }
        {
            Store store(crc);
            check(open(store, name, 200 * MB) && store.entries() > 25, "and a higher one lets it grow again");
            for (std::uint32_t n = 100; n < 125; ++n)
            {
                put(store, n, 0, 3 * MB, 2000);
            }
            check(fs::file_size(name) > 128 * MB && get(store, 124, 0, 3 * MB, 2001) == RIGHT, "to its new limit");
        }
    }

    void testSecondViewer(const fs::path& name)
    {
        Store none(crc);
        check(!open(none, name, 256 * MB, 1000000, true) && !fs::exists(name), "read only: a missing file is not made");

        Store first(crc);
        const std::uint64_t limit = std::uint64_t(INDEX_STEPS) * Store::STEP + 1 * MB;
        open(first, name, limit);
        for (std::uint32_t n = 0; n < 16; ++n)
        {
            put(first, n, 0, 16 * 4096 - 768, 100 + n);
        }
        Store second(crc);
        check(open(second, name, limit, 1000000, true) && second.entries() == 16, "the second viewer reads the index");
        check(get(second, 3, 0, 16 * 4096 - 768, 200) == RIGHT, "and the contents");
        check(!put(second, 50, 0, 100, 200) && !second.clear(), "and writes nothing");
        for (std::uint32_t n = 20; n < 28; ++n)     // the first viewer uses 8 places again
        {
            put(first, n, 0, 16 * 4096 - 768, 300 + n);
        }
        bool right = true;
        for (std::uint32_t n = 0; n < 16; ++n)
        {
            right = right && get(second, n, 0, 16 * 4096 - 768, 400) != WRONG;
        }
        check(right && second.entries() == 8, "it notices the places that were used again");
        second.remove(makeId(15));
        second.flush();
        check(get(first, 15, 0, 16 * 4096 - 768, 500) == RIGHT, "and never changes the file");
        first.flush();
        Store third(crc);
        check(open(third, name, limit, 1000000, true) && get(third, 15, 0, 16 * 4096 - 768, 500) == RIGHT, "as the file itself shows");
        check(!open(third, name, limit, 1000000, true, "test decoder 2") && !third.isOpen(), "read only: another decoder's file is left alone");
    }

    // A file in memory that keeps a list of its writes and can fail.
    struct Write
    {
        bool mResize;
        std::uint64_t mPosition; // or the new size
        Bytes mBytes;
    };

    std::map<std::string, Bytes> gFiles;
    std::vector<Write> gWrites;
    const auto NEVER = [](const Write&) { return false; };
    std::function<bool(const Write&)> gFails = NEVER;

    void applyWrite(Bytes& file, const Write& write)
    {
        if (write.mResize)
        {
            file.resize(write.mPosition);
        }
        else
        {
            std::copy(write.mBytes.begin(), write.mBytes.end(), file.begin() + static_cast<std::ptrdiff_t>(write.mPosition));
        }
    }

    class MemoryFile
    {
    public:
        bool open(const fs::path& name, bool read_only)
        {
            mFile = read_only && !gFiles.count(name.string()) ? nullptr : &gFiles[name.string()];
            return isOpen();
        }
        void close() { mFile = nullptr; }
        bool isOpen() const { return mFile != nullptr; }
        std::uint64_t size() const { return mFile->size(); }

        bool read(std::uint64_t position, void* to, std::uint32_t bytes) const
        {
            if (position + bytes > mFile->size())
            {
                return false;
            }
            std::memcpy(to, mFile->data() + position, bytes);
            return true;
        }
        bool write(std::uint64_t position, const void* from, std::uint32_t bytes)
        {
            const std::uint8_t* first = static_cast<const std::uint8_t*>(from);
            return position + bytes <= mFile->size() && change({ false, position, Bytes(first, first + bytes) });
        }
        bool resize(std::uint64_t bytes) { return change({ true, bytes, {} }); }

    private:
        bool change(Write write)
        {
            if (gFails(write))
            {
                static bool some = false;
                some = !some;
                if (!write.mResize && some) // half of it arrived, or nothing
                {
                    write.mBytes.resize(write.mBytes.size() / 2);
                    applyWrite(*mFile, write);
                }
                return false;
            }
            applyWrite(*mFile, write);
            gWrites.push_back(std::move(write));
            return true;
        }
        Bytes* mFile = nullptr;
    };

    using MemoryStore = LLTextureStoreOn<MemoryFile>;
    using Versions = std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>>; // entry, version, length

    // Opens the file as a new start of the viewer would. Everything in it must be a version that was stored once.
    // `unreadable` counts the lines whose contents are not their own: they are absent for the user.
    bool onlyKnown(const std::string& name, std::uint64_t limit, const Versions& versions, std::uint32_t& unreadable)
    {
        MemoryStore store(crc);
        if (!store.open(name, limit, LINES, MADE_WITH, 100000, false))
        {
            return false;
        }
        for (const auto& [number, stored] : versions)
        {
            MemoryStore::Entry line;
            if (!store.find(makeId(number), 100000, line))
            {
                continue;
            }
            Bytes data(line.mLength);
            Bytes pixels(line.pictureBytes());
            if (!store.readData(line, data.data()) || !store.readPicture(line, pixels.data()))
            {
                ++unreadable;
                continue;
            }
            bool known = false;
            for (const auto& [version, length] : stored)
            {
                known = known || (length == data.size() && data == makeBytes(number, version, length)
                                  && pixels == makeBytes(number, version + 1000, pixels.size()));
            }
            if (!known)
            {
                return false;
            }
        }
        return true;
    }

    constexpr std::uint64_t SMALL_LIMIT = std::uint64_t(INDEX_STEPS) * Store::STEP + 1 * MB;

    void step(MemoryStore& store, std::mt19937& random, std::uint32_t round, Versions& versions)
    {
        const std::uint32_t number = random() % 40;
        const std::uint32_t what = random() % 10;
        if (what < 7)
        {
            const std::uint32_t length = 100 + random() % 120000;
            const Bytes pixels = makeBytes(number, round + 1000, 16 * 16 * 3);
            const Bytes data = makeBytes(number, round, length);
            versions[number][round] = length;
            store.put(makeId(number), { 16, 16, 3, 5, pixels.data() }, data.data(), length, length + 1, round);
        }
        else if (what < 9)
        {
            store.remove(makeId(number));
        }
        else
        {
            store.flush();
        }
    }

    // The viewer dies after any single write, or in the middle of one: no line may point to contents that are not its own.
    // Then the power goes: any part of the last writes is on the disk, in any order. What is there must still be right.
    void testCrash(const fs::path&)
    {
        gFiles.clear();
        Versions versions;
        MemoryStore store(crc);
        store.open("live", SMALL_LIMIT, LINES, MADE_WITH, 1, false);
        std::mt19937 random(4711);
        std::uint32_t points = 0;
        std::uint32_t unreadable = 0;
        std::uint32_t lost = 0;
        bool right = true;
        for (std::uint32_t round = 0; round < 700; ++round)
        {
            Bytes disk = gFiles["live"];
            const Bytes before = disk;
            gWrites.clear();
            step(store, random, round, versions);
            const std::vector<Write> writes = gWrites;
            for (const Write& write : writes)
            {
                if (write.mBytes.size() > Store::STEP)
                {
                    Write half = write;
                    half.mBytes.resize(half.mBytes.size() / 2);
                    gFiles["crash"] = disk;
                    applyWrite(gFiles["crash"], half);
                    right = onlyKnown("crash", SMALL_LIMIT, versions, unreadable) && right;
                    ++points;
                }
                applyWrite(disk, write);
                gFiles["crash"] = disk;
                right = onlyKnown("crash", SMALL_LIMIT, versions, unreadable) && right;
                ++points;
            }
            right = right && disk == gFiles["live"];

            Bytes cut = before;
            for (const Write& write : writes)
            {
                if (random() % 2)
                {
                    applyWrite(cut, write);
                }
            }
            gFiles["cut"] = cut;
            right = onlyKnown("cut", SMALL_LIMIT, versions, lost) && right;
        }
        check(points > 1000, "crash points were tried");
        check(right, "after a crash or a power cut at any point, what is there is right");
        check(unreadable == 0, "after a crash no line points to contents that are not its own");
        std::printf("         %u crash points; power cuts left %u unreadable entries\n", points, lost);
    }

    // The disk refuses some writes, or has no more room.
    void testDiskErrors(const fs::path&)
    {
        gFiles.clear();
        Versions versions;
        std::mt19937 random(815);
        std::uint32_t lost = 0;
        bool right = true;
        {
            MemoryStore store(crc);
            store.open("live", SMALL_LIMIT, LINES, MADE_WITH, 1, false);
            for (std::uint32_t round = 0; round < 1500; ++round)
            {
                gFails = [&](const Write&) { return random() % 5 == 0; };
                step(store, random, round, versions);
                gFails = NEVER;
                gFiles["copy"] = gFiles["live"];
                right = onlyKnown("copy", SMALL_LIMIT, versions, lost) && right;
            }
            check(store.entries() > 5, "a disk that refuses one write in five: the store goes on");
            for (std::uint32_t n = 0; n < 40; ++n)
            {
                store.remove(makeId(n));
            }
            const Bytes data = makeBytes(500, 0, 1 * MB);
            check(store.bytesUsed() == 0 && store.put(makeId(500), {}, data.data(), 1 * MB, 0, 5000) && store.bytesUsed() == 1 * MB,
                  "no room was lost: one entry can fill the whole file");
        }
        check(right, "and what is there is right");
        check(lost == 0, "and no line points to a place that another entry got");

        gFiles.clear();
        MemoryStore store(crc);
        store.open("full", 256 * MB, LINES, MADE_WITH, 1, false);
        gFails = [](const Write& write) { return write.mResize && write.mPosition > 100 * MB; }; // no second step of 64 MB
        std::uint32_t stored = 0;
        for (std::uint32_t n = 0; n < 50; ++n)
        {
            const Bytes data = makeBytes(n, 0, 3 * MB);
            stored += store.put(makeId(n), {}, data.data(), static_cast<std::uint32_t>(data.size()), 0, n);
        }
        gFails = NEVER;
        check(stored == 50 && gFiles["full"].size() == std::uint64_t(INDEX_STEPS + Store::GROWTH) * Store::STEP && store.entries() == 21,
              "a full disk: the file stays as it is, and the oldest go instead");
        gFiles.clear();
    }

    // Random use against a plain map: whatever the store says is there is what the map holds.
    void testRandom(const fs::path& name)
    {
        std::map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> stored; // version, length
        std::mt19937 random(99);
        const std::uint64_t limit = std::uint64_t(INDEX_STEPS) * Store::STEP + 8 * MB;
        auto store = std::make_unique<Store>(crc);
        open(*store, name, limit);
        bool right = true;
        std::uint32_t hits = 0;
        std::uint32_t now = 1;
        for (std::uint32_t i = 0; i < 20000; ++i)
        {
            now += random() % 3;
            const std::uint32_t number = random() % 600;
            const std::uint32_t what = random() % 100;
            if (what < 45)
            {
                const std::uint32_t length = 1 + (random() % 10 ? random() % 30000 : random() % 700000);
                right = put(*store, number, i, length, now) && right;
                stored[number] = { i, length };
            }
            else if (what < 95)
            {
                const auto known = stored.find(number);
                const Result result = known == stored.end() ? get(*store, number, 0, 1, now)
                                                            : get(*store, number, known->second.first, known->second.second, now);
                right = right && result != WRONG && !(known == stored.end() && result != ABSENT);
                hits += result == RIGHT;
            }
            else if (what < 99)
            {
                store->remove(makeId(number));
                stored.erase(number);
            }
            else
            {
                store->flush();
                if (random() % 10 == 0)
                {
                    const std::uint32_t had = store->entries();
                    const std::uint64_t used = store->bytesUsed();
                    store = std::make_unique<Store>(crc);
                    right = open(*store, name, limit, now) && store->entries() == had && store->bytesUsed() == used && right;
                }
            }
        }
        check(right, "20,000 random steps: always right or absent");
        check(hits > 2000, "and often there");
        check(store->bytesUsed() > 6 * MB, "with the file well filled");
    }

    // The cache thread stores, the main thread reads small pictures, others remove, and one flushes.
    void testThreads(const fs::path& name)
    {
        Store store(crc);
        open(store, name, std::uint64_t(INDEX_STEPS) * Store::STEP + 2 * MB);
        std::atomic<bool> stop{ false };
        std::atomic<int> wrong{ 0 };
        std::atomic<int> read{ 0 };
        std::vector<std::thread> threads;
        for (int t = 0; t < 2; ++t)
        {
            threads.emplace_back([&, t]
            {
                std::mt19937 random(static_cast<unsigned>(t));
                while (!stop)
                {
                    const std::uint32_t number = random() % 100;
                    Store::Entry entry;
                    if (store.find(makeId(number), 1, entry))
                    {
                        Bytes pixels(entry.pictureBytes());
                        if (store.readPicture(entry, pixels.data()))
                        {
                            wrong += pixels != makeBytes(number, entry.mWhole + 999, pixels.size()); // whole = version + 1
                            ++read;
                        }
                    }
                }
            });
        }
        threads.emplace_back([&]
        {
            std::mt19937 random(77);
            while (!stop)
            {
                store.remove(makeId(random() % 100));
                store.flush();
                std::this_thread::yield();
            }
        });
        std::mt19937 random(5);
        for (int i = 0; i < 6000; ++i)
        {
            // the length is the version, so a reader can tell which pixels belong to the line it found
            const std::uint32_t length = 1 + random() % 60000;
            put(store, random() % 100, length, length, static_cast<std::uint32_t>(i));
        }
        stop = true;
        for (std::thread& thread : threads)
        {
            thread.join();
        }
        check(wrong == 0, "threads: a picture that passes is the entry's own");
        check(read > 100, "threads: pictures were read");
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::printf("usage: lltexturestore_test <empty folder>\n");
        return 2;
    }
    const fs::path folder = argv[1];
    const std::pair<const char*, void (*)(const fs::path&)> tests[] = {
        { "basics", testBasics },         { "reopen", testReopen },         { "damage", testDamage },
        { "overlap", testOverlap },       { "kind", testOtherKind },        { "oldest", testOldestFirst },
        { "growth", testGrowthAndLimit }, { "second", testSecondViewer },   { "crash", testCrash },
        { "errors", testDiskErrors },     { "random", testRandom },         { "threads", testThreads },
    };
    for (const auto& [what, test] : tests)
    {
        const fs::path own = folder / what;
        fs::create_directories(own);
        const int before = failures;
        test(own / "test.store");
        std::printf("%-8s %s\n", what, failures == before ? "ok" : "FAILED");
        fs::remove_all(own);
    }
    if (failures == 0)
    {
        std::printf("lltexturestore_test: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
