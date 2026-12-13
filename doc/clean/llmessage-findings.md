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
they are read-checked and compiled by every CI build.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| `lltemplatemessagereader.cpp` `decodeData` | The length of a variable-size field (1, 2 or 4 bytes in the packet) was checked to fit, but the data it announces was not: the field was copied from the receive buffer for as many bytes as the sender wrote, 65535 for a 2-byte length and up to 4 GiB for a 4-byte one (a negative `S32` size for the copy). The receive buffer is 8 KiB, so this is a read of the heap past the packet, into the message data the viewer then hands to its handlers. Every incoming UDP message goes through this function. | A field that announces more bytes than the packet holds is treated like a field that runs off the end of the packet (the existing case): logged, empty. The fixed-size fields after it already defaulted to zeros. Test 1 (a field that claims 5000 bytes in a 12-byte packet), test 2 (the same message with a length that fits is still read whole). |
| `lldispatcher.cpp` `LLDispatcher::unpackMessage` | The parameter buffer holds `MAX_STRING - 1` = 254 bytes. `getBinaryData` copies no more than that, but the code then read `buf[size - 1]` and built a `std::string(buf, size)` with the full size, up to about 1200 bytes: a read of the stack past the buffer, into the parameter list the handler gets (`GenericMessage`, `EstateOwnerMessage` and the other dispatched messages). | The size is cut to what was copied. Read-checked only (the function reads a live message). |
| `llgenericstreamingmessage.cpp` `unpack` | The size was a `U32` taken from `getSizeFast`, which is negative when the block is missing (a 4 GiB string), and a payload longer than the 7 KiB stack buffer was copied cut but assigned at full length (a stack read, up to about 1 KiB). | A missing or empty block gives an empty string; a longer payload is cut to the buffer. Read-checked only. |
| `llxfermanager.cpp` `processReceiveData` | A first xfer packet (`mPacketNum == 0`) carries the xfer size in its first 4 bytes. With fewer than 4 bytes of data the code read the size from the stack and passed a negative payload length (`fdata_size - 4`) to `receiveData`, a `memcpy` with a negative size. A negative xfer size was also stored. | Both end the xfer with `LL_ERR_EOF` (abort message, removed from the list, next pending download started). Read-checked only. |
| `lltransfermanager.cpp` `processTransferInfo`, `processTransferPacket` | When a delayed packet is played back, its data was copied only `if (size < sizeof(tmp_data))`. The packets accepted off the wire may be exactly `MAX_PACKET_DATA_SIZE` = 2048, so a packet of the largest size skipped the copy and the data callback was handed 2048 bytes of uninitialised stack as the asset data. | `<=`, and a packet that cannot be copied is passed as size 0. The same two lines are in both handlers ("a lame cut and paste", the comment says), both fixed. Read-checked only. |
| `lldatapacker.cpp` `LLDataPackerBinaryBuffer::unpackString` | `strlen()` on the current position: a string with no terminator inside the buffer was read past the end of the data. This unpacker reads particle system data, extra parameters and animation files. | The terminator must be inside the buffer (`memchr`), otherwise the call fails and reads nothing. Test 4. |
| `lldatapacker.h` `verifyLength` (binary and text buffers) | `pos > size - n` is true for no `n` below zero: a negative size passed as "room enough". The sizes come from counts in the data (`unpackBinaryDataFixed`). | A negative size fails. Test 5. |
| `lldatapacker.cpp` `LLDataPackerAsciiBuffer::unpackBinaryData`, `unpackBinaryDataFixed` | The count is text in the data. The hex bytes were read at `line + 11 + 3 * i` for as many bytes as it announced (up to the caller's buffer, which can be much larger than the 512-byte copy of the line on the stack), past the end of the line copy and of the stack frame, and a failed `sscanf` stored an uninitialised value. | A helper reads only the bytes the line holds and fails when it is short (`out_size` is then 0). Test 6. |
| `lldatapacker.cpp` `LLDataPackerAsciiBuffer::getValueStr` | After the last line the cursor moved one past the terminating NUL, and the next read started there: past the end of the text. | No data left is a failed read. Test 7. |
| `lldatapacker.cpp` text buffer number readers | `sscanf` into a local that stays unset when the text is not a number: `in_val`, `r`, `g`, `b`, `a` were stored uninitialised (6 and 2 places in `LLDataPackerAsciiBuffer` and `LLDataPackerAsciiFile`). | The locals start at 0. Test 8. |
| `llnamevalue.cpp` `LLNameValue(const char*)` | Five scratch buffers were `static` and shared by every caller on every thread. A line with no word left (empty or white space) left the previous call's word in them and the cursor moved by its length: past the end of the new text. The rest of the text was copied into a 2048-byte buffer with no bound (the callers pass one line of an object update, at most 2 KiB, so this was not reachable, but the text is the sender's). A VEC3 value that could not be read used uninitialised floats. | Locals, a bounded copy, the floats start at 0. `llnamevalue_test` test 16. |
| `lltemplatemessagereader.cpp` `getData` | The value is copied into the caller's buffer with a typed store for 2, 4 and 8 bytes. `getString` passes a `char` array that has no alignment: undefined behaviour (UBSan `alignment`). | `memcpy`. Test 2 reads a 4-byte field into a buffer at an odd address. |
| `lltemplatemessagereader.cpp` `decodeTemplate` | The message number is read from `buffer + 6` for any `buffer_size > 0`: a packet that ends inside the 6-byte header read stale bytes of the receive buffer. (`checkMessages` only passes packets of 7 bytes or more, except after a failed zero-code expansion, see the notes.) | The size must cover the header. Test 3. |
| `llxfermanager.cpp` `verify_cache_filename` | `isalnum(char)` with a byte above 0x7F is undefined (and asserts in MSVC's debug runtime). The filter decides which cache files a simulator may ask the viewer to send. | Called with an `unsigned char`. Read-checked only. |
| `llproxy.cpp` `tcp_blocking_handshake` | One `apr_socket_recv` per reply. TCP can deliver a reply in parts, and the check for a short reply compared the wrong way round (`expected < received`, never true), so a short reply was accepted and the rest of the reply structure was stack bytes: `socks_auth_response.method`, `connect_reply.reply` (granted = 0) and the UDP port were then random. | Reads until the whole reply is in; a close or a timeout is an error. Read-checked only (needs a proxy that splits its replies). |
| `llproxy.cpp` `proxyHandshake` | A user name or password longer than 255 bytes was sent with its length cut to one byte (RFC 1929) and its full text after it: the server read the request wrongly. | Refused with `SOCKS_AUTH_FAIL`. Read-checked only. |

## Leaks

| Where | What went wrong | Fix |
|---|---|---|
| `lltransfermanager.cpp` `LLTransferTarget::addDelayedPacket` | `mDelayedPacketMap[packet_id] = tpp` replaced a packet that was already there without deleting it. The packet id is the sender's, so a repeated id leaked the earlier packet; the limit of 100 delayed packets also refused a repeat that needed no room. | The old packet is deleted; a repeat is always accepted. Test 9 (the leak sanitizer reports the old behaviour). |
| `llcorehttputil.cpp` `postFileAndSuspend` | `new U8[fileSize]` / `delete[]` around a stream write that can throw `bad_alloc`; a negative `getSize()` was passed to `new[]`. | A `std::vector`, size clamped at 0. |

## Wrong results

| Where | What went wrong | Fix |
|---|---|---|
| `llxfer_vfile.cpp` `LLXfer_VFile::flush`, `processEOF` | The result of `LLFileSystem::write` was dropped. A cache volume that is full (or any failed write) lost the data silently: the transfer went on, `processEOF` renamed the partial temp file into place and the callback got a success with a truncated asset. | `flush` returns `LL_ERR_CANNOT_OPEN_FILE` when the write fails (`processReceiveData` already aborts the xfer on it), and `processEOF` does not rename, and reports the error, when the last flush failed. Read-checked only (needs a failing file system). |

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
  for the dead-code pass (settings, LEAP and handlers by name).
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
     (all pass a buffer of `size + 1`).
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
- The SOCKS credentials come from preferences (`LLProxy::setAuthPassword`): the 255-byte limit is checked only in the
  handshake, a preferences check would say so at entry.

For part 2 (style): the library still has `NULL`, `typedef`, `strcpy`/`sprintf`/`sscanf` in the legacy packers (the
`/*Flawfinder: ignore*/` comments), C-style casts of the message buffer, and the `LLMsgVarData` copy-and-delete scheme
(`LLMsgBlkData::~LLMsgBlkData` deletes each variable's data explicitly because the copy constructor copies the pointer).
The server-side handlers of the Noted list are candidates for the dead-code pass, to be proven unreachable by name first.

## Analysis

The Analysis CI ran on this branch (run on the pull request, commit 36324c7): AddressSanitizer, UBSan and LeakSanitizer found nothing (0) and ThreadSanitizer found nothing (0), with all test binaries of the library running (the new `llmessage_safety` group and the LLNameValue test 16 included). clang-tidy reports 1749 findings and MSVC /analyze 62; these are style and modernisation findings for part 2 and are not bugs found here. The baseline `.github/analysis/baseline/llmessage.json` holds those counts (nothing for the two sanitizers), so later changes can only lower them. No TSan suppressions are needed.
