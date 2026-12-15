<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llmessage: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llmessage` on release-clean 78efe727e8e, 2026-12-13. Sources: a read
of the code that decodes what the network sends (the template message reader and builder paths in `message.cpp` and
`lltemplatemessagereader.cpp`, the zero-code expansion and the packet receive path, `lldatapacker.cpp`, the circuit and
acknowledgement code in `llcircuit.cpp`, the transfer and xfer managers and their targets, the asset storage download
path, `llcorehttputil.cpp`, the particle and name-value parsers, the SOCKS handshake in `llproxy.cpp`), a skim of the
rest, and the first analysis run (no baseline existed). Every case is Linden Lab or Firestorm code unless it says
otherwise. Earlier hotfixes had already hardened the terrain and wind layer decoders (`patch_code.cpp` with the
`isOverrun()` checks and the 16-patch-size check in `LLVLManager::unpackData`), the particle blend factors, the packet
ring and the high-priority queue, so the read concentrated on what they left.

As the owner decided on 2026-12-03, these fixes stay on release-clean: they are not hotfixed onto the shipping lines,
and the clean code is tested in world once, when the whole pass is done.

"Test n" is a test of the `llmessage_safety` integration test (`indra/llmessage/tests/llmessage_safety_test.cpp`)
unless another file is named. The tests keep each buffer that stands for received data in its own heap allocation of
exactly the received size, so the ASan job reports a read past its end. Fixes that need a live message system (the xfer
manager's packet handler, the transfer manager's message handlers) or a failing peer (the SOCKS proxy) have no test;
they are read-checked and compiled by every CI build. What each test needs to fail on the old code is named in its row: a sanitizer cannot see an uninitialised read, so the tests for those poison the stack first (best effort: the compiler decides where a local lives). Test 2 fails on the old code only in a build where UBSan's alignment check is fatal, and test 9 only under LeakSanitizer. Test 1 on the old code fails first on the null `gMessageSystem` of the reader used on its own (the logging of the over-read), before it reaches the over-read: it tests the fix with the logging made safe, so the ASan job is what shows the over-read.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| `lltemplatemessagereader.cpp` `decodeData` | The length of a variable-size field (1, 2 or 4 bytes in the packet) was checked to fit, but the data it announces was not: the field was copied from the receive buffer for as many bytes as the sender wrote, 65535 for a 2-byte length and up to 4 GiB for a 4-byte one (a negative `S32` size for the copy). The receive buffer is 8 KiB, so this is a read of the heap past the packet, into the message data the viewer then hands to its handlers. Every incoming UDP message goes through this function. | A field that announces more bytes than the packet holds is treated like a field that runs off the end of the packet (the existing case): logged, empty. The fixed-size fields after it already defaulted to zeros. Test 1 (a field that claims 5000 bytes in a 12-byte packet), test 2 (the same message with a length that fits is still read whole). |
| `lldispatcher.cpp` `LLDispatcher::unpackMessage` | The parameter buffer holds `MAX_STRING - 1` = 254 bytes. `getBinaryData` copies no more than that, but the code then read `buf[size - 1]` and built a `std::string(buf, size)` with the full size, up to about 1200 bytes: a read of the stack past the buffer, into the parameter list the handler gets (`GenericMessage`, `EstateOwnerMessage` and the other dispatched messages). | The size is cut to what was copied. Read-checked only (the function reads a live message). |
| `llgenericstreamingmessage.cpp` `unpack` | The size was a `U32` taken from `getSizeFast`, which is negative when the block is missing (a 4 GiB string), and a payload longer than the 7 KiB stack buffer was copied cut but assigned at full length (a stack read, up to about 1 KiB). | A missing or empty block gives an empty string; a longer payload is cut to the buffer. Read-checked only. |
| `llxfermanager.cpp` `processReceiveData` | A first xfer packet (`mPacketNum == 0`) carries the xfer size in its first 4 bytes. With fewer than 4 bytes of data the code read the size from the stack and passed a negative payload length (`fdata_size - 4`) to `receiveData`, a `memcpy` with a negative size. A negative xfer size was also stored. | Both end the xfer with `LL_ERR_EOF` (abort message, removed from the list, next pending download started). Read-checked only. |
| `lltransfermanager.cpp` `processTransferInfo`, `processTransferPacket` | When a delayed packet is played back, its data was copied only `if (size < sizeof(tmp_data))`. The packets accepted off the wire may be exactly `MAX_PACKET_DATA_SIZE` = 2048, so a packet of the largest size skipped the copy and the data callback was handed 2048 bytes of uninitialised stack as the asset data. | `<=`. A packet that cannot be copied is not reachable (a delayed packet is stored only with a size checked against `MAX_PACKET_DATA_SIZE` and with its data): the code asserts and ends the transfer instead of passing stack bytes on. The same two places are in both handlers ("a lame cut and paste", the comment says), both fixed. The check for a duplicate packet under `_DEBUG` in `addDelayedPacket` is removed: the replacement above makes it impossible. Read-checked only. |
| `lldatapacker.cpp` `LLDataPackerBinaryBuffer::unpackString` | `strlen()` on the current position: a string with no terminator inside the buffer was read past the end of the data. This unpacker reads particle system data, extra parameters and animation files. | The terminator must be inside the buffer (`memchr`), otherwise the call fails and reads nothing. Test 4. |
| `lldatapacker.h` `verifyLength` (binary and text buffers) | `pos > size - n` is true for no `n` below zero: a negative size passed as "room enough". The sizes come from counts in the data (`unpackBinaryDataFixed`). | A negative size fails. Test 5 tests the binary packer, the one the unpack readers use. `LLDataPackerAsciiBuffer::verifyLength` is used only by `packUUID`: the same fix, no test. |
| `lldatapacker.cpp` `LLDataPackerAsciiBuffer::unpackBinaryData`, `unpackBinaryDataFixed` | The count is text in the data. The hex bytes were read at `line + 11 + 3 * i` for as many bytes as it announced (up to the caller's buffer, which can be much larger than the 512-byte copy of the line on the stack), past the end of the line copy and of the stack frame, and a failed `sscanf` stored an uninitialised value. | A helper reads only the bytes the line holds and fails when it is short (`out_size` is then 0), in `LLDataPackerAsciiBuffer` and in `LLDataPackerAsciiFile (class since deleted in PR A)` (both `unpackBinaryData` and `unpackBinaryDataFixed`). A negative count (`-000000001`) was accepted and returned as the size; it now fails with `out_size` 0. Test 6 (buffer packer only; the file packer has the same code and is read-checked). |
| `lldatapacker.cpp` `LLDataPackerAsciiBuffer::getValueStr` | After the last line the cursor moved one past the terminating NUL, and the next read started there: past the end of the text. | No data left is a failed read. Test 7. |
| `lldatapacker.cpp` text buffer number readers | `sscanf` into a local that stays unset when the text is not a number: `in_val`, `r`, `g`, `b`, `a` were stored uninitialised (6 and 2 places in `LLDataPackerAsciiBuffer` and `LLDataPackerAsciiFile (class since deleted in PR A)`), and `unpackUUID` (both classes) passed an unset `tmp_str` to `LLUUID::set` when the line held no word. | The locals start at 0 and `tmp_str` is empty (a blank line is the null id). Test 8 poisons the stack before each read, so it fails on the old code when the compiler puts the local where the poison is; it is a best-effort test. |
| `llnamevalue.cpp` `LLNameValue(const char*)` | Five scratch buffers were `static` and shared by every caller on every thread. A line with no word left (empty or white space) left the previous call's word in them and the cursor moved by its length: past the end of the new text. The rest of the text was copied into a 2048-byte buffer with no bound (the callers pass one line of an object update, at most 2 KiB, so this was not reachable, but the text is the sender's). A VEC3 value that could not be read used uninitialised floats. | Locals, a bounded copy, the floats start at 0. `llnamevalue_test` test 16. |
| `lltemplatemessagereader.cpp` `getData` | The value is copied into the caller's buffer with a typed store for 2, 4 and 8 bytes. `getString` passes a `char` array that has no alignment: undefined behaviour (UBSan `alignment`). | `memcpy`. Test 2 reads a 4-byte field into a buffer at an odd address. |
| `lltemplatemessagereader.cpp` `decodeTemplate` | The message number is read from `buffer + 6` for any `buffer_size > 0`: a packet that ends inside the 6-byte header read stale bytes of the receive buffer. (`checkMessages` only passes packets of 7 bytes or more, except after a failed zero-code expansion, which PR B drops; the event-queue path, `lltemplatemessagedispatcher.cpp` 57, passes any size of 1 or more.) | The size must cover the header. Test 3. |
| `llxfermanager.cpp` `verify_cache_filename` | `isalnum(char)` with a byte above 0x7F is undefined (and asserts in MSVC's debug runtime). The filter decides which cache files a simulator may ask the viewer to send. | Called with an `unsigned char`. Read-checked only. |
| `llproxy.cpp` `tcp_blocking_handshake` | One `apr_socket_recv` per reply. TCP can deliver a reply in parts, and the check for a short reply compared the wrong way round (`expected < received`, never true), so a short reply was accepted and the rest of the reply structure was stack bytes: `socks_auth_response.method`, `connect_reply.reply` (granted = 0) and the UDP port were then random. | Reads until the whole reply is in, within one deadline of 100 ms for the whole reply (the old bound of one read), so a proxy that sends a byte at a time cannot hold the thread longer; a close or a timeout is an error. A short error reply now ends as `SOCKS_CONNECT_ERROR` after the deadline, where the old code took the stack bytes of the rest as the answer (it could end as `SOCKS_UDP_FWD_NOT_GRANTED`). Read-checked only (needs a proxy that splits its replies). |

## Leaks

| Where | What went wrong | Fix |
|---|---|---|
| `lltransfermanager.cpp` `LLTransferTarget::addDelayedPacket` | `mDelayedPacketMap[packet_id] = tpp` replaced a packet that was already there without deleting it. The packet id is the sender's, so a repeated id leaked the earlier packet; the limit of 100 delayed packets also refused a repeat that needed no room. | The old packet is deleted; a repeat is always accepted. Test 9 (the leak sanitizer reports the old behaviour). |
| `llcorehttputil.cpp` `postFileAndSuspend` | `new U8[fileSize]` / `delete[]` around a stream write that can throw `bad_alloc`; a negative `getSize()` was passed to `new[]`. | A `std::vector`, size clamped at 0, and the read and write only for a size above 0. |

## Wrong results

| Where | What went wrong | Fix |
|---|---|---|
| `llxfer_vfile.cpp` `LLXfer_VFile::flush`, `processEOF` | The result of `LLFileSystem::write` was dropped. A cache volume that is full (or any failed write) lost the data silently: the transfer went on, `processEOF` renamed the partial temp file into place and the callback got a success with a truncated asset. | `flush` returns `LL_ERR_CANNOT_OPEN_FILE` when the write fails (`processReceiveData` already aborts the xfer on it), and `processEOF` does not rename, and reports the error, when the last flush failed. Test 10 (a cache directory that is not there). |
| `llxfer_file.cpp` `LLXfer_File::flush` | A short `fwrite` was only logged and `fclose` was not checked, so `processEOF` renamed a truncated temp file and reported success. | A short write or a failed close returns `LL_ERR_CANNOT_OPEN_FILE` (the buffer and the file pointer are still reset); `processEOF` then reports the error and does not rename. Read-checked only (needs a full disk). |

## Large stack frames (MSVC `/analyze`)

`LLAssetStorage::legacyGetDataCallback` copied through a 64 KiB array on the stack (C6262): a vector. The
`std::vector<U8>` is one allocation per call.

## Uninitialised values

The first values of `LLThrottleGroup::unpackThrottle` (`temp_throttle`, clamped and stored whatever the unpack did) and
`LLPartSysData::isNullPS` (`crc`, tested for 0) were unset when the block was too short to hold them. Both start at 0
(a short particle block is then a null system, which it is).

## Removed code

None.

## Noted, not acted on (for the owner)

- The zero-code expansion overflow and the server-side handlers registered in the viewer were noted here; they are
  PR B (below).
- **`LLCircuitData::ackReliablePacket`** calls the packet's callback before it removes the packet; a callback that
  disables the circuit (`LLTransferManager::reliablePacketCallback` aborts a transfer, which does not) would free the
  circuit data under the loop in `process_packet_ack`. No such callback exists today.
- The terrain, wind and cloud decoders rely on `LLVLManager::unpackData` having checked that the patch size is 16
  before `decode_patch` writes `patch_size * patch_size` values into the caller's array (see the API notes).

## API notes

The cleanup keeps every interface as it is (`doc/clean/plan.md`, "API notes, then an API phase"). These are interfaces
whose shape causes a bug or a risk: what the interface is, the risk, the callers. They are the list for the API phase.

1. **`getBinaryData(block, var, data, size, blocknum, max_size)`: "size" is a precondition that crashes, "max_size" cuts
   silently.**
   - Interface: `size` is the size the caller expects; a different size is `LL_ERRS` (a crash of the viewer), unless the
     caller passes 0. `max_size` cuts the copy and logs a warning; the call does not say how much it copied, so the
     caller must clamp its own size.
   - Risk: a variable-size field read with a fixed `size` is a remote crash when the sender sends another length. The
     cut copy has no return value: `LLDispatcher::unpackMessage` and `LLGenericStreamingMessage::unpack` both used the
     full size after a cut (fixed above). `getSize` returns a negative error code in an `S32` that two callers took as a
     `U32`.
   - Callers: 31 in `newview` (most check `getSize` first: `llhudeffect*.cpp`, `llviewerobject.cpp` 1437, 1566, 1653, 1691,
     `llviewerparcelmgr.cpp` 1833, 1939, 1996, `llviewertexturelist.cpp` 1688, 1761, `llviewermessage.cpp` 584, 2546; for the newview
     pass: confirm each against the message template, in particular the ones that pass a size from a variable field), and in the library `lldispatcher.cpp`,
     `llgenericstreamingmessage.cpp`, `llpartdata.cpp`, `lltransfermanager.cpp`, `llxfermanager.cpp`.
2. **Names are pointers.**
   - Interface: block and variable names are compared as pointers into `LLMessageStringTable` (the `_PREHASH_` constants),
     and a repeated block is found at `name + blocknum` (pointer arithmetic as a key).
   - Risk: a name that is not canonical (a `std::string::c_str()`) is "Block not in message", which is `LL_ERRS` in `getData`;
     a block number is added to a pointer, so a negative or large number from the wire addresses another name.
   - Callers: every message reader in the viewer.
3. **`decode_patch(LLBitPack&, S32*)` has no capacity and uses globals.**
   - Interface: the number of values written is `gPatchSize * gPatchSize` from the group header of the packet; `gPatchSize`
     and `gWordBits` are globals set by `decode_patch_group_header` and `decode_patch_header`.
   - Risk: the caller must have checked the patch size against its array (`LLVLManager::unpackData` does, since the
     hotfix); two decoders on two threads would share the globals.
   - Callers: `LLSurface::decompressDCTPatch`, `LLWind::decompress` (`llsurface.cpp`, `llwind.cpp`; started from `llvlmanager.cpp`).
4. **`LLDataPackerAsciiBuffer` reads with `sscanf` from a text that must be NUL-terminated, and one line is cut at 511
   characters.**
   - Interface: the constructor takes a `char*` and a size; `getValueStr` copies a line into a 512-byte array.
   - Risk: a buffer that is not terminated inside its size is read past the end by `sscanf` (the bounds check now stops
     the cursor, not the scan); binary data longer than about 165 bytes per line cannot be read back.
   - Callers: `llgesturemgr.cpp` 1206, `llpreviewgesture.cpp` 889 and 1093, `fsfloaterimport.cpp`, `fsfloaterexport.cpp`
     (`llgesturemgr.cpp` 1206, `llpreviewgesture.cpp` 889 and `fsfloaterexport.cpp` pass `size + 1` or `file_length + 1`;
     `llpreviewgesture.cpp` 1093 and the three `fsfloaterimport.cpp` calls pass their buffer's own size. Whether each text
     ends inside its buffer is for the newview pass.)
5. **`LLDataPackerBinaryBuffer::mWriteEnabled` means "has a buffer".**
   - Interface: `verifyLength` checks the buffer only when `mWriteEnabled`, which `reset()` sets to `mCurBufferp != NULL`.
   - Risk: a packer built with no buffer (a counting pass) does no bounds check and the unpackers dereference the null
     pointer; the name says the opposite of what it gates.
   - Callers: `LLPartSysData`, `LLTransferManager`, `LLKeyframeMotion` and the other users of the binary packer.
6. **`zeroCodeExpand(U8** data, S32* data_size)` reported an error as a size.** Done in PR B: it returns -1 for an
   expansion that does not fit, and `checkMessages` drops the packet and goes on with the next one.
   - Interface now: 0 = not zero-coded, the received size = expanded, -1 = does not fit (`*data`, `*data_size` unused).
   - Callers: `LLMessageSystem::checkMessages` only.

## Notes for newview and for part 2

For the newview pass:

- The 31 `getBinaryData` calls of API note 1.
- `LLViewerObject::setNameValueList` (`llviewerobject.cpp` 778) and `addNVPair` (4638) are the only callers of
  `LLNameValue(const char*)`: the text is cut at 2047 bytes now; the list is parsed one line per call.

For part 2 (style): the library still has `NULL`, `typedef`, `strcpy`/`sprintf`/`sscanf` in the legacy packers (the
`/*Flawfinder: ignore*/` comments), C-style casts of the message buffer, and the `LLMsgVarData` copy-and-delete scheme
(`LLMsgBlkData::~LLMsgBlkData` deletes each variable's data explicitly because the copy constructor copies the pointer).
The server-side handlers of the Noted list are candidates for the dead-code pass, to be proven unreachable by name first.

## Part 2: style

Part 2 follows `doc/clean/plan.md`: one `(style)` commit per clang-tidy family, each made by the clang-tidy fix-it and
applied only where the Linux analysis run reports the finding (the fix-its were generated with an MSVC-flag compile of
the library and filtered to the Linux findings, so no Windows-only line is edited). The codegen job proved all twelve
`(style)` commits identical in the compiled configuration (Linux, GCC, `LL_RELEASE_FOR_DOWNLOAD`, 73 objects).

Applied, with the clang-tidy count before and after (1749 after part 1, 645 after part 2):

| family | before | after | commit |
|---|---|---|---|
| `modernize-use-nullptr` | 329 | 3 | e0392268010 |
| `modernize-use-using` | 142 | 0 | 61b21db5aa4 |
| `modernize-use-auto` | 258 | 23 | 3b290de558b |
| `modernize-return-braced-init-list` | 18 | 2 | 3d43a340361 |
| `modernize-redundant-void-arg` | 14 | 0 | 27e1995ba4a, 835a3f31787 (six `( )` that the fix-it left with a space) |
| `modernize-use-bool-literals` | 6 | 0 | a9bd435aa2f |
| `modernize-raw-string-literal` | 4 | 0 | 7809558a190 |
| `modernize-use-override` | 397 | 0 | 3428a5727f9 |
| `modernize-use-default-member-init` | 120 | 113 | 16da1bceda8, 70f350159bf |
| `modernize-use-equals-default` | 66 | 67 | 84787ab1f59 (see below) |

The findings left in the nullptr, auto and braced-init-list families (3, 23 and 2) are in code the fix-it run did not
fix: a second fix-it pass over the tree produced edits only inside Windows macro expansions (a broken `nullptrptr`),
which were discarded. They stay for a hand pass.

How the numbers moved where they did not simply fall:

- `modernize-use-default-member-init`: the use-nullptr commit turned `m(NULL)` into `m(nullptr)` in constructor
  initialiser lists, and the check now saw 36 more members it could give a default member initialiser (120 -> 156). Those
  36 are fixed in 16da1bceda8 (the replacement is `{nullptr}`; the whitespace the fix-it leaves is cleaned by hand), and
  70f350159bf drops the two copy-constructor initialisers of `LLXORCipher` that this made redundant. What remained (113) was
  the original findings, done in part 1b.
- `modernize-use-equals-default` 66 -> 67: three constructors that the default member initialisers left empty are
  `= default` now (84787ab1f59), and the fourth, `LLHTTPPipe::Response` in `lliohttpserver.cpp`, is flagged but left as it
  is. `= default` makes `new Response()` value-initialise, which zero-fills the object first; the codegen check showed
  `LLHTTPPipe::Response::create()` compiling differently, so a comment records why (8698005be8f). Done in part 1b:
  `Response` is `= default` and `create()` writes `new Response`, so construction is as before, with no zero-fill.
- `modernize-macro-to-enum` 4 -> 46: all 42 new findings are in `llproxy.h`, which this pull request does not touch.
  The check drops a candidate macro when a top-level declaration's source range covers it. `llproxy.cpp` had
  `LLProxy* LLProxy::sProxyInstance = NULL;`, a declaration that ends in a macro expansion, and the range of such a
  declaration swallows every header macro of the translation unit. The use-nullptr commit removed the expansion, so 42
  real findings that were hidden appeared (a five-line repro: a header with `#define A 1` and a `.cpp` with
  `int *p = NULL;` gives 0 findings, with `= nullptr;` gives 3). They were fixed in part 1b with the rest of the family, and
  `doc/clean/analysis.md` notes that the counts can move like this with no real change.

