/**
 * @file lldiskcache.cpp
 * @brief The disk cache implementation.
 *
 * Note: Rather than keep the top level function comments up
 * to date in both the source and header files, I elected to
 * only have explicit comments about each function and variable
 * in the header - look there for details. The same is true for
 * description of how this code is supposed to work.
 *
 * $LicenseInfo:firstyear=2009&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2020, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "linden_common.h"
#include "llapp.h"
#include "llassettype.h"
#include "lldir.h"
#include "llfspath.h"
#include <boost/filesystem.hpp>
#include <chrono>

#include "lldiskcache.h"

// purge() and the main thread share these without a lock; they must never fall back to a hidden mutex.
static_assert(std::atomic<uintmax_t>::is_always_lock_free, "disk cache size must be lock-free");
static_assert(std::atomic<F32>::is_always_lock_free, "disk cache water marks must be lock-free");
static_assert(std::atomic<time_point<system_clock>>::is_always_lock_free, "disk cache scan time must be lock-free");

 /**
  * The prefix inserted at the start of a cache file filename to
  * help identify it as a cache file. It's probably not required
  * (just the presence in the cache folder is enough) but I am
  * paranoid about the cache folder being set to something bad
  * like the users' OS system dir by mistake or maliciously and
  * this will help to offset any damage if that happens.
  */
static const std::string CACHE_FILENAME_PREFIX("sl_cache");

std::string LLDiskCache::sCacheDir;

namespace
{
    // Calls visit(path) for every regular file that the iterator type ITER (directory_iterator or
    // recursive_directory_iterator) finds in dir, until visit returns false. A file that cannot be examined or that
    // vanished meanwhile is skipped and the scan goes on. A folder that cannot be read is skipped (the options below);
    // if stepping on fails for another reason, the scan ends there, because the iterator cannot be trusted any more.
    // Returns false when the folder could not be read or the scan ended early on an error: what was seen is then only a
    // part of what is there.
    template <typename ITER, typename VISIT>
    bool scan_files(const std::string& dir, const VISIT& visit)
    {
        namespace fs = boost::filesystem;

        boost::system::error_code ec;
        const fs::path root(ll_utf8_to_fspath(dir));
        if (!fs::is_directory(root, ec))
        {
            return false;
        }

        ec.clear();
        const ITER end_iter;
        ITER iter(root, fs::directory_options::skip_permission_denied, ec);
        while (!ec && iter != end_iter)
        {
            boost::system::error_code entry_ec;
            if (fs::is_regular_file(iter->status(entry_ec)) && !entry_ec && !visit(iter->path()))
            {
                return true;
            }
            iter.increment(ec);
        }
        if (ec)
        {
            LL_WARNS("LLDiskCache") << "Scan of " << dir << " ended early: " << ec.message() << LL_ENDL;
        }
        return !ec;
    }

    // A cache file is recognised by its file NAME starting with the prefix; a folder above it may be called anything.
    bool is_cache_file(const boost::filesystem::path& path)
    {
        return ll_fspath_to_utf8(path.filename()).starts_with(CACHE_FILENAME_PREFIX);
    }

    struct CacheFile
    {
        std::time_t time;
        uintmax_t size;
        boost::filesystem::path path;
    };
}

// <FS:Ansariel> Optimize asset simple disk cache
static const char* subdirs = "0123456789abcdef";

LLDiskCache::LLDiskCache(const std::string& cache_dir,
                         const uintmax_t max_size_bytes,
                         const bool enable_cache_debug_info
// <FS:Beq> Add High/Low water mark support
                         ,const F32 highwater_mark_percent
                         ,const F32 lowwater_mark_percent
// </FS:Beq>
                         ) :
    mMaxSizeBytes(max_size_bytes),
    mEnableCacheDebugInfo(enable_cache_debug_info)
{
    sCacheDir = cache_dir;
    LLFile::mkdir(cache_dir);

    // <FS:Ansariel> Optimize asset simple disk cache
    for (S32 i = 0; i < 16; i++)
    {
        std::string dirname = cache_dir + gDirUtilp->getDirDelimiter() + subdirs[i];
        LLFile::mkdir(dirname);
    }
    // </FS:Ansariel>
    // <FS:Beq> add static assets into the new cache after clear.
    // Only missing entries are copied on init, skiplist is setup
    // For everything we populate FS specific assets to allow future updates
    prepopulateCacheWithStatic();
    // </FS:Beq>
}

// WARNING: purge() is called by LLPurgeDiskCacheThread. As such it must
// NOT touch any LLDiskCache data without introducing and locking a mutex!

