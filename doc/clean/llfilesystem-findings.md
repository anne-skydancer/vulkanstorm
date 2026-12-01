<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llfilesystem: root causes of the analysis findings (part 1: bugs and safety)

First analysis run on `clean/llfilesystem` (release-clean 298884e83c8): ASan/UBSan/LSan 0, TSan 0, MSVC `/analyze` 1,
clang-tidy 69; 122 tests pass. Read and checked against the code on 2026-11-30, with every caller of the changed
functions. Every case is Linden Lab or Firestorm code unless it says otherwise. This is the first of the two pull
requests of `doc/clean/plan.md` ("Two pull requests per subsystem"): the defect fixes and the fix-it families that can
change behaviour. The style families (use-nullptr, use-using, use-auto, return-braced-init-list, deprecated-headers)
are the second pull request. The macOS files (`lldir_mac*`, `lldir_utils_objc*`) are not touched.

Tests that ran in the analysis jobs of this library: the unit test group `LLDirIterator` (target
`PROJECT_llfilesystem_TEST_lldiriterator`) and the integration test group `LLDir` (target `INTEGRATION_TEST_lldir`).
In the first run they had 1 and 7 tests, all passing. There are no tests of `LLDiskCache`, `LLFileSystem` or
`LLLFSThread` (see "Left" below). Counts after this change are in the last section.

## Behaviour changes a user or a caller can see

1. A cache folder whose path contains `sl_cache` no longer makes every file in it a cache file: only a file whose
   NAME starts with `sl_cache` is counted, purged or cleared (D2). Same for `removeOldVFSFiles` and the names
   `inv.llsd` and `db2.x` (only the file name, not the folders above, is searched).
2. One file that vanishes while the purge scans the disk cache no longer ends that scan (D1): the purge and the stored
   cache size are now complete where the purge used to stop at the first vanished file.
3. A static asset in `app_settings/fs_static_assets` whose file name is not a UUID is ignored with a warning; it used
   to be copied into the cache as the null UUID. Upper-case UUID file names now protect their cache entry from the
   purge (the skip list holds the canonical lower-case text) (D6). The shipped files are all lower-case UUIDs.
4. `LLFileSystem::getExists` is false and `getFileSize` is 0 for a cache file that cannot be examined (they were true
   and -1) (F3). On Windows the cache now finds its files under a user name with non-ASCII characters (E).
5. `LLFileSystem::write` returns false when the final flush fails (disk full) (F2), so an asset transfer
   (`lltransfertargetvfile.cpp:152`) now fails and removes its temporary file where it used to keep a truncated one; the
   mesh repository ignores the result, as before. `read` sets the byte count to 0
   when it fails (F1).
6. `LLDir::setCacheDir` and `setSoundCacheDir` no longer truncate and delete a file called `temp` in the chosen folder
   (L2).
7. `LLDir::getNextFileInDir` on Linux starts again after it has returned false, as on Windows, and a second mask in the
   same folder has its own position (X1); on Windows a mask that matched nothing is looked at again on the next call
   (W3).
8. `LLDirIterator` with a mask with unbalanced braces (`{a,b`, `a}`) finds nothing and logs a warning; it used to
   crash the viewer with `LL_ERRS` (I2). `LLLFSThread::write` at offset 0 truncates the file first (T2): its only
   caller, `llaudiodecodemgr.cpp:515`, writes a whole decoded file from offset 0.

## Defects (verdict, caller check, fix, test)

