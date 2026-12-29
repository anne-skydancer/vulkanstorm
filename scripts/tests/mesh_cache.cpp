// SPDX-License-Identifier: GPL-3.0-or-later
// Real stdio and production mesh cache methods, with an isolated disk path,
// controllable failures and a lock check at each file-system boundary.
#define _CRT_SECURE_NO_WARNINGS
#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#ifdef NDEBUG
#error Mesh cache checks require assertions enabled
#endif

using S32 = std::int32_t;
using U32 = std::uint32_t;
using S64 = std::int64_t;
using U8 = std::uint8_t;
using LLFILE = FILE;
struct LLUUID
{
    int value;
    LLUUID(int id = 0) : value(id) {}
    bool operator==(const LLUUID&) const = default;
};
template<> struct std::hash<LLUUID>
{
    size_t operator()(LLUUID id) const { return std::hash<int>{}(id.value); }
};
struct LLModel
{
    enum
    {
#include "model.inc"
    };
};
#include "definitions.inc"
class LLMeshHeader
{
#include "fields.inc"
};
struct LLMutex
{
    static inline thread_local bool held = false;
    std::mutex mutex;
    void lock() { assert(!held); mutex.lock(); held = true; }
    void unlock() { assert(held); held = false; mutex.unlock(); }
};
struct LLMutexLock : std::lock_guard<LLMutex>
{
    explicit LLMutexLock(LLMutex* m) : std::lock_guard<LLMutex>(*m) {}
};
class LLMeshRepoThread
{
public:
    LLMutex headers;
    LLMutex* mHeaderMutex = &headers;
#include "interface.inc"
};
struct LLMeshRepository
{
    static inline std::atomic<U32> sCacheWrites{}, sCacheBytesWritten{};
    static inline U32 sCacheReads{}, sCacheBytesRead{};
};
struct LLAssetType { enum EType { AT_MESH }; };
struct LLDiskCache
{
    static std::string metaDataToFilepath(LLUUID id, LLAssetType::EType)
    {
        return "mesh-" + std::to_string(id.value) + ".bin";
    }
};
#define LL_PROFILE_ZONE_COLOR(...)
#define LL_PROFILE_ZONE_SCOPED
#define LL_WARNS(...) if (false) std::cerr
#define LL_ENDL '\n'
#define llassert assert
template<class T> T llmin(T a, T b) { return std::min(a, b); }
template<class T> T llmax(T a, T b) { return std::max(a, b); }

// Inject a short transfer or a failed operation at the requested stage.
// For a failed close, close the real handle first as the CRT would.
enum class Fault { None, Open, Payload, Preamble, Seek, Flush, Close };
struct Trace
{
    Fault fault = Fault::None;
    int hits = 0, opens = 0, closes = 0, writes = 0, preambles = 0;
    bool last_preamble = false;
    bool fail(Fault f)
    {
        if (fault != f) return false;
        ++hits;
        return true;
    }
};
thread_local Trace io;
struct LLFile
{
    static FILE* fopen(const std::string& path, const char* mode)
    {
        assert(!LLMutex::held);
        if (io.fail(Fault::Open)) return nullptr;
        FILE* file = std::fopen(path.c_str(), mode);
        if (file) ++io.opens;
        return file;
    }
    static int close(FILE* file)
    {
        assert(!LLMutex::held);
        ++io.closes;
        int rc = std::fclose(file);
        return io.fail(Fault::Close) ? EOF : rc;
    }
    static int remove(const std::string& path, int = 0)
    {
        assert(!LLMutex::held);
        return std::remove(path.c_str());
    }
};
struct LLFileSystem
{
    enum { READ = 1 };
    LLUUID mFileID;
    LLAssetType::EType mFileType;
    S32 mPosition = 0, mBytesRead = 0;
    LLFileSystem(LLUUID id, LLAssetType::EType type, int mode = READ)
        : mFileID(id), mFileType(type) { assert(mode == READ); }
    bool read(U8*, S32);
    S32 getLastBytesRead() const;
    bool seek(S32, S32 = -1);
    S32 tell() const;
    S32 getSize() const
    {
        assert(!LLMutex::held);
        std::error_code ec;
        auto size = std::filesystem::file_size(LLDiskCache::metaDataToFilepath(mFileID, mFileType), ec);
        return ec ? 0 : static_cast<S32>(size);
    }
};
#include "reads.inc"