// Interaction through the filesystem itself should be safe. Let’s say thread
// A is accessing the cache file for reading/writing and thread B is trimming
// the cache. Let’s also assume using llifstream to open a file and
// boost::filesystem::remove are not atomic (which will be pretty much the
// case).

// Now, A is trying to open the file using llifstream ctor. It does some
// checks if the file exists and whatever else it might be doing, but has not
// issued the call to the OS to actually open the file yet. Now B tries to
// delete the file: If the file has been already marked as in use by the OS,
// deleting the file will fail and B will continue with the next file. A can
// safely continue opening the file. If the file has not yet been marked as in
// use, B will delete the file. Now A actually wants to open it, operation
// will fail, subsequent check via llifstream.is_open will fail, asset will
// have to be re-requested. (Assuming here the viewer will actually handle
// this situation properly, that can also happen if there is a file containing
// garbage.)

// Other situation: B is trimming the cache and A wants to read a file that is
// about to get deleted. boost::filesystem::remove does whatever it is doing
// before actually deleting the file. If A opens the file before the file is
// actually gone, the OS call from B to delete the file will fail since the OS
// will prevent this. B continues with the next file. If the file is already
// gone before A finally gets to open it, this operation will fail and the
// asset will have to be re-requested.
void LLDiskCache::purge()
{
    LL_PROFILE_ZONE_SCOPED;

    if (mEnableCacheDebugInfo)
    {
        LL_INFOS() << "Total dir size before purge is " << dirFileSize(sCacheDir) << LL_ENDL;
    }

    boost::system::error_code ec;
    auto start_time = std::chrono::high_resolution_clock::now();

    std::vector<CacheFile> file_info;

    uintmax_t file_size_total = 0; // <FS:Beq/> try to make simple cache less naive.

    // <FS:Ansariel> Optimize asset simple disk cache: the files are in subfolders
    bool stopped = false;
    const bool complete = scan_files<boost::filesystem::recursive_directory_iterator>(sCacheDir, [&](const boost::filesystem::path& path)
    {
        if (!LLApp::isRunning())
        {
            stopped = true;
            return false;
        }
        if (is_cache_file(path))
        {
            boost::system::error_code file_ec;
            const uintmax_t file_size = boost::filesystem::file_size(path, file_ec);
            if (file_ec)
            {
                return true; // gone or unreadable: this file does not count, the scan goes on
            }
            const std::time_t file_time = boost::filesystem::last_write_time(path, file_ec);
            if (file_ec)
            {
                return true;
            }
            file_size_total += file_size; // <FS:Beq/> try to make simple cache less naive.
            file_info.push_back({ file_time, file_size, path });
        }
        return true;
    });
    // </FS:Ansariel>
    if (stopped)
    {
        return;
    }

    // <FS:Beq> add high water/low water thresholds to reduce the churn in the cache.
    // One consistent snapshot of the settings the main thread may change while we run.
    const uintmax_t max_size_bytes = mMaxSizeBytes.load();
    const F32 high_percent = mHighPercent.load();
    const F32 low_percent = mLowPercent.load();
    const std::shared_ptr<const skip_set_t> skip_list = getSkipList();

    LL_DEBUGS("LLDiskCache") << "Cache is " << (max_size_bytes ? (int)(((F32)file_size_total)/max_size_bytes*100.0) : 0) << "% full" << LL_ENDL;
    if( file_size_total < max_size_bytes * (high_percent/100) )
    {
        // Nothing to do here, but the scan found out how big the cache is (getCacheInfo and dirFileSize use it)
        // only a complete scan knows
        if (complete)
        {
            updateCacheSize(file_size_total);
        }
        LL_DEBUGS("LLDiskCache") << "Not exceded high water - do nothing" << LL_ENDL;
        return;
    }
    // If we reach here we are above the trigger level so we must purge until we've removed enough to take us down to the low water mark.
    // </FS:Beq>
    // <FS:Beq/> sort oldest to newest, to we can remove the oldest files first.
    std::ranges::sort(file_info, {}, &CacheFile::time);


    // <FS:Beq> add high water/low water thresholds to reduce the churn in the cache.
    auto target_size = (uintmax_t)(max_size_bytes * (low_percent/100));
    LL_INFOS() << "Purging cache to a maximum of " << target_size << " bytes" << LL_ENDL;
    // </FS:Beq>

    // <FS:Beq> Extra accounting to track the retention of static assets
    // what happened to each file of file_info (the files after the last one looked at are kept)
    enum class purge_action { keep_file = 0, delete_file, skip_file };
    std::vector<purge_action> actions(file_info.size(), purge_action::keep_file);
    size_t del = 0;
    size_t skip = 0;
    // </FS:Beq>
    // <FS:Beq> revised purge logic to track amount removed not retained to shortern loop
    uintmax_t deleted_size_total = 0;
    for (size_t i = 0; i < file_info.size(); ++i)
    {
        if (!LLApp::isRunning())
        {
            return;
        }

        // first check if we still need to delete more files
        if ((file_size_total - deleted_size_total) <= target_size)
        {
            break;
        }
        const CacheFile& entry = file_info[i];

        // <FS> Make sure static assets are not eliminated
        // skip "sl_cache_" and trailing "_N"; a file name that is too short for that must not make substr throw on
        // the purge thread
        const std::string name = ll_fspath_to_utf8(entry.path.stem());
        const std::string uuid_as_string = (name.size() >= CACHE_FILENAME_PREFIX.size() + 1)
                                         ? name.substr(CACHE_FILENAME_PREFIX.size() + 1, 36)
                                         : std::string();
        if (skip_list->find(uuid_as_string) != skip_list->end())
        {
            // this is one of our protected items so no purging
            actions[i] = purge_action::skip_file;
            skip++;
            continue;
        }
        // </FS>

        boost::filesystem::remove(entry.path, ec);
        if (ec.failed())
        {
            LL_WARNS() << "Failed to delete cache file " << ll_fspath_to_utf8(entry.path) << ": " << ec.message() << LL_ENDL;
        }
        else
        {
            // count only what was really removed, so skipped static assets and failed deletes
            // neither stop the purge short nor understate the stored cache size
            actions[i] = purge_action::delete_file;
            del++;
            deleted_size_total += entry.size;
        }
    }
// <FS:Beq> update the debug logging to be more useful
    auto end_time = std::chrono::high_resolution_clock::now();
    auto execute_time = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time).count();
