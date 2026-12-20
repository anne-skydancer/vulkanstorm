<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Offline teleport replay

The reviewed revision is `92069b8d51010b6441818f9390fb641ab8267590`. The stock
test reported `llteleportcore_test: all checks passed`. Both independent replays
also reproduced the failures below with GCC 13.2 on Windows. **A zero exit
means the evidence was reproduced. It does not qualify the branch for integration.**

| Sequence | Result |
| --- | --- |
| Disable source A, then destination B while moving | Forced disconnect. With a duplicate `TeleportFinish` between disables, the core instead requested rollback to disabled A. |
| Disable A, then receive `TeleportFailed` | Returned to idle without forcing disconnect. A moving timeout forced disconnect. The separate retirement predicate deferred ordinary cleanup and allowed an unbounded flush. |
| Receive `AgentMovementComplete` while moving | Ignored a wrong live handle, disconnected for a missing target, and committed a matching handle whose host and instance had changed. |
| Repeat messages after a successful arrival | A duplicate arrival became a login or crossing. In a separate replay, repeating finish returned to `Moving`. |
| Outfit becomes ready, user chooses *Teleport anyway*, or forced wait expires | All three stayed held through a poll at simulated time 3,600 seconds. Zero sends. Both overrides remained pending. Cancellation cleared both holds and maturity-only completion sent once. |

The gate replay uses the actual attachment-manager callbacks, agent delegation,
controller gate evaluation and resumption, and the main tick through `mCore.tick`.
The controller polls `isGateHolding()` while `holdTeleport()` consumes readiness
or override. After each stuck case, explicitly rechecking the manager and calling
resume twice produced exactly one send. This isolates the release path. The
fixture simulates time, attachment readiness, RLVa, settings, UI and dispatch.
It measures core decisions and requested sends. It cannot establish network
frequency, a live crash or renderer performance.

## Reproduction

Run [run.py](run.py) with Python 3 from any directory. It needs Git, the pinned
commit locally, and `g++` on PATH or an equivalent compiler selected by `CXX`.
It reads immutable blobs via `work/teleport-redesign` or the shared repository
if that worktree is absent. It never switches branches, fetches, or launches
the viewer. The fixtures use C++17 syntax. Gemini's headers require C++20 mode.

Each run prints its directory under `.fixture-tmp/m01/teleport-review/`.
The generated `evidence.json` records source hashes, compiler, flags and
observations. The extracted fragments and binaries stay there. Later branch
changes do not alter this baseline. A corrected revision needs its own
expectations and a review of the extraction ranges before comparison.
