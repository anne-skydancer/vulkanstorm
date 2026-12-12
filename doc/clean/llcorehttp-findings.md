<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llcorehttp: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llcorehttp` on release-clean e1466cd6f87, 2026-12-11. Sources: a
read of the library (`indra/llcorehttp`: the request, policy, transport and service code, the buffer classes and the
WebSocket manager) and the first analysis run on the base (48884037378). Every case is Linden Lab or Firestorm code
unless it says otherwise. Earlier hotfixes had already hardened the stop path, the reply decoding and the policy
admission, so the read concentrated on what they left.

As the owner decided on 2026-12-03, these fixes stay on release-clean: they are not hotfixed onto the shipping lines,
and the clean code is tested in world once, when the whole pass is done.

"Test n" is a test of the `llcorehttp` integration test, in the file named. The libcurl callbacks are `protected`
members and the failure paths below need a libcurl that fails, so some fixes have no test; they are read-checked and
compiled by every CI build.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| `_httpoprequest.cpp` `stageFromRequest` | A request's policy class is a caller's number (`createPolicyClass()` returns `INVALID_POLICY_ID` when the limit is reached). Nothing checked it: the worker thread indexed the class list and the multi handle array with it (`const int policy_class(op->mReqPolicy)` made it -1). | A class that does not exist is answered at once with `HE_INVALID_ARG` on the reply queue. `HttpPolicy::getClassCount()` is new. `stageFromRequest` is the only place that changed. `llcorehttp_test` test 28. |
| `_httpopsetget.cpp` `setupGet`, `setupSet` | `HttpService::sOptionDesc[opt]` was indexed with a caller's option, which can be `PO_LAST` or any other number. | Refused with `HE_INVALID_ARG` (an invalid handle for the caller). Test 29 (through `setupSet`; `setupGet` has no caller outside the tests, so the same check there is read-checked only). |
| `bufferarray.cpp` `Block::alloc` | The block and its data are one allocation of `len + sizeof(Block) + a pointer`: for a huge `len` (`appendBufferAlloc(SIZE_MAX)`) the sum wrapped to a small size and the constructor then cleared `len` bytes into it. | `std::bad_alloc` when the sum would wrap. `test_bufferarray` test 9. |
| `_httpoprequest.cpp` `os_strlower` | `tolower(char)` with a negative `char` (a header byte above 0x7F) is undefined behaviour (MSVC's debug runtime asserts on it). | Passed as `unsigned char`. |
| `bufferstream.cpp` `pbackfail` | Compared a `char` with an `int_type`: a byte above 0x7F is negative as a `char` and never equal to its `int_type`, so a put-back of such a byte always failed. | Compared as `int_type`. `test_bufferstream` test 8. |
| `llwebsocketmgr.cpp` `WSServer::~WSServer`, `start` | The I/O thread of a server ends by itself when `Server_impl::start()` returns on an exception. `stop()` returns early for a server that is no longer running, so the `std::thread` stayed joinable; destroying it, or assigning a new thread to it on a restart, is `std::terminate`. | Joined in the destructor and in `start()` when the thread has ended. No test: it needs an exception inside websocketpp's accept loop. |

## Leaks

| Where | What went wrong | Fix |
|---|---|---|
| `_httpoperation.h`, `.cpp` `mReplyQueue` | A reply nobody had read when its `HttpRequest` was destroyed leaked: the reply queue holds the finished operation and the operation held the reply queue (a `shared_ptr` cycle). LeakSanitizer reported it from the new tests 28 and 29 (the stop request's reply landed after the last `update()`), through `HttpRequest::HttpRequest`, `HttpReplyQueue::addOp`, `HttpStatus` and `requestStopThread`. | The operation holds the queue weakly; with the `HttpRequest` gone the reply is dropped (nobody could read it). `llcorehttp_test` test 30. An operation the worker answers after that is parked for the main thread (see "Handlers and the worker thread"). |
| `tests/test_refcounted.hpp` test 5 | The test never freed its object (LeakSanitizer). | Deleted through a type with a public destructor. |

## Data races

| Where | What went wrong | Fix |
|---|---|---|
| `_httpoperation.cpp` `getHandle` (found by reading, not reported by TSan) | `mMyHandle` was tested and set with no lock; the requesting thread calls `getHandle()` right after queueing the operation (to return the handle) while the worker may call it too (tracing, the retry and failure log lines, cancel). | The test and the creation are one step under the existing handle-map mutex. `createHandle()` is gone (its only caller). |
| `_httpservice.cpp`, `.h` `sState` (the one race TSan reported in llcorehttp: `isStopped()`) | A plain `volatile` read and written from the consumer thread and by the worker (`STOPPED`). | `std::atomic<EState>`. |

## Wrong results

| Where | What went wrong | Fix |
|---|---|---|
| `_httplibcurl.cpp` `addOp` | When `prepareRequest()` failed (no libcurl handle) or `curl_multi_add_handle()` refused the transfer, the function returned with a `*TODO: Need failure path`: the operation was dropped, its handler never called, and a caller waiting for the reply (a coroutine, a texture or mesh fetch) waited for ever. | `failRequest()`: the status is set (`HE_BAD_ALLOC`, or the multi code), the handle goes back to the cache, and the operation is delivered to the reply queue like any finished request; not retried. No test: it needs a libcurl that fails. |
| `_httpoprequest.cpp` `seekCallback` | The end of the body was refused as "outside": libcurl rewinds an empty body with `SEEK_SET 0` before resending it (a redirect, an authentication round), and 0 is the end of an empty body, so the resend failed with `CURL_SEEKFUNC_CANTSEEK`. | `newPos > size` is the refusal. No test (a protected callback). |
| `_httpoprequest.cpp` `parse_retry_after_header` | `long` narrowed to `int`: 4294967297 became 1. | Clamped to `INT_MAX`; the caller ignores anything over 30 s. |
| `bufferstream.cpp` `seekoff` | The end of the data was clamped to the last byte, and `tellg()` is `seekoff(0, cur)`: after reading everything it moved the cursor back, so the next read returned the last byte a second time. The `cur` cases changed the position before the seek was validated (a failed seek left a wrong cursor), and a negative result wrapped to a huge one. | The end is a position of its own; a seek out of range fails and changes nothing. `test_bufferstream` tests 5 (the expected value of the end was the clamped one) and 9. |
| `bufferstream.cpp` `seekoff` (the `end` case, read and write) | The offset was subtracted from the size (`size - off`) where the standard adds it (`seekg(-1, ios::end)` is the last byte, and a positive offset is past the end). A caller using the standard form got a position past the end, refused. The sums for `cur` and `end` could also overflow `streamoff` for extreme offsets. | `size + off` for `end`; both sums are checked against the `streamoff` limits first and a seek that does not fit fails. `test_bufferstream` test 11 (read and write side). Nothing in the viewer seeks from the end today, so no visible change. |
| `bufferstream.cpp` `overflow` | Wrote the first byte of the `int` argument (the wrong byte on a big-endian machine) and returned `eof` for `eof` (a flush) as if it had failed. | The byte is converted with `to_char_type`; `eof` returns `not_eof`. `test_bufferstream` test 10. |
| `llinventorymodelbackgroundfetch.cpp` `incrFetchFolderCount` | After adding to both counters it tested `mFetchCount < 0` (already clamped by `incrFetchCount`, so never true) and then reset `mFetchFolderCount`: the folder count was never clamped. | Tests `mFetchFolderCount`. Found while reading the handler destructors; newview, not llcorehttp. |
| `_httppolicyglobal.cpp` `operator=` | Did not copy `mSslCtxCallback`. | Copied (the operator has no caller today; the omission was latent). |

## Analyser findings fixed

MSVC `/analyze`: C6246 in `BufferArray::read` and `write` (a local `block_limit` hid the block count: renamed), C6262
in `inflate_reply` (two 16 KiB arrays on the stack, a 33 KB frame on the worker thread: one heap block).

## Handlers and the worker thread

An answer handler must never be destroyed on the HTTP worker thread: the viewer's handlers hold reference-counted
viewer objects (`LLMediaDataClient::Handler` holds a request, which holds an `LLPointer<LLVOVolume>`), whose
non-atomic decrements and destructors (drawables, GL state) belong to the main thread. With the weak reply queue (see
Leaks) a reply whose `HttpRequest` is gone is dropped by the worker, which would have released the operation, and its
handler, there. This is not hypothetical at exit: `LLVOVolume::cleanupClass` (from `cleanupVOClasses`, `llappviewer.cpp`
2258) drops the media data clients while the HTTP thread still runs (`requestStop` is at 2443), so an in-flight
`LLMediaDataClient::Handler` completes into a request that is gone.

The fix is in llcorehttp, so no handler needs a guard (the inventory handlers' `isExiting()` guard of the first
version was reverted):

- `HttpOperation::addAsReply`: when the reply queue is gone, the operation is handed to `HttpService::parkForMainThread`
  instead of being released by the worker. The service keeps a list, pushed to by the worker thread only (every
  operation answers from the worker: `stageFromRequest`, the policy, the transport, `shutdown()`), and empties it in its
  destructor after the worker has been joined, that is on the consumer thread. On any other thread the call just
  releases the object, so nothing else can touch the list.
- The reply queue itself: the worker holds a strong reference to it for a moment while it adds a reply. If the
  `HttpRequest` goes between the worker's `lock()` and the end of that scope, the worker would be the last owner and
  destroy the queue, with the replies, and handlers, in it. A `use_count() == 1` test after `addOp` cannot catch this
  (the count can fall from 2 to 1 after it was read), so the queue is created with a deleter that parks the queue when
  the thread dropping the last reference is the worker.
- At shutdown the worker also released operations it never answered (a no-op, for one; `cancel()` of the base class does
  nothing) when it drained the request queue; those are parked too.

Orphans are kept until the service is destroyed. What accumulates is what the old reference cycle leaked for ever; at
runtime it only arises when an `HttpRequest` is destroyed with operations in flight. By reading the viewer: the per
call `HttpRequest` objects of the coroutine adapters live as long as the coroutine and are destroyed after the reply,
except when a coroutine is abandoned in flight (shutdown mostly); the long-lived ones (`LLAppCoreHttp`, the media data
clients, the inventory and mesh fetchers) are destroyed at exit. So it happens at shutdown, and rarely otherwise; it was
not measured. `llcorehttp_test` test 30 checks that a handler stays alive while its operation is in flight after the
request is deleted, and that every handler is released, on the main thread, by `destroyService()`.

Not handled here: the worker can still release the last reference to an operation that was answered normally, if the
main thread consumed the reply and dropped its reference before the worker dropped its own (the window is the end of
the worker's call chain). That handler would then be destroyed on the worker, as it was before this pass. A complete
fix would park the handler in the operation's destructor and have the main thread empty the list from `update()`; it
is a design change and is left for the owner.

## Removed code

None.

## Fix-it families in part 1

`override` on the operations, the request queue, `HttpThread`, `BufferArray`, `HttpResponse`, the stream buffer and
`LLWebsocketMgr`; `= default` for the trivial destructors, constructors and the `HttpStatus` copy operations (they
copy the one `shared_ptr`); `= delete` for the copy of `BufferArrayStream` (it was declared and never defined); lambdas
instead of `boost::bind` in `HttpThread` and `HttpService`; range `for` loops, `emplace_back`,
`std::ranges::transform`, `starts_with`; handlers and callbacks moved where they are copied once; default member
initialisers (`mReplyRetryAfter`, `HTTPStats::mRequests`).

## Noted, not acted on (for the owner)

- `HttpOptions::setHeadersOnly(true)` also switches TLS peer verification off for that request
  (`setSSLVerifyPeer(false)`). Four viewer call sites use it (`llfloatertos`, `llfloaterurlentry`, `llstartup`,
  `llviewermedia`). Changing it is visible and part of the certificate question the owner scoped out.
- `HttpOpRequest::visitNotifier` reads the transfer statistics from the libcurl handle, which `completeRequest` has
  already recycled (`mCurlHandle` is NULL there), so `HttpResponse::getTransferStats()` is always zero. Nothing in the
  viewer reads it; left alone.
- `HttpPolicyClass`: `PO_PER_HOST_CONNECTION_LIMIT` is clamped to the connection limit when it is set; lowering the
  connection limit afterwards leaves a larger per-host limit.
- The "deleted member function should be public" findings of `modernize-use-equals-delete` (about 30): the copy
  operations are already deleted, privately; moving them to the public section changes no behaviour.
- `bugprone-assignment-in-if-condition` (the `if (! (status = ...))` idiom of `HttpRequest`): intentional, left.

## Analysis

Base run 48884037378: clang-tidy 596, MSVC 3, ASan 1, TSan 16. Run 48889760250 of this part: clang-tidy 513, MSVC 0, ASan 0, TSan 13. The baseline
`.github/analysis/baseline/llcorehttp.json` is the one from the green run of this pull request. What it holds:

- clang-tidy: the style families for part 2 (`use-nullptr`, `use-using`, `use-auto`, `return-braced-init-list`,
  `use-designated-initializers`, `macro-to-enum`, `use-default-member-init`, the rest of `unnecessary-value-param`, ...)
  and the triaged bug-class cases: `assignment-in-if-condition` (the `if (! (status = ...))` idiom, intentional),
  `inc-dec-in-conditions` (`*--rstr` in the trim helpers, evaluated in order), `exception-escape` on two destructors
  that only log, `unhandled-self-assignment` on `HttpStatus` (now `= default`), and a dead store.
- TSan: the remaining reports are all in llcommon, reached from llcorehttp's tests: the `LLSD` object counters
  (`sLLSDNetObjects` and `sLLSDAllocationCount`, plain ints incremented by every `LLSD` constructor and destructor, in
  `HttpStatus::Details`), `totalTime()`'s static timer info, and `LLMutex::isSelfLocked()`. They are real; they are left for the llcommon follow-up.
  The set varied between runs on the same code (13 and 15 reports), so a count baseline could not hold them:
  `.github/analysis/suppressions/llcorehttp-tsan.txt` suppresses those four llcommon variables and functions, with the
  reason beside each entry, and is to be removed when llcommon is fixed. The entries are narrow on purpose: races on
  LLSD's reference counts (`Impl::mUseCount`) are not suppressed and stay visible. The one race in llcorehttp (`HttpService::isStopped()`) is fixed.