// </FS:Beq>
    if (mEnableCacheDebugInfo)
    {
        // Log afterward so it doesn't affect the time measurement
        // Logging thousands of file results can take hundreds of milliseconds
        uintmax_t deleted_so_far{ 0 }; // <FS:Beq/> update the debug logging to be more useful
        for (size_t i = 0; i < file_info.size(); ++i)
        {
            if (!LLApp::isRunning())
            {
                return;
            }
            const CacheFile& entry = file_info[i];
            // <FS> Static asset stuff
            const char* action = "KEEP";
            switch (actions[i])
            {
                case purge_action::delete_file:
                    action = "DELETE";
                    deleted_so_far += entry.size; // <FS:Beq/> update the debug logging to be more useful
                    break;
                case purge_action::skip_file:
                    action = "STATIC";
                    break;
                case purge_action::keep_file:
                    break;
            }
            // </FS>

            // have to do this because of LL_INFO/LL_END weirdness
            std::ostringstream line;

            line << action << "  ";
            line << entry.time << "  ";
            line << entry.size << "  ";
            line << ll_fspath_to_utf8(entry.path);
            line << " (" << file_size_total - deleted_so_far << "/" << max_size_bytes << ")"; // <FS:Beq/> update the debug logging to be more useful
            LL_INFOS() << line.str() << LL_ENDL;
        }
    }

    auto newCacheSize = updateCacheSize(file_size_total - deleted_size_total);
    LL_INFOS("LLDiskCache") << "Total dir size after purge is " << newCacheSize << LL_ENDL;
    LL_INFOS("LLDiskCache") << "Cache purge took " << execute_time << " ms to execute for " << file_info.size() << " files" << LL_ENDL;
// </FS:Beq>
    LL_INFOS("LLDiskCache") << "Deleted: " << del << " Skipped: " << skip << " Kept: " << (file_info.size() - del - skip) << LL_ENDL;    // <FS:Beq/> Extra accounting to track the retention of static assets
    LL_INFOS("LLDiskCache") << "Total of " << deleted_size_total << " bytes removed." << LL_ENDL;    // <FS:Beq/> Extra accounting to track the retention of static assets
}