size_t checked_write(const void* data, size_t width, size_t count, FILE* file)
{
    assert(!LLMutex::held && width && count);
    ++io.writes;
    io.last_preamble = std::ftell(file) == 0;
    if (io.last_preamble)
    {
        ++io.preambles;
        assert(width * count == CACHE_PREAMBLE_SIZE);
    }
    if (io.fail(io.last_preamble ? Fault::Preamble : Fault::Payload))
        return std::fwrite(data, 1, width * count - 1, file) / width;
    return std::fwrite(data, width, count, file);
}
int checked_seek(FILE* file, long offset, int origin)
{
    assert(!LLMutex::held);
    return io.fail(Fault::Seek) ? -1 : std::fseek(file, offset, origin);
}
int checked_flush(FILE* file)
{
    assert(!LLMutex::held);
    return io.fail(Fault::Flush) ? EOF : std::fflush(file);
}
#define fwrite checked_write
#define fseek checked_seek
#define fflush checked_flush
#include "methods.inc"
#undef fflush
#undef fseek
#undef fwrite

// Fixture cases
namespace
{
constexpr int header_bytes = 96;
constexpr int block = 512;
constexpr int parts = LLModel::NUM_LODS + 3;
constexpr int offset(int part) { return header_bytes + part * block; }
constexpr U32 bit(int part) { return 1u << part; }
constexpr U32 all = bit(parts) - 1;
static_assert(CACHE_PREAMBLE_SIZE == 12 && CACHE_PREAMBLE_VERSION == 1 && parts == 8);

struct Asset
{
    const LLUUID id;
    std::array<U8, offset(parts)> data;
    explicit Asset(int key) : id(key)
    {
        for (size_t i = 0; i < data.size(); ++i)
            data[i] = static_cast<U8>(1 + (i * 13 + i / block) % 251);
    }

    LLMeshHeader layout() const
    {
        LLMeshHeader h;
        h.mVersion = 1;
        h.mHeaderSize = header_bytes;
        for (int i = 0; i < LLModel::NUM_LODS; ++i)
        {
            h.mLodOffset[i] = i * block;
            h.mLodSize[i] = block;
        }
        h.mSkinOffset = LLModel::NUM_LODS * block;
        h.mPhysicsConvexOffset = h.mSkinOffset + block;
        h.mPhysicsMeshOffset = h.mPhysicsConvexOffset + block;
        h.mSkinSize = h.mPhysicsConvexSize = h.mPhysicsMeshSize = block;
        return h;
    }