Untagged commits: the proxy exchange timeout in `llproxy.cpp` (the 100000 microseconds of `setBlocking()` and of the
reply deadline) is one named constant `PROXY_EXCHANGE_TIMEOUT_US` (e3485517417), the second copy of the "gMessageSystem
is not set in a reader used on its own" comment in `lltemplatemessagereader.cpp` points at the first, two comments in
`llproxy.cpp` name the constant instead of "100 ms" (e10d03a77e6), and the `Response` comment above (that comment is gone in part 1b).

Skipped, and why:

- Part 1 (#649) landed without the fix-it families. `modernize-use-override` is in this pull request. The families that
  can change code or need a read went to a separate "part 1b" pull request (#658, done: see "Part 1b" below):
  `performance-unnecessary-value-param` (97), `modernize-use-equals-default` (67), `modernize-loop-convert` (36),
  `modernize-avoid-bind` (35), `modernize-use-ranges` (24), `modernize-pass-by-value` (10), the rest of
  `modernize-use-default-member-init` (113) and `modernize-macro-to-enum` (46).
- `modernize-use-starts-ends-with`, `performance-faster-string-find`: they change the compiled code.
- `modernize-use-designated-initializers`: no fix-it.
- `modernize-deprecated-headers` (2, `errno.h`): the check offers no fix-it here.
- Findings that sit only in other libraries' headers: not edited.

Left for the API and dead-code pass, as part 1 recorded: the `LLMsgVarData` copy-and-delete ownership scheme, the
`strcpy`/`sprintf`/`sscanf` calls of the legacy packers (the `/*Flawfinder: ignore*/` comments) and the C-style casts of
the message buffer, and the server-side handlers of the Noted list. They change behaviour or ownership.

## Part 1b: the fix-it families that can change code

Part 1b (`clean/llmessage-fixits`, on release-clean 67014350cc4, 2026-12-14) applies the eight families the first
bullet of "Skipped, and why" left for it, one untagged commit per family, each read line by line. Every site was fixed;
none was skipped. The fix-its were generated with an MSVC-flag compile of the library (clang-cl), filtered to the
Linux findings, and the result was checked by a compile of every translation unit and by the Analysis CI. clang-tidy
counts go from 645 to 212 (MSVC `/analyze` 60 to 57; ASan, UBSan, LSan and TSan stay at 0).

| family | findings | fixed | notes |
|---|---|---|---|
| `performance-unnecessary-value-param` | 97 | 97 | Read-only parameters are `const&`; the last use of a by-value parameter that is passed on is a `std::move`. A move into a function that had just become `const&` would copy anyway, so those parameters became `const&` in turn (`LLAvatarNameCache::get`, `LLMessageSystem::dispatchTemplate`). `LLCoprocedureManager::enqueueCoprocedure` (and the pool's) is a sink: it takes the procedure by value and moves it at every hop into the queued entry, so the function and its captures are moved, never copied. Test stubs (`lltrustedmessageservice_test.cpp`, `llurlentry_stub.cpp`) follow. No virtual function or function-pointer signature was touched. |
| `modernize-use-equals-default` | 67 | 67 | `LLHTTPPipe::Response` is `= default` on purpose, and `create()` and `LLSimpleResponse::create()` write `new Response` / `new LLSimpleResponse` (no parentheses), so construction stays default-initialisation with no zero-fill; the comment that kept `Response` out is gone. Out-of-line destructors whose body held only explanatory comments keep those comments in the defaulted declaration; commented-out debug lines are dropped. Eight more constructors, emptied by the default-member-init commit, and two destructors that the trivially-destructible check names (`LLSegment`, `LLPartSysCompressedPacket`) are defaulted in their classes. |
| `modernize-loop-convert` | 36 | 36 | No body inserts into or erases from the container it walks (a range-for caches `end()`), none uses the position. |
| `modernize-avoid-bind` | 35 | 35 | `boost::bind` drops arguments the callee does not take: the `CoProcedure_t` (adapter, `LLUUID`) and `completionCallback_t` (`LLSD`) lambdas accept and ignore them (the fix-it produced lambdas that did not compile). `bind` copies its arguments when it is made: the coprocedure pool's lambda captures a copy of `mPendingCoprocs`, which the destructor resets, instead of reading the member when it runs. The permission invokers and reliable-packet callbacks were written by hand. |
| `modernize-use-ranges` | 24 | 24 | By hand (the fix-it left broken argument lists). `std::ranges::remove` returns a subrange, so the erase idiom takes its `begin()`. |
| `modernize-pass-by-value` | 10 | 10 | 4 fell out of the value-param commit, 6 are new. |
| `modernize-use-default-member-init` | 113 | 113 | The init lists were rebuilt by script (the fix-it leaves their punctuation behind) and read. `LLMessageTemplate`'s was edited by hand. The check also showed a redundant `mPadLen` initialiser in `LLXORCipher`'s copy constructor, now gone. `LLPartData`'s glow and blend members, which no constructor set (and which the member-init check named), start at the packet defaults: glow 0, and blend source `LL_PART_BF_SOURCE_ALPHA` and dest `LL_PART_BF_ONE_MINUS_SOURCE_ALPHA`, the pair `unpack` and `LLPartSysData` use and `hasBlendFunc()` treats as no blend (test 3 in `llpartdata_test.cpp` checks it). |
| `modernize-macro-to-enum` | 46 | 46 | 34 macros (32 in `llproxy.h`, 2 in `net.h`; 46 findings: one per macro and one per group) are `constexpr S32`, not enums: they keep the macros' type (`int`), and `NET_BUFFER_SIZE + SOCKS_HEADER_SIZE` between two enum types is deprecated in C++20. `MAXHOSTNAMELEN` stays a macro (it is the platform's if it has one). |

Not tested: the reliable-packet callback lambda in `message.cpp` runs only inside `sendUntrustedSimulatorMessageCoro`
(an HTTP request on a coroutine with a simulator capability), and the `completionCallback_t` log lambdas in
`llcorehttputil.cpp` run only from an `HttpCoroutineAdapter` request's completion. Neither runs without the HTTP stack
and a coroutine scheduler, which the library's test harnesses do not have, so a test would not fit in about 60 lines.

Also: the proxy reply deadline comment in `llproxy.cpp` says what it means, and the 142-character doc line is rewrapped.

Not done, as before: `modernize-use-starts-ends-with` and `performance-faster-string-find` (they change the compiled
code), `modernize-use-designated-initializers` (no fix-it), `modernize-deprecated-headers` (no fix-it), the 3
`use-nullptr`, 20 `use-auto` and 2 `return-braced-init-list` findings in code the fix-it does not reach.

How the numbers moved: 645 - 97 - 67 - 36 - 35 - 24 - 10 - 113 - 46 = 217 (the families' own findings, 428), and the Analysis run counts 212 because five other findings in the same lines went away with the rewrites. The 8
constructors and 2 destructors the changes exposed were fixed in the same pull request, so no finding is new.
The `use-auto` count falls by 3 (23 to 20) because three loops it named became range-for loops.

## PR A: ownership of the message data, and the legacy packers' C string calls

PR A (`clean/llmessage-ownership-packers`, on release-clean e913549aa35) changes no behaviour: the wire bytes and the
text the packers write and read are the same. The commits, in order: `ac3d4a18d68` the tests and golden files, shown to pass on
the unchanged code (built on a clean checkout of that commit: 3 wire tests, 6 golden tests); `0a9b3689a93` the code;
`c61babb1d17` the counting packer (see below); `545190e1e2a` the lowered baseline; then the audit fixes (exact counting
packer, copy-before-delete in `LLNameValue`, runtime-independent probes, more tests) and their baseline update.

### Item 1: `LLMsgVarData` owns its bytes

Fence. `mData` was a bare `U8*`, copied shallowly and freed by `LLMsgBlkData::~LLMsgBlkData` through `deleteData()`
(the comment: "copy constructor just copies the mData pointer, so only delete mData explicitly"). The scheme is in the
2007 Linden import (svn merge 59163:61099, release-candidate); the likely reason: the variables live in a vector-like container
(`LLIndexedVector`, a `std::vector` wrapper) that copies its elements when it grows, so a deleting destructor
would have freed the bytes twice. Nothing in the viewer or in this repository relies on two copies sharing bytes. The
simulator's use of the same header is not in this repository and cannot be checked from here; it only links to
`getData()`, whose signature is unchanged.

Every copy and assignment site was read:

- `LLMsgBlkData::addVariable`: `mMemberVarData[name] = tmp` copies an empty variable (no data yet).
- `LLIndexedVector::operator[]`: `push_back(Type())` and the vector's growth move or copy the elements; with a vector
  member the move keeps the buffer, a copy owns a new one.
- Readers (`LLTemplateMessageReader`, `LLSDMessageReader`) and builders (`buildBlock`, `copyFromMessageData`,
  the LLSD builder) take `const LLMsgVarData&` or references into the container and only `memcpy` out of `getData()`;
  `copyFromMessageData` goes through `addData`, which copies the bytes.
- The test helper `addValue` in `llsdmessagebuilder_tut.cpp` assigns a variable that holds data into the container: with
  the old scheme both shared the bytes (freed once, by the block); now the container's copy owns its own.

Changed: `mData` is a `std::vector<U8>`; `deleteData()`, the destructors and the delete loop are gone; `addData` resizes
and fills the vector. `getData()` returns `nullptr` while the vector is empty (as the bare pointer did; `buildBlock`
tests for it), and `addData` with size 0 still leaves what was there. Differences in a case that is not a valid call: a
negative size throws `std::length_error` where `new U8[-n]` threw `std::bad_array_new_length`; the old code leaked the
bytes of a variable that `addVariable` overwrote (now freed).

Tests (`tests/llmessage_wire_test.cpp`, integration test `llmessage_wire`): the bytes of a built message (fixed
fields of every width, variable fields of 1 and 2 length bytes, an empty field, a 300 byte string, a multiple block),
written by the unchanged code and compared byte for byte; the same message with every field set twice (a longer value
replaced by a shorter one); a message copied with `copyFromMessageData` and built after the original is gone. Test 4
(a copy owns its bytes) crashes on the old code, as the shared pointer predicts, and is added with the code change.

### Item 2: the legacy packers' C string calls

Fence. The brief counted about 33 `sprintf` in `lldatapacker.cpp`: they are all `snprintf` already (earlier cleanup
work), with the same formats; floats are `%f` and stay so. What is left:

- `sscanf` (14 in `LLDataPackerAsciiBuffer`, 6 in `LLNameValue`). Strings already have widths (`%63s`, `%511s %511[^\n]`,
  `%2047s`, which match `DP_BUFSIZE` and `NV_BUFFER_LEN`, see the `*NOTE` above `DP_BUFSIZE`). The numeric readers are
  lenient on purpose: they leave the target as it was when a field cannot be read (the callers start at 0), and the
  unpack succeeds. `std::from_chars` does not accept the same input (no leading white space, no `+`, no `inf`/`nan` or hex
  floats, no partly read line such as `1.5 2.5` for four floats), so none was replaced. The return value is now kept in
  a `[[maybe_unused]]` local, which is what MSVC C6031 asks for, with a comment saying why it is not acted on.
- `strcpy`/`strncpy` in `llnamevalue.cpp` copy into buffers sized from the same `strlen`, or into zero-filled local
  buffers: they became `memcpy` of the known length (one helper, `duplicateString`) and `snprintf` of the two defaults.
- `if (strcmp(keyword, name))` is `!= 0`.

`LLDataPackerAsciiFile` was deleted with its helper `convertF32ToString` (a global that only it used). Proof, by name,
over the whole repository (all file types, newview, settings, XUI, LEAP, tests): the only mentions are the class, its
implementation, and `indra/test/lldatapacker_tut.cpp`, which is not in `indra/test/CMakeLists.txt` and is not built;
its four tests of the class (11 to 14) went with it. The class is from the 2007 import (a writer of text assets to a
`FILE*` or stream for Linden's tools); this repository has no user, and it had its own copy of every bug the buffer
packer was fixed for.

Tests (`tests/llpacker_golden_test.cpp`, integration test `llpacker_golden`, files in `tests/golden/`, written by the
unchanged code): the text of every field type with and without names, the counting packer and buffers of 8 to 400
bytes (where the writing stops), the values read back, about 60 odd or hostile lines read as each of 15 types (the lines the
C runtimes read differently, such as numbers that do not fit or hex numbers, are left out so that the files are the same
on every platform), and the name-value parser and printer for about 30 lines plus the setters and the assignment.

Counting packer fixed; no product caller (the one deliberate behaviour change of PR A). `LLDataPackerAsciiBuffer()` with
no buffer is meant to count the bytes a pack would take. Its pack functions applied the truncation clamp
(`getBufferSize() - getCurrentSize()`, which is -1 with no buffer) in every mode, so each field set the advance to -1 and
stepped a null pointer back (UBSan: "applying non-zero offset ... to null pointer", `packString` and `writeIndentedName`).
Before the fix every count read `size=0` (not 1: the null pointer went back and `getCurrentSize()` read 0) and `packUUID`
returned false in counting mode (`uuid=0`, now 1). The clamp now applies only to a packer that writes, and the packer
advances through `advance()`, which moves a counter (`mCountedSize`, reset by `reset()`, `freeBuffer()` and
`assignBuffer()`) when there is no buffer; `getCurrentSize()` reads the pointer or the counter. The counts are exact now:
the counting branches of `packBinaryData` (was 10 + 1 + size, the writer emits 11 + 3 * size + 1), `packBinaryDataFixed`
(2 * size + 1, the writer 3 * size + 1) and `packUUID` (64 + 1, the writer 36 + 1) were wrong, and the other fields are
measured with `snprintf(nullptr, 0, ...)`, so the shared static `DUMMY_BUFFER` is gone. The count is 1048 with names and 884
without, equal to the writer's size (test 3 checks it). Only the two count sections of the golden file changed. Callers:
only `llpacker_golden_test.cpp` and `llmessage_safety_test.cpp`; nothing in the viewer constructs the counting packer.

`LLNameValue::operator=`, `setString` and `setAsset` deleted the string before copying from it, so assigning a pair to
itself or `setString(getString())` read freed memory (`bugprone-unhandled-self-assignment`). They copy first now (test 7).
The probe lines that two C runtimes could read differently (negative numbers read as unsigned, `1e400`) were dropped from
`ascii_buffer_probe.txt`, so that the golden files stay the same on every platform.

Noted, not changed: `LLNameValue(name, type, class)` leaves the value pointer null, and printing such an object
dereferences it. Nothing outside the tests calls it (`llviewerobject.cpp` uses the one-argument form).

## PR B: simulator requests the viewer answered, and the zero-code overflow

PR B (`clean/llmessage-server-msgs`, on release-clean dddf02338fe) changes behaviour on purpose, in three places. The
owner's condition for each: find out why the code is there before changing it, and write down whether it is still needed.
Tests are in `tests/llmessage_server_test.cpp` (integration test `llmessage_server`). They were committed first, and
passed on the unchanged code (Analysis run for that commit, see "Analysis" below); the tests of the new behaviour came
with the code.

### Item 1: a simulator can have the viewer send any cached asset by UUID

Fence. `RequestXfer` with a `VFileID` is handled by `LLXferManager::processFileRequest`. The branch, the filename branch
and `expectFileForTransfer` (the one-use list of files a simulator may take, `DEV-21775` in the comment) all come in the
2007 Linden server merge (`095aca3eaea`, "Branch_1-24-Server"). They were written for the simulator and the viewer
alike, and the filename branch was restricted for security at once; the `VFileID` branch never was.

What uses it today. The viewer uploads an asset through `LLViewerAssetStorage::storeAssetData(tid, ...)`: it writes the
asset into the cache under `asset_id = tid.makeAssetID(secure session id)`, queues an `LLAssetRequest(asset_id, type)` in
`mPendingUploads`, and sends `AssetUploadRequest` (the data inside it if it is under 1,100 bytes, else empty). For a bigger
asset the simulator answers with `RequestXfer` whose `VFileID` is that id and `VFileType` the type; `LLXfer_VFile` then
reads the cache file `LLFileSystem(VFileID, type)`. That file name has no other form, so the simulator can only name the
asset by `asset_id`. The branch is needed, for exactly the uploads in `mPendingUploads`. Nothing else in the viewer
asks for or expects a `VFileID` request: `LLXferManager::processFileRequest` is the only place that makes an
`LLXfer_VFile` to send, and it is reached only from this message. What the simulator sends is not in this repository; the
fence rests on the viewer's own cache naming, and the in-world check below tests it.

Change. `processFileRequest` asks `validateVFileForUpload(asset_id, type)`, which is true while
`LLAssetStorage::isUploadPending(type, asset_id)` is: the upload is in `mPendingUploads`. There is no second set to keep
in step: the queue is the registry. An entry leaves it where the upload ends: `processUploadComplete` ->
`_callUploadCallbacks` (completion and failure), `deletePendingRequest` (a dropped request), and `_cleanupRequests(true)`
(the circuit is gone, shutdown). Uploads are exempt from the timeout of `_cleanupRequests(false)` ("EXCEPT for upload
timeouts"), so an upload that never completes stays in the queue as it did before; this change adds no entry and no state.
A request for an asset that is not in flight, for another type of an asset that is, or with no asset storage is
refused like an unexpected file name: a `SECURITY: Unapproved vfile` warning, and an `AbortXfer` (`LL_ERR_FILE_NOT_FOUND`) to the simulator, so that a wrongly refused upload ends with an error instead of waiting for ever (uploads have no timeout). Threads: `storeAssetData` and
the message handlers both run on the main thread (every caller listed below is UI or the message loop).

Tests: `validateVFileForUpload` for a queued, another id, another type, null id, completed, failed, deleted and aborted
upload (test 9); `processFileRequest` with a `VFileID` request that is no upload is refused and queues nothing, for three
asset types and for the right id with another type, and allowed for the upload itself (test 10; a subclass of `LLXferManager` counts the validator calls and the xfers made). The accepted request makes an `LLXfer_VFile` whose send fails here (no cache file), so the test sees it as one xfer made and removed. Which tests fail on the old code: none of tests 6-10 was run on it. The old code has no `validateVFileForUpload`, so tests 9 and 10 do not compile on it; tests 6-8 (oversize packets) were written for the new behaviour and not run on the old code. Only tests 1-5 were run on the unchanged code (5/5).

Which viewer actions still use the UDP xfer upload (those call `storeAssetData`; the upload by capability does not):

| Caller | When | Takes the xfer path when |
|---|---|---|
| `LLViewerWearable::saveNewAsset` (`llwearablelist.cpp` `createNewWearable`, `createCopy`; from `llagentwearables.cpp`, `llappearancemgr.cpp`) | creating a new clothing item or body part, saving an edited wearable, copying one | the wearable text is over 1,100 bytes, which is usual (about 80 parameters). The capability code in this function is commented out: this is the only path. |
| `LLViewerTexLayerSetBuffer` (`llviewertexlayer.cpp` 712) | a baked texture upload | `UploadBakedTexOld` is TRUE (debug setting, default FALSE), or the capability failed twice. A baked texture is always over 1,100 bytes. |
| `LLFloaterAuction::onClickStartAuction` | land auction snapshot (two uploads, TGA and J2C) | always; not offered to a normal account |
| `LLPreviewNotecard`, `LLPreviewGesture` | save | only without the agent-inventory capability |
| `upload_new_resource`, `FSFloaterImport`, `LLFloaterReporter::uploadImage` | upload from a file; import; an abuse report | only without `NewFileAgentInventory`, a capability URL, `SendUserReport` |

I cannot tell from this repository whether Second Life simulators still take `AssetUploadRequest` for these: the
wearable and baked-texture paths are the ones the viewer has no other way to do, so they are the likeliest to be live.
The owner's in-world check (from a CI build) also covers login, teleport and region crossing. For the xfer path: **edit and save a wearable** (Avatar > Appearance > Edit outfit, change a shirt colour, Save, or create a
new item). The log then has `starting vfile transfer: <id>,<type> to <simulator>` (from `processFileRequest`, "Xfer"
tag) and no `SECURITY: Unapproved vfile`. If the line is absent and the wearable saved, the simulator took the data in the
first packet and the xfer branch was not exercised; then set `UploadBakedTexOld` to TRUE and change outfit (a baked
texture is always big enough for an xfer). If neither makes the line appear, no upload today uses this path, and the
branch is dead on current simulators: say so, and the dead-code pass can remove it.

### Item 2: the zero-code expansion overflow

Fence. `zeroCodeExpand` is Linden code from the 2007 import (`420b91db294`). It expands into `mEncodedRecvBuffer`
(8,192 bytes, `NET_BUFFER_SIZE`) and checked the room "past reasonable size" at three places: on overflow it reset the
output pointer (so as not to write past the buffer), warned, called the exception callback
`MX_WROTE_PAST_BUFFER_SIZE`, and went on (the first two checks stop the expansion with the size so far, the third did
not). Its caller, `checkMessages`, loops while `!valid_packet && receive_size > 0`, where `receive_size` is now that
partial size. Findings:

- The "garbage message" is real: after the third check the output was the zeros of a reset buffer, the remaining packet
  expanded on top of them, and the size was not zero. A template that starts with message number 0 (high frequency) would
  have read it as a message (the test queues exactly that, `ZcTrap`).
- The first two checks end the loop for the frame with packets still queued.
- A one-byte write past the end: the check before a write allowed `outptr` to be the end of the buffer for the first
  write after a zero byte, and the second zero of a run was written before its own check. Every write is now checked first.
- **The viewer used to disconnect on the callback.** `llstartup.cpp` sets `invalid_message_callback` for
  `MX_WROTE_PAST_BUFFER_SIZE` (and for `MX_PACKET_TOO_SHORT`, `MX_UNREGISTERED_MESSAGE`): it calls
  `LLAppViewer::badNetworkHandler()`, which dumps the packet to the log, sets purge-cache-on-exit, shows "mangled network
  data", disconnects and writes a minidump. So an oversize zero-coded packet ended the session, and the earlier note here
  ("a sender can cost a frame, not more") was wrong. **Owner decision: an oversize packet is dropped with a warning and
  nothing else.** Reason: the expansion runs before the circuit check (`findCircuit`), so any UDP source that can reach
  the viewer's port could end the session with one datagram; it does not depend on the message template; one bad UDP
  datagram is dropped like other invalid packets. PR B therefore removes the `callExceptionFunc(MX_WROTE_PAST_BUFFER_SIZE)`
  call from the overflow path of `zeroCodeExpand`. The enum value, the registration in `llstartup.cpp` and
  `badNetworkHandler` are left for the dead-code pass. Test 8 registers a callback and checks it is never called.

Change. `zeroCodeExpand` returns -1 for an expansion that does not fit (nothing of it is used), and `checkMessages`
drops that packet and goes on with the next queued one: no partial or garbage size, no message of zeros. The warning is
logged with `LL_WARNS_ONCE`: the first time, then the 10th, 50th and every 100th, so a sender cannot flood the log (the text is constant, so the table of texts does not grow). The room is exact: the old checks left 255
bytes of the buffer unused after a token of zeros, an expansion that fills the buffer is now read. The documentation
comment of the zero-code format in `message.h` said `0 N` stands for N+1 zeros; the code reads and writes N zeros (the
encoder in `lltemplatemessagebuilder.cpp` writes `0 N` for N from 1 to 255), and the comment is corrected.

Tests: a zero-coded packet is read (test 1), a run over 255 zeros (2), the order of zero-coded and plain packets (3);
after the code change an oversize packet is not a message (6), is skipped by the call that reads the valid packet queued
behind it (7), and the other two places the expansion can run out (a token near the end of the buffer, and the wrap token
`0 0 N`) skip too (8).

### Item 3: server messages registered in the viewer

Nothing is removed. A warning (`LL_WARNS_ONCE`, constant text per message type: the first time, then the 10th, 50th and every 100th; the sender is in a debug-level line, because `LL_WARNS_ONCE` keeps every distinct text and a spoofed source address would grow its table) is logged when one of them fires, for the dead-code pass.

| Message | Registered at | Viewer role | Evidence |
|---|---|---|---|
| `AddCircuitCode` (`processAddCircuitCode`) | `start_messaging_system`, `message.cpp` | none: template says "sim->sim", Trusted | no sender or receiver in `newview`; the only reader of `mCircuitCodes` is `processUseCircuitCode`. The viewer enables its simulator circuits as trusted (`llstartup.cpp`, `llviewermessage.cpp`, `llworld.cpp`), so a simulator can add a code. |
| `UseCircuitCode` (`processUseCircuitCode`) | same | the viewer sends it (`llstartup.cpp` 2497, `llviewermessage.cpp` 3788, `llworld.cpp` 1647); it never receives it | template "viewer->sim"; without an earlier `AddCircuitCode` the handler logs "received without AddCircuitCode" and stops. `checkMessages` lets it in from an unknown host (`message.cpp`, "UseCircuitCode can be a valid, off-circuit packet"). |
| `TransferRequest` (`LLTransferManager::processTransferRequest`) | `LLTransferManager::init`, `lltransfermanager.cpp` | the viewer sends it (`LLTransferTargetChannel::requestTransfer`, `lltransfermanager.cpp` 1013, for UDP asset fetches) as a client; the handler is the source side | no code in the viewer waits for one; a received one reads an asset from the viewer's cache for the asset types a fetch is allowed for |

Verdict for the three: dead in the viewer by what is in this repository (no code relies on receiving them), reason
for the registration known (they are the server half of the 2007 protocol in a library shared with the simulator); whether
a simulator ever sends one to a viewer is not shown by any code here, so the warning decides.

### Other things found, not changed

- `remove_prefix` in `llxfermanager.cpp` compares the 5 characters of "data/" with `std::equal` against a file name that can
  be shorter (a simulator's name of 1 to 4 characters with `FilePath` 0): a read past the end of the string (inside the
  string's own storage for a short name, so it does not fault). Not part of this PR.
- `llviewerassetstorage.cpp`: a "Probable corruption" path was seen while reading the upload code; not touched.
- `mPendingUploads` can hold duplicate entries for the same id and type; `isUploadPending` only asks whether one exists.
- The sender of a dropped or refused message is not checked against the circuit (the xfer request itself, `NotTrusted`, is accepted from the circuit's host only through `checkMessages`).
- No counters of dropped packets: only the rate-limited warning.
- The test fixture's UDP socket is bound to an OS-assigned port on all interfaces: the `LLMessageSystem` constructor takes only a port, so loopback binding is not possible.

## Analysis

The baseline `.github/analysis/baseline/llmessage.json` comes from Analysis CI run 49213846007 on commit 18c1b071efc. Its counts are clang-tidy 212, MSVC 57, ASan 0 and TSan 0 (nothing for the two sanitizers), so later changes can only lower them. Earlier counts in this pass (clang-tidy 1749 after part 1, 645 after part 2) are style and modernisation findings, not bugs. No TSan suppressions are needed.

PR A lowered the baseline from Analysis run 49288165572: clang-tidy 212 to 206, MSVC 57 to 22 (ASan, TSan 0).
After the audit fixes: clang-tidy 204 (the `NonNullParamChecker` and `NewDelete` entries of `llnamevalue.cpp` are gone), MSVC 22. Follow-up after the merge: `LLNameValue::operator=` and `LLDataPackerBinaryBuffer::operator=` return early on `this == &a` (the binary buffer's self-assignment was a `memcpy` onto itself, undefined), so the two `bugprone-unhandled-self-assignment` entries are gone.

PR B (Analysis run 49603723537 on `9f649835209`): clang-tidy 202 to 201 (86 to 85 baseline entries: the
`clang-analyzer-core.CallAndMessage` entry of `message.cpp` is gone with the old overflow path), MSVC 22, ASan 0, TSan 0;
the baseline file is lowered to the report's `baseline-llmessage.json`. The first run of the new test found one new
finding in the library: `LLTemplateMessageReader::getData` passed the null data pointer of an empty variable field
(the file name of a `VFileID` request is empty) to `memcpy` with size 0 (UBSan, "null pointer passed as argument 2");
fixed with a size test, in the same PR. Test counts from the log: `llmessage_server` 10 of 10 (ASan, UBSan, LSan job and
TSan job). The first five were run on the code as it was before the change (Analysis run 49596860015, commit
`af18145e2c8`): 5 of 5. The test count on the other `llmessage` groups did not change.