const std::string LLDiskCache::metaDataToFilepath(const LLUUID& id, LLAssetType::EType at)
{
    // <FS:Ansariel> Store assets in subfolders
    //return llformat("%s%s%s_%s_0.asset", sCacheDir.c_str(), gDirUtilp->getDirDelimiter().c_str(), CACHE_FILENAME_PREFIX.c_str(), id.asString().c_str());
    char id_string[36]{};
    return llformat("%s%s%c%s%s_%s_0.asset", sCacheDir.c_str(), gDirUtilp->getDirDelimiter().c_str(), id.toStringFast(id_string)[0], gDirUtilp->getDirDelimiter().c_str(), CACHE_FILENAME_PREFIX.c_str(), id.asString().c_str());
    // <FS:Ansariel>
}

const std::string LLDiskCache::getCacheInfo()
{
    LL_PROFILE_ZONE_SCOPED; // <FS:Beq/> add some instrumentation
    std::ostringstream cache_info;

    const uintmax_t max_size_bytes = mMaxSizeBytes.load();
    F32 max_in_mb = (F32)max_size_bytes / (1024.0f * 1024.0f);
    // <FS:Beq> stall prevention. We still need to make sure this initialised when called at startup.
    const uintmax_t stored_size = mStoredCacheSize.load();
    const uintmax_t used_size = (stored_size > 0) ? stored_size : dirFileSize(sCacheDir);
    // a cache of size 0 must not make a division by zero
    const F32 percent_used = (max_size_bytes > 0) ? ((F32)used_size / (F32)max_size_bytes) * 100.0f : 0.0f;
    // </FS:Beq>
    cache_info << std::fixed;
    cache_info << std::setprecision(1);
    cache_info << "Max size " << max_in_mb << " MB ";
    cache_info << "(" << percent_used << "% used)";

    return cache_info.str();
}

// <FS:Beq> Copy static items into cache and add to the skip list that prevents their purging
// The list is a set (duplicates collapse); it is not otherwise validated.
std::shared_ptr<const LLDiskCache::skip_set_t> LLDiskCache::getSkipList() const
{
    std::scoped_lock lock(mSkipListMutex);
    return mSkipList;
}

void LLDiskCache::prepopulateCacheWithStatic()
{
    // Build the new set privately; purge() on the purge thread keeps using the previous snapshot meanwhile.
    auto new_skip_list = std::make_shared<skip_set_t>();

    std::vector<std::string> from_folders;
    from_folders.emplace_back(gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "fs_static_assets"));
#ifdef OPENSIM
    from_folders.emplace_back(gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "static_assets"));
#endif

    for (const auto& from_folder : from_folders)
    {
        if (gDirUtilp->fileExists(from_folder))
        {
            const auto assets_to_copy = gDirUtilp->getFilesInDir(from_folder);
            for (const auto& file_name : assets_to_copy)
            {
                std::string from_asset_file = from_folder;
                from_asset_file += gDirUtilp->getDirDelimiter();
                from_asset_file += file_name;
                // we store static assets as UUID.asset_type the asset_type is not used in the current simple cache format
                const std::string base_name{ gDirUtilp->getBaseFileName(from_asset_file, true) };
                if (!LLUUID::validate(base_name))
                {
                    // the cache names its files by the canonical UUID text; a name that is no UUID has no cache file
                    LL_WARNS("LLDiskCache") << "Static asset " << from_asset_file << " is not named by a UUID, ignored" << LL_ENDL;
                    continue;
                }
                const LLUUID uuid{ base_name };
                // the skip list holds the canonical text (lower case), as purge() finds it in the cache file names
                const std::string uuid_as_string{ uuid.asString() };
                auto to_asset_file = metaDataToFilepath(uuid, LLAssetType::AT_UNKNOWN);
                if (!gDirUtilp->fileExists(to_asset_file))
                {
                    if (mEnableCacheDebugInfo)
                    {
                        LL_INFOS("LLDiskCache") << "Copying static asset " << from_asset_file << " to cache from " << from_folder << LL_ENDL;
                    }
                    if (!LLFile::copy(from_asset_file, to_asset_file))
                    {
                        LL_WARNS("LLDiskCache") << "Failed to copy " << from_asset_file << " to " << to_asset_file << LL_ENDL;
                    }
                }
                if (new_skip_list->insert(uuid_as_string).second)
                {
                    if (mEnableCacheDebugInfo)
                    {
                        LL_INFOS("LLDiskCache") << "Adding " << uuid_as_string << " to skip list" << LL_ENDL;
                    }
                }
            }
        }
    }

    std::scoped_lock lock(mSkipListMutex);
    mSkipList = std::move(new_skip_list);
}
// </FS:Beq>