    std::string path() const { return LLDiskCache::metaDataToFilepath(id, LLAssetType::AT_MESH); }
    bool install(LLMeshRepoThread& repo, int bytes = header_bytes) const
    {
        auto h = layout();
        return repo.installMeshHeader(id, h, data.data(), bytes, false);
    }
    bool write(LLMeshRepoThread& repo, int part, int available = block) const
    {
        return repo.cacheMeshPart(id, part, offset(part), block, data.data() + offset(part), available);
    }
    U32 read(LLMeshRepoThread& repo, int part, bool expected = true) const
    {
        std::array<U8, block> bytes{};
        U32 revision = 0;
        bool got = repo.readMeshPart(id, part, offset(part), block, bytes.data(), revision);
        assert(got == expected);
        if (got) assert(std::equal(bytes.begin(), bytes.end(), data.begin() + offset(part)));
        return revision;
    }
    void reopen(U32 expected) const
    {
        // Check the raw preamble independently of the viewer's reader.
        FILE* file = std::fopen(path().c_str(), "rb");
        std::array<U32, 3> words{};
        assert(file && std::fread(words.data(), 1, CACHE_PREAMBLE_SIZE, file) == CACHE_PREAMBLE_SIZE);
        assert(std::fclose(file) == 0);
        assert(words[0] == 1 && words[1] == header_bytes && words[2] == expected);
        LLMeshRepoThread fresh;
        std::array<U8, 8192> bytes{};
        S32 length = 0, size = 0;
        U32 flags = ~expected;
        assert(fresh.readMeshHeader(id, bytes.data(), static_cast<S32>(bytes.size()), length, size, flags));
        assert(size == header_bytes && length >= size && flags == expected);
        assert(std::equal(bytes.begin(), bytes.begin() + size, data.begin()));
        auto h = layout();
        h.setFromFlags(flags);
        assert(fresh.installMeshHeader(id, h, bytes.data(), length, true));
        assert(fresh.mMeshHeader.at(id).getFlags() == expected);
        for (int p = 0; p < parts; ++p) read(fresh, p, (expected & bit(p)) != 0);
    }
};

void published()
{
    assert(io.preambles == 1 && io.last_preamble);
    assert(io.writes >= 2 && io.opens == 1 && io.closes == 1);
}

void round_trip()
{
    LLMeshRepoThread repo;
    Asset a(1);
    io = {};
    assert(a.install(repo));
    published();
    a.reopen(0); // reserved bytes alone do not prove that any block is readable
    for (int p = 0; p < parts; ++p)
    {
        io = {};
        assert(a.write(repo, p));
        published();
        assert(repo.mMeshHeader.at(a.id).getFlags() == bit(p + 1) - 1);
        a.read(repo, p);
        io = {};
        assert(a.write(repo, p));
        assert(io.opens == 0 && io.writes == 0);
    }
    a.reopen(all);
    io = {};
    assert(!a.install(repo));
    assert(io.opens == 0 && io.writes == 0);
    a.reopen(all);

    Asset b(2);
    assert(b.install(repo, offset(2))); // two entire blocks, ending exactly at the range boundary
    b.reopen(3);
    Asset c(3);
    assert(c.install(repo, offset(2) - 1)); // last block is short
    c.reopen(1);
    Asset d(8);
    io = {};
    assert(d.install(repo, offset(parts)));
    published();
    assert(io.writes == 2);
    d.reopen(all);
}

void delayed_failure()
{
    LLMeshRepoThread repo;
    Asset a(4);
    assert(a.install(repo));
    assert(a.write(repo, 0) && a.write(repo, 1));
    const auto prior = a.read(repo, 0);
    repo.invalidateMeshPart(a.id, 0, prior);
    a.read(repo, 0, false);
    a.reopen(bit(1));
    std::fill_n(a.data.begin() + offset(0), block, U8{77});
    assert(a.write(repo, 0));
    assert(a.read(repo, 0) != prior);
    io = {};
    repo.invalidateMeshPart(a.id, 0, prior); // a previous decode finished after repair
    assert(io.writes == 0);
    a.reopen(bit(0) | bit(1));

    // Both decoders had their bytes before either reported failure.
    const auto first = a.read(repo, 0);
    const auto second = a.read(repo, 1);
    repo.invalidateMeshPart(a.id, 0, first);
    assert(a.write(repo, 0));
    repo.invalidateMeshPart(a.id, 1, second);
    assert(repo.mMeshHeader.at(a.id).getFlags() == bit(0));
    std::fill_n(a.data.begin() + offset(1), block, U8{66});
    assert(a.write(repo, 1));
    a.reopen(bit(0) | bit(1));
}

void bounds()
{
    LLMeshRepoThread repo;
    Asset a(5);
    assert(a.install(repo));
    io = {};
    assert(!a.write(repo, 1, block - 1));
    assert(!repo.cacheMeshPart(a.id, 1, INT_MAX, block, a.data.data(), block));
    assert(!repo.cacheMeshPart(a.id, 1, offset(0), block, a.data.data(), block));
    assert(!repo.cacheMeshPart(a.id, parts, offset(0), block, a.data.data(), block));
    assert(!repo.cacheMeshPart(a.id, -1, offset(0), block, a.data.data(), block));
    assert(io.writes == 0 && !repo.mMeshHeader.at(a.id).getFlags());
    a.reopen(0);
    assert(a.write(repo, 2));
    std::filesystem::resize_file(a.path(), CACHE_PREAMBLE_SIZE + offset(3) - 1);
    {
        LLMeshRepoThread fresh;
        auto h = a.layout();
        h.setFromFlags(bit(2));
        assert(fresh.installMeshHeader(a.id, h, a.data.data(), header_bytes, true));
        assert(!fresh.mMeshHeader.at(a.id).getFlags());
    }
    a.read(repo, 2, false);
    a.reopen(0);
    std::filesystem::resize_file(a.path(), CACHE_PREAMBLE_SIZE - 1);
    std::array<U8, 8192> data{};
    S32 bytes = 0, size = 0;
    U32 flags = 0;
    assert(!repo.readMeshHeader(a.id, data.data(), static_cast<S32>(data.size()), bytes, size, flags));

    // A header larger than the first 4 KiB requires a second exact read.
    Asset b(6);
    LLMeshHeader large;
    large.mHeaderSize = static_cast<S32>(b.data.size());
    assert(repo.installMeshHeader(b.id, large, b.data.data(), large.mHeaderSize, false));
    assert(!repo.readMeshHeader(b.id, data.data(), large.mHeaderSize + CACHE_PREAMBLE_SIZE - 1,
                                bytes, size, flags));
    assert(repo.readMeshHeader(b.id, data.data(), static_cast<S32>(data.size()), bytes, size, flags));
    assert(size == large.mHeaderSize && bytes == size && !flags);
    assert(std::equal(b.data.begin(), b.data.end(), data.begin()));

    // Simulate an older cache advertising an unwritten reservation.
    Asset c(7);
    std::fill_n(c.data.begin() + offset(0), block, U8{0});
    assert(c.install(repo, offset(2)));
    c.read(repo, 0, false);
    c.reopen(bit(1));
}

void interrupted_publication()
{
    LLMeshRepoThread repo;
    Asset a(9);
    assert(a.install(repo, offset(1)));
    // Interrupt a component write after a partial payload, then after the
    // complete payload, before publishing a new preamble. Reopen each time.
    for (const int len : {block / 2, block})
    {
        FILE* file = std::fopen(a.path().c_str(), "r+b");
        assert(file && std::fseek(file, CACHE_PREAMBLE_SIZE + offset(1), SEEK_SET) == 0);
        assert(std::fwrite(a.data.data() + offset(1), 1, len, file) == static_cast<size_t>(len));
        assert(!std::fclose(file));
        a.reopen(bit(0));
    }
    for (Fault fault : {Fault::Payload, Fault::Flush})
    {
        io = {fault};
        assert(!a.write(repo, 1));
        assert(io.hits && io.opens == io.closes && !io.preambles);
        io = {};
        a.reopen(bit(0));
    }
    assert(a.write(repo, 1));
    a.reopen(bit(0) | bit(1));
}

void io_failures()
{
    int key = 10;
    for (Fault fault : {Fault::Open, Fault::Payload, Fault::Preamble, Fault::Seek, Fault::Flush, Fault::Close})
    {
        for (bool header : {false, true})
        {
            LLMeshRepoThread repo;
            Asset a(key++);
            if (!header) assert(a.install(repo));
            io = {fault};
            if (header) assert(a.install(repo, offset(1))); // parsed header remains usable in memory
            else assert(!a.write(repo, 0));
            assert(io.hits && io.opens == io.closes && repo.mMeshHeader.at(a.id).getFlags() == 0);
            io = {};
            std::array<U8, 8192> data{};
            S32 bytes = 0, size = 0;
            U32 flags = 0;
            bool readable = repo.readMeshHeader(a.id, data.data(), static_cast<S32>(data.size()), bytes, size, flags);
            assert(!readable || flags == 0);
        }
        if (fault == Fault::Payload || fault == Fault::Flush) continue;
        LLMeshRepoThread repo;
        Asset a(key++);
        assert(a.install(repo, offset(2)));
        auto revision = a.read(repo, 0);
        io = {fault};
        repo.invalidateMeshPart(a.id, 0, revision);
        assert(io.hits && io.opens == io.closes);
        assert(!std::filesystem::exists(a.path()) && !repo.mMeshHeader.at(a.id).getFlags());
        io = {};
    }
}

void competing_writers()
{
    for (int run = 0; run < 12; ++run)
    {
        LLMeshRepoThread repo;
        Asset a(100 + run);
        assert(a.install(repo));
        // Two workers per slot race a duplicate header. All eight blocks must survive.
        constexpr int workers = 2 * parts + 1;
        std::barrier start(workers);
        std::array<Trace, workers> traces{};
        std::vector<std::thread> writers;
        for (int i = 0; i < workers; ++i)
            writers.emplace_back([&, i]
            {
                start.arrive_and_wait();
                if (i == workers - 1) assert(!a.install(repo));
                else assert(a.write(repo, i % parts));
                traces[i] = io;
            });
        for (auto& worker : writers) worker.join();
        for (int i = 0; i < parts; ++i)
            assert(traces[i].preambles + traces[i + parts].preambles == 1);
        assert(traces.back().writes == 0);
        assert(repo.mMeshHeader.at(a.id).getFlags() == all);
        a.reopen(all);
    }
}
}

int main()
{
    assert(std::filesystem::current_path().filename().string().starts_with("mesh-cache-"));
    round_trip();
    bounds();
    interrupted_publication();
    io_failures();
    competing_writers();
    delayed_failure();
    std::cout << "Mesh cache checks passed\n";
}