| Id | Verdict | What was checked and what was done |
|---|---|---|
| D1 `purge` scan ends at one failed file | **Real** | `continue` after a failed `file_size`/`last_write_time` left `ec` set, so the `while (... && !ec.failed())` ended. Only `purge` had this: in the other three loops the next `increment` clears `ec` (Boost.Filesystem 1.90 source, the version we ship), so they went on. All four loops (purge, clearCache, dirFileSize, removeOldVFSFiles) now use one helper, `scan_files`, in `lldiskcache.cpp`: a file that cannot be examined is skipped and the scan goes on; a folder that cannot be read is skipped (`skip_permission_denied`); a failing increment ends the scan with a warning (the iterator is not trustworthy after it). `purge` runs on the purge thread, the others on the main thread; nothing shared is added. No test (see Left). |
| D2 `sl_cache` matched anywhere in the path | **Real** | `find(CACHE_FILENAME_PREFIX) != npos` on the whole path. `is_cache_file` compares the start of the file name. The same for `inv.llsd` and `db2.x`, which keep deleting the same file names. |
| D3 narrow `path().string()` | **Real (Windows)** | The files are kept as `boost::filesystem::path` (`CacheFile`), strings are made by `ll_fspath_to_utf8` (wide to UTF-8, no exception); `string()` on the purge thread could throw for a character outside the code page and was not caught. |
| D4 debug counts and `deleted_so_far` | **Real** | The debug branch counted `del` and `skip` a second time, and added the size of kept files to `deleted_so_far`. One `actions` vector now says what happened to each file; the counts are taken in the main loop and only files really removed count (a failed delete is KEEP). |
| D5 stored size never updated | **Real** | The early return below the high water mark now calls `updateCacheSize` (only after a complete scan); `clearCache` rescans (`dirFileSize(…, true)`) after the static assets are copied back. `getCacheInfo` and the percentage log no longer divide by a maximum of 0. |
| D6 skip list keys | **Real** | See behaviour change 3. |
| F1 `FILE*` leak when `fseek` fails; stale `mBytesRead` | **Real** | `FilePtr` (unique_ptr with `fclose`) in `read` and `write`. `getLastBytesRead` callers (`llaudiodecodemgr.cpp:112`, `llassetstorage.cpp:1416`, `lltransfersourceasset.cpp:136`, `llxfer_vfile.cpp:292`, `llpreviewscript.cpp:3251`, `llviewerassetstorage.cpp:206`) all use it after `read`; 0 on failure is what they need. |
| F2 flush at `fclose` ignored | **Real** | `write` returns the result of `fclose` too. |
| F3 `file_size` failure | **Real** | See behaviour change 4. |
| F4 `seek` overflow; `FTM_VFILE_WAIT`; `updateFileAccessTime` | **Real / cruft** | The sum is formed in 64 bits. The unused timer is removed; `updateFileAccessTime` is `static` (no caller outside the class). |
| L1 listings throw | **Real** | `getFilesInDir` and `getDirectoriesInDir` share one helper that uses the error-code forms; an unreadable folder or an entry that vanished no longer throws out of the caller (callers: CEF cache purge on a background thread, preferences, UI preview). |
| L2 probe file `temp` | **Real** | One helper makes the probe name from a UUID and creates it with `"wbx"` (exclusive). Test `LLDir` 10. |
| L3 `sLocalized`, `mSkinDirCache` | **Not proven, left** | The callers of `findSkinnedFilename(s)` (fonts, XUI, notifications, emoji, texture list, media control, RLV) all run on the main thread during UI and startup work; no second thread was found. Adding a lock to a function-static would only be a guess. |
| L4 `getDumpDir` lazy static | **Not proven, left** | The callers of `LL_PATH_DUMP` are the main thread (`llappviewer.cpp`) and the crash logger, which is its own process. `findFile` took the vector by value: now `const&`. |
| L5 `ELLPathToString` | **Real (log text)** | `LL_PATH_DUMP`, `LL_PATH_FS_RESOURCES`, `LL_PATH_FS_SOUND_CACHE` added (they logged "Invalid ELLPath value"). |
| W1 Windows buffers | **Real** | `GetModuleFileName` returning `MAX_PATH` wrote one past the buffer; `GetTempPath` and `GetCurrentDirectory` left the buffer unwritten when it was too small. `get_win32_string` grows the buffer (limit 65536 characters). It runs during static initialisation: it uses only the stack, `std::wstring` and Win32 calls. |
| W2 `CoTaskMemFree` | **Real** | Called also when `SHGetKnownFolderPath` failed, as its contract says. |
| W3 `getNextFileInDir` | **Real** | `closeDirSearch()` closes and resets the handle and clears the name (also in the destructor); a search that finds nothing remembers nothing, so the next call tries again; no stale `GetLastError`; no `FindClose(INVALID_HANDLE_VALUE)`; `clear()` instead of `mCurrentDir[0] = 0`. The wrap-around (false at the end, the next call starts again) is kept; callers `lggbeammaps.cpp`, `llenvironment.cpp`, `llfloaterpreference.cpp`, `llfloateruipreview.cpp` loop until false. Test `LLDir` 9 exercises it only where the tests are run on Windows, which no CI job does. |
| W4 dead text | **Cruft** | The `#if 0` `GetDllVersion` block with its macro and declaration, the commented-out report block and the `#if 1/#else` removed. |
| X1 Linux `getNextFileInDir` | **Real** | See behaviour change 7; glob characters in the folder name are escaped; unused `mDirp` removed. Test `LLDir` 9. |
| I1 `LLDirIterator` double delete | **Real (latent)** | `unique_ptr`, copy deleted (no caller copies one). `[[fallthrough]]` added. |
| I2 `glob_to_regex` `LL_ERRS` | **Real** | `llconversationlog.cpp:420` builds the mask from conversation names; user text must not crash the viewer. The function returns `std::optional`; the iterator is invalid with a warning. Tests `LLDirIterator` 2. |
| T1 `lllfsthread` | **Real** | A failed seek in a read is a failed read (`llassert_always` crashed); "read called" in `write`; `FILE_RENAME` and `FILE_REMOVE` were never used (by name: no other mention in the tree). |
| T2 write never truncates | **Real (latent)** | See behaviour change 8. |
| E encoding | **Real (Windows)** | `llfspath.h`: `ll_utf8_to_fspath` and `ll_fspath_to_utf8`, used in the disk cache, `LLFileSystem`, `LLDir` listings, `LLDirIterator` and the tests. `getFilesInDir`, `getDirectoriesInDir`, `deleteDirAndContents` and `LLDirIterator` already converted the folder name on Windows but returned names through `string()`. Linux is unchanged. |
| `lldirguard.h` | **Dead** | Searched by name in `indra`, `scripts`, `.github`, `doc`, the CMake files, settings and XUI: only its own file and the CMake entry. Removed. |