void LLDiskCache::clearCache()
{
    LL_INFOS() << "clearing cache " << sCacheDir << LL_ENDL;
    /**
     * See notes on performance in dirFileSize(..) - there may be
     * a quicker way to do this by operating on the parent dir vs
     * the component files but it's called infrequently so it's
     * likely just fine
     */
    scan_files<boost::filesystem::recursive_directory_iterator>(sCacheDir, [](const boost::filesystem::path& path)
    {
        if (is_cache_file(path))
        {
            boost::system::error_code ec;
            boost::filesystem::remove(path, ec);
            if (ec.failed())
            {
                LL_WARNS() << "Failed to delete cache file " << ll_fspath_to_utf8(path) << ": " << ec.message() << LL_ENDL;
            }
        }
        return true;
    });

    // <FS:Beq> add static assets into the new cache after clear
    LL_INFOS() << "prepopulating new cache " << LL_ENDL;
    prepopulateCacheWithStatic();
    // the stored size is stale after the clearing; count what is left (the static assets)
    dirFileSize(sCacheDir, true);
    LL_INFOS() << "Cleared cache " << sCacheDir << LL_ENDL;
}

void LLDiskCache::removeOldVFSFiles()
{
    //VFS files won't be created, so consider removing this code later
    static const char CACHE_FORMAT[] = "inv.llsd";
    static const char DB_FORMAT[] = "db2.x";

    scan_files<boost::filesystem::directory_iterator>(gDirUtilp->getExpandedFilename(LL_PATH_CACHE, ""), [](const boost::filesystem::path& path)
    {
        // the name of the file, not the folders above it, holds the marker
        const std::string name = ll_fspath_to_utf8(path.filename());
        if (name.find(CACHE_FORMAT) != std::string::npos || name.find(DB_FORMAT) != std::string::npos)
        {
            boost::system::error_code ec;
            boost::filesystem::remove(path, ec);
            if (ec.failed())
            {
                LL_WARNS() << "Failed to delete cache file " << ll_fspath_to_utf8(path) << ": " << ec.message() << LL_ENDL;
            }
        }
        return true;
    });
}

// <FS:Beq> Lets not scan every single time if we can avoid it eh?
// uintmax_t LLDiskCache::dirFileSize(const std::string& dir)
// {
uintmax_t LLDiskCache::updateCacheSize(const uintmax_t newsize)
{
    mStoredCacheSize = newsize;
    mLastScanTime = system_clock::now();
    return newsize;
}

uintmax_t LLDiskCache::dirFileSize(const std::string& dir, bool force)
{
    using namespace std::chrono;
    const seconds cache_duration{ 120 };// A rather arbitrary number. it takes 5 seconds+ on a fast drive to scan 80K+ items. purge runs every minute and will update. so 120 should mean we never need a superfluous cache scan.

    const auto current_time = system_clock::now();

    const auto time_difference = duration_cast<seconds>(current_time - mLastScanTime.load());

    // Check if the cached result can be used
    if( !force && time_difference < cache_duration )
    {
        const uintmax_t stored_size = mStoredCacheSize.load();
        LL_DEBUGS("LLDiskCache") << "Using cached result: " << stored_size << LL_ENDL;
        return stored_size;
    }
// </FS:Beq>
    uintmax_t total_file_size = 0;

    /**
     * There may be a better way that works directly on the folder (similar to
     * right clicking on a folder in the OS and asking for size vs right clicking
     * on all files and adding up manually) but this is very fast - less than 100ms
     * for 10,000 files in my testing so, so long as it's not called frequently,
     * it should be okay. Note that's it's only currently used for logging/debugging
     * so if performance is ever an issue, optimizing this or removing it altogether,
     * is an easy win.
     */
    scan_files<boost::filesystem::recursive_directory_iterator>(dir, [&total_file_size](const boost::filesystem::path& path)
    {
        if (is_cache_file(path))
        {
            boost::system::error_code ec;
            const uintmax_t file_size = boost::filesystem::file_size(path, ec);
            if (!ec)
            {
                total_file_size += file_size;
            }
        }
        return true;
    });

// <FS:Beq> Lets not scan every single time if we can avoid it eh?
    // return total_file_size;
    return updateCacheSize(total_file_size);
// </FS:Beq>
}

LLPurgeDiskCacheThread::LLPurgeDiskCacheThread() :
    LLThread("PurgeDiskCacheThread", nullptr)
{
}

void LLPurgeDiskCacheThread::run()
{
    constexpr std::chrono::seconds CHECK_INTERVAL{60};

    while (LLApp::instance()->sleep(CHECK_INTERVAL))
    {
        LLDiskCache::instance().purge();
    }
}
