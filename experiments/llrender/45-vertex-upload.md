<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# 45. Keep vertex uploads independent of draw bindings

[LLVertexBuffer](../../indra/llrender/llvertexbuffer.cpp) is still on the
live path for viewer geometry. Its Windows and Linux partial uploads already
used `glNamedBufferSubData` when available. The flush also bound each changing
destination to a draw target and rewrote the cached draw names. In particular,
binding an index buffer replaced the element binding on the current VAO.

## What changed

* With a named destination and GL 4.5 or later, the flush leaves both draw
  targets, the active VAO and the cached draw names alone. Windows also checks
  the named entry point. The M5 4.6 context takes this route.
* The target-based fallback temporarily borrows `GL_ARRAY_BUFFER` for either
  stream and restores it after the transfer. Updating the cached draw name
  during an upload caused the non-VAO `setBuffer` path to skip attribute
  pointer setup. The proof reproduced the previous vertex stream surviving
  a draw switch under a simulated 4.4 cap. With VAOs and an unavailable
  named entry point, the fallback queries the actual array binding because
  `glBindVertexBuffers` leaves it independent of the vertex streams.
  The named path has no binding queries. Fallback transfers can cost a bind
  and restore per disjoint range.
* Mapping checks at most `TYPE_MAX` recent regions for adjacent or overlapping
  bytes. A sorted pass merges the complete union at flush. This bounds the
  insertion scan for many disconnected edits while keeping sequential face
  writes compact. Previously, a late edit joining two recorded ranges could
  cause their overlap to be uploaded twice. Each covered byte now goes once
  per flush, in chunks of at most 64 KiB. Gaps remain untouched because
  direct setters can leave older bytes in the CPU copy.

`setBuffer` still binds for the draw. The M5 alpha recorder reads those
draw names after setup. Fresh pool allocation still binds for storage,
and Apple's whole-buffer branch is unchanged. The change adds no fence,
worker, persistent state or shader variant. It changes no material, pose,
caster selection or shadow filter. Rigged CPU mirror coverage continues to
use the actual sorted uploads.

## Regression proof

From the repository root on Windows with the viewer GL headers available,
run `python -B experiments/llrender/proof/vertex_upload.py`. The
[runner](proof/vertex_upload.py) extracts the checkout's mapping, flush,
direct setters, revision tracking, `setBuffer` and `setupVertexBuffer`.
The [fixture](proof/vertex_upload.cpp) supplies the allocation, an active
VAO and a shader attribute mask. It checks every GPU byte against a separate
expected image and compares the recorded calls with a byte-level dirty mask.
It also queries the real vertex stream and element bindings after draw setup.

MSVC and MinGW C++17 both passed on a hidden NVIDIA 621.47 GL 4.6 core
debug context. The fixture recorded 477 named writes with zero upload
target binds, 12 fallback writes and zero GL debug errors. The adjacent
stream case made 32,768 edits to three float4 streams and U16 indices.
The 448 KiB union took seven writes. Other cases included a direct-write
gap, zero counts, overlapping edits, 4,000 deterministic scattered edits,
an implicit then explicit flush, missing dispatch, an older advertised cap,
U32 direct indices and rigged revision invalidation.

These are controlled transfer and binding checks. Both fallback cases ran
on the same 4.6 driver. Older hardware, other vendors, Linux, Apple, in-world
visuals and frame time remain unqualified by this test.