## Fix-it families (each its own commit)

`modernize-use-override` (lllfsthread.h, lldir_linux.h, lldiskcache.h and the same on lldir_win32.h, which the Linux
analysis does not compile), `modernize-use-equals-default` (4), `modernize-use-default-member-init` and
`cppcoreguidelines-pro-type-member-init` (3), `modernize-use-emplace` (1), `modernize-use-ranges` (2),
`modernize-use-scoped-lock` (2), `modernize-pass-by-value` (2), `performance-inefficient-string-concatenation` (1),
`modernize-avoid-bind` (2: lambdas, and the `boost/bind` include goes), `performance-unnecessary-value-param` (1:
`findFile`), `modernize-loop-convert` and `performance-unnecessary-copy-initialization` (1 each: the code they pointed
at was rewritten by the defect fixes above), the two triage cases (the assignment in `if` in `lldir_linux.cpp`, the
shadowed `found` in `findSkinnedFilenames`). The avoid-bind, value-param and triage fixes are inside the defect commits
of `lldir.cpp` and `lldir_linux.cpp`; nothing else in the commit history above is mixed.

## Left, and why

- No tests for `LLDiskCache`, `LLFileSystem` and `LLLFSThread`: the disk cache needs `LLApp` and the singleton
  machinery, `LLFileSystem` reads `LLDiskCache::sCacheDir` (a private static set by the constructor), and
  `LLLFSThread` needs a queued thread and APR. Each would need a fixture that does not exist; the changed paths were
  read line by line instead.
- L3 and L4 (above): not proven to be reached by more than one thread.
- `countFilesInDir` on Linux still passes the folder name to `glob` unescaped (same class as X1). Nothing calls it; it is
  a virtual function that the macOS files also implement, so it goes when they do.
- With a maximum cache size of 0 the purge deletes every file that is not a static asset, every minute (as before).
- No Windows test ran: the analysis jobs run the tests on Linux, and the MSVC job only compiles. The Windows code was
  read line by line twice (coder and auditor), and the exclusive probe mode `wbx` was tried on Windows by itself.
- The style families: see "Part 2" at the end of this file.

## Result of the analysis run (run 46439263377, head a32553d77d0, before the audit round)

All jobs green; `] fail` appears 0 times in the logs. ASan/UBSan/LSan 0, TSan 0, MSVC 0, clang-tidy 28 (all part-2
style families: use-nullptr, use-auto, return-braced-init-list, deprecated-headers, use-using). Tests, from the ASan
and TSan logs: unit group `LLDirIterator` 3 of 3 passed (it was 1), integration group `LLDir` 10 of 10 passed (it was
7). The baseline is
`.github/analysis/baseline/llfilesystem.json` (no `build|` entry): that run's 28 less two findings this pull request had
itself introduced (`use-starts-ends-with` in `lldiskcache.cpp`, a braced return in `llfspath.h`), fixed in the audit round, so 26.

# Part 2: style

Five commits, one per family, each with `(style)` at the end of its subject, so that the analysis workflow compares the
compiled code before and after each one (`doc/clean/analysis.md`, "Identical compiled code"). clang-tidy's 26 findings
are all rewritten and the baseline is empty.

| Family | What was done |
|---|---|
| `modernize-use-nullptr` | `lldir_linux.cpp`, `lllfsthread.cpp` and the four lines of `lldir_win32.cpp`, which the Linux analysis does not compile. The two `llassert` conditions in `lllfsthread.cpp` are changed too; a release build drops them. |
| `modernize-use-using` | Six `typedef`s. `typedef enum ELLPath { } ELLPath;` became `enum ELLPath { };`, the plain C++ form, rather than the tool's `using ELLPath = enum ELLPath { };`. |
| `modernize-deprecated-headers` | `errno.h` became `<cerrno>` in `lldir.cpp` and `lldir_linux.h`. |
| `modernize-return-braced-init-list` | Three empty strings and the four `SepOff` pairs of `LLDir::needSep`. |
| `modernize-use-auto` | Two iterators from `find()` and two `new` expressions. `found` in `findSkinnedFilenames` is now a plain iterator (it was a `const_iterator`); it is only read. |

Every edit replaces lines one for one, so no line number moves.

Not proven by the comparison: the four `nullptr` lines of `lldir_win32.cpp`, which are therefore in a commit of their
own without the tag (the Windows builds compile them), and the two `llassert` conditions. Left: `errno.h` in `lldir_win32.cpp`, because only families that cannot change the meaning of
the rest of the file are applied to code the comparison does not cover; the tests (`tests/`), which clang-tidy does not
read; and the macOS files.
