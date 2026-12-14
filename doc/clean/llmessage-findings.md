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
| `lltemplatemessagereader.cpp` `decodeTemplate` | The message number is read from `buffer + 6` for any `buffer_size > 0`: a packet that ends inside the 6-byte header read stale bytes of the receive buffer. (`checkMessages` only passes packets of 7 bytes or more, except after a failed zero-code expansion, see the notes; the event-queue path, `lltemplatemessagedispatcher.cpp` 57, passes any size of 1 or more.) | The size must cover the header. Test 3. |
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

- **Zero-code expansion overflow ends the receive loop.** `zeroCodeExpand` writes `mEncodedRecvBuffer` and, on an overflow,
  resets the output pointer and reports the size as the (small) number of bytes written so far. `checkMessages` loops
  `while (!valid_packet && receive_size > 0)` and `receive_size` is that size: a zero-coded packet whose expansion does not
  fit ends the loop for this frame with packets still queued (they are read the next frame), and the third overflow check
  continues with the output pointer reset to the start and produces a message of garbage. A sender can cost a frame, not
  more. The interface (a size where 0 means "no more packets") is in the API notes.
- **Server-side handlers are registered in the viewer.** The library registers them for every process:
  `UseCircuitCode` and `AddCircuitCode` (`message.cpp` 2842-2844), `TransferRequest` (`lltransfermanager.cpp` 84) and
  `RequestXfer` (`llxfermanager.cpp` 353). So a simulator can send the viewer a `TransferRequest` for an asset (the
  `LLTransferSourceAsset` source reads it from the viewer's cache by id) or a `RequestXfer` for a cache file of the
  pattern `verify_cache_filename` allows, and the viewer answers. This is the protocol of the old servers, not a defect
  of the code read here, but it is more than a viewer needs; whether the viewer needs any of them is for the owner and
  for the dead-code pass (settings, LEAP and handlers by name). The audit of this pull request rated it real but low:
  `AddCircuitCode` is a trusted message, `TransferRequest` is limited to the asset types a fetch is allowed for, and
  `RequestXfer` with a `VFileID` is not limited by that allow-list: a simulator can have the viewer send any cached
  asset by UUID, whatever its type. The VFileID branch is needed by `storeAssetData` uploads. The fix, for the dead-code
  and API pass and not made here, is to restrict the VFileID branch to the UUIDs of uploads in flight, as
  `expectFileForTransfer` does for files.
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
6. **`zeroCodeExpand(U8** data, S32* data_size)` reports an error as a size.**
   - Interface: returns the compressed size, writes the expanded size through `data_size`; an overflow resets the output pointer.
   - Risk: `checkMessages` reads that size as the loop condition ("0 = no more packets", see Noted); it cannot tell the
     difference between a bad packet and an empty queue.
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

## Analysis

The baseline `.github/analysis/baseline/llmessage.json` comes from Analysis CI run 49213846007 on commit 18c1b071efc. Its counts are clang-tidy 212, MSVC 57, ASan 0 and TSan 0 (nothing for the two sanitizers), so later changes can only lower them. Earlier counts in this pass (clang-tidy 1749 after part 1, 645 after part 2) are style and modernisation findings, not bugs. No TSan suppressions are needed.

PR A lowered the baseline from Analysis run 49288165572: clang-tidy 212 to 206, MSVC 57 to 22 (ASan, TSan 0).
After the audit fixes: clang-tidy 204 (the `NonNullParamChecker` and `NewDelete` entries of `llnamevalue.cpp` are gone), MSVC 22. Follow-up after the merge: `LLNameValue::operator=` and `LLDataPackerBinaryBuffer::operator=` return early on `this == &a` (the binary buffer's self-assignment was a `memcpy` onto itself, undefined), so the two `bugprone-unhandled-self-assignment` entries are gone.
