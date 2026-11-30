<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llmath: root causes of the analysis findings (part 1: bugs and safety)

Analysis run 46263263731 on `clean/llmath` (release-clean 715e8abaf1c, neo-j2k static), artifacts
`analysis-triage-llmath`, `analysis-clang-tidy`, `analysis-msvc`, `analysis-asan`, `analysis-tsan`. The run found
clang-tidy 724, MSVC `/analyze` 78, ASan/UBSan/LSan 2 and TSan 2 (both are the same failing test). Read and checked
against the code on 2026-11-29. Every case is Linden Lab code that is also in upstream Firestorm and Linden Lab's
viewer, unless it says otherwise. This is the first of the two pull requests of `doc/clean/plan.md` ("Two pull requests
per subsystem"): the defect fixes, the sanitizer and analyser findings and the fix-it families that can change
behaviour. The style families (use-auto, use-using, use-nullptr, return-braced-init-list, type-traits,
redundant-void-arg, concat-nested-namespaces, use-designated-initializers, use-bool-literals, deprecated-headers) are the
second pull request and are not touched here.

Behaviour is identical except for the proven bugs below and these three consequences of them: (1) `is_approx_equal`
for F32 now says x and -x are different (callers checked: `lltexlayer.cpp` and the llmath tests compare same-sign values);
(2) `equals3`/`equals4` are true when a difference is exactly equal to the tolerance; (3) `LLSettingsBase::Validator::
verifyFloatRange` now clamps out-of-range sky/water values it used to let through (owner decision, confirmed 2026-11-30 on corrected facts: keep this; an in-world check of a sky with out-of-range values follows after the PR lands; see below). No interface of llmath
changed. One caller outside llmath was edited: `verifyFloatRange` in `llinventory/llsettingsbase.cpp`.

## Sanitizers and failing tests

| What | Root cause | Verdict and fix |
|---|---|---|
| `LLVolumeUnpack` test 7 fails ("extents min kept"), ASan and TSan jobs | The test compares the extents with `LLVector4a::equals3(v, 0.f)`; `equals3` and `equals4` tested `\|difference\| < tolerance`, so two identical vectors were never equal at tolerance 0. Normal CI never runs llmath's tests, so only the analysis saw it. | **Real bug (library, not the test).** `<=` (`_mm_cmple_ps`). Every other caller passes a positive tolerance; only a difference exactly equal to it changes. The test passes unchanged. |
| UBSan: reference binding to null pointer, `LLVolumeFace::cacheOptimize` (5 reports, `llvolume.cpp:5808-5811`) | `&data.p[0]`, `&data.n[0]`, `&data.t[0]`, `&data.tc[0]` (and `&remap[0]` in `remap()`) on a `std::vector` that is empty when the face has no vertices. | **Real UB, harmless today.** `data()` (defined for an empty vector); `&remap[0]` in `remap()` the same. |

## Defects found by the tools and by reading

| Where | Tool | Verdict and fix |
|---|---|---|
| `llsphere.cpp` `LLSphere::collapse` | read | **Real bug.** `sphere_list.erase(it++)` on a `std::vector` leaves the post-incremented iterator dangling (undefined; it works only while the vector does not reallocate). Continues from the iterator `erase` returns. Test `mathmisc` 13. |
| `llmath.h` `is_approx_equal(F32/F64)`, `is_zero` | read | **Real bugs.** Bit patterns read through `(U32&)x` (strict aliasing; `std::bit_cast` now). The F32 version took `std::abs` of the bit difference: undefined for the most negative value, which is the difference of `x` and `-x`, so `is_approx_equal(1.f, -1.f)` was true. The F64 version cut the 64-bit difference to 32 bits, so doubles 2^32 steps apart compared equal. The signed difference is checked against the range and `x == y` is accepted first (+0 and -0 stay equal, as they were). Tests `mathmisc` 12. **One caller changes visibly:** `LLSettingsBase::Validator::verifyFloatRange` (`llsettingsbase.cpp`, used for the range checks in `llsettingssky.cpp` and the water settings) called the F64 `is_approx_equal(clampedval, real)`; with the 32-bit cut, out-of-range values whose bit patterns agree in the low 32 bits (6.0 against 0..5, 1.5 against 1.0, 100 against 50) counted as in range and were not clamped. It now compares `clampedval == real` (`llclamp` returns the value unchanged when in range), so verifyFloatRange now clamps out-of-range sky/water values it used to let through. Test `inventorymisc` 24. The same F64 `is_approx_equal` fix ("discarding upper 32 bits") is in Firestorm master as 64968f9d361 (2026-11-04) and was merged into the `develop` branch of Linden Lab's viewer as PR #6602 on 2026-11-02. It is not in Linden Lab's `main` or in the release current on 2026-11-30 (26.4), which still let these values through. Which values: a round number (whole, half, quarter) always passed the old compare, other values mostly did not (with a maximum of 5: 20 of 100 tenths, 12 of 100 hundredths). Owner decision: first taken on 2026-11-29 on incorrect statements, put back to the owner with the facts above and confirmed on 2026-11-30: the clamping stays and the validator's ranges stay unchanged; an in-world check of a sky with out-of-range values follows after the PR lands. The `m3math` test 12 (`orthogonalize`), skipped upstream as "fails depending on architecture ... is_approx_equal", is re-enabled, with a corrected tolerance. An earlier version of this document said it passed in the ASan and TSan jobs; that was wrong: the jobs logged `[m3math_h, 12] fail` and stayed green only because the baseline held the failure. Cause: `orthogonalize` is correct (the expected values are the exact result, checked in extended precision), but the F32 step `y - x * (x . y)` cancels, and `y[1]` comes out 0.448265553 against the exact 0.448265452, 3 ulps off; `is_approx_equal` accepts 1 ulp. The same F32 arithmetic gives the same bits at -O0, -O2 and with FMA, so it is a property of the single-precision algorithm, not of the platform or of this PR (the `is_approx_equal` change does not matter: the old version also rejected 3 ulps). The test now compares with an absolute tolerance of 1e-6. |
| `llmath.h` `LL_FAST_EXP` | read | **Real race and UB.** The macro wrote a file-static union shared by every caller in the translation unit and read the member it had not written. It is `ll_fast_exp()`, built from locals with `std::bit_cast`, bit for bit the same result; the macro name stays (`v3color.h`, `lllegacyatmospherics`, `llxyvector`). Test `mathmisc` 14. |
| `llquaternion.cpp` `lerp(F32, const LLQuaternion&)` | read | **Real bug.** `w = t * (q.z - 1) + 1`; it is `q.w` (t = 1 must give q). Three expected values of `llquaternion` test 8 had been computed from the wrong formula and are corrected; no caller in `indra/` uses the two-argument `lerp` or `nlerp(t, q)`. |
| `llquaternion.cpp` `slerp(F32, const LLQuaternion&)` | read | **Real bug (edge case).** For q = (0,0,0,-1), a valid unit quaternion, `sqrt(1 - c*c)` is 0 and the result was NaN. Returns the identity, the same rotation. |
| `nd/ndoctreelog.cpp` `checkOctreeLog` | read | **Real bugs.** (1) When the log file could not be opened the stream was deleted and the pointer kept, so the next `doOctreeLog()` wrote to a deleted object. (2) The check-then-`new` of the global stream was unsynchronised and octree insert/remove can log from two threads, so a stream could leak and writes interleave; a failed open was retried on every call. The stream is now created once under a mutex (which also covers every write), a failed open is kept and not retried, and `doOctreeLog` checks `is_open()`. `asctime` and `gmtime` (shared static buffers, clang `bugprone-unsafe-functions`) became `gmtime_s`/`gmtime_r` and `std::put_time`, the same text. |
| `llvolume.cpp` `importFile` / `importLegacyStream` of `LLProfileParams`, `LLPathParams`, `LLVolumeParams` | MSVC C6031 (44), C6340 (4) | **Real bug.** The result of every `sscanf` was ignored: a missing or malformed value was applied from an uninitialised or stale variable, a keyword without value reused the previous line's value, and a blank line repeated the previous keyword. A value is applied only when it parsed, a blank line is skipped. The unsigned curve type is read with `%u` (it was `%d` into a `U32`). Valid files import exactly as before. |
| `llvolume.cpp` log messages (4) | clang `bugprone-unintended-char-ostream-output` | **Real, cosmetic.** A `U8` curve type printed as a character. Cast to `U32`. |
| `llvolume.cpp` `LLVolumeFace::createSide` | clang `bugprone-switch-missing-default-case` (3 in all) | Not a bug: `i%2+1` is always 1 or 2 (`case 0` is unreachable; left as it was, `default: break` added). The other two (`LLVector4a::splat(v, i)`, `LLVolumeParams::setHollow`) got a `default: break`; `setHollow` also had a fall-through-looking missing `break`. |
| dead stores (7) | clang `deadcode.DeadStores` | Seven in the first Analysis run (clang-tidy findings, run 46263263731). Five removed where the value is overwritten before use: `t_fraction` in two `LLProfile` generators (2), `numVectors` in `LLMatrix3a::batchTransform` (1), `shortest_distance` in the cylinder ray test (2 stores). The two `distance_squared` stores in the last branch of `ray_prism` follow the five identical branches above them and are left. |
| `LLCamera` (`llcamera.h`) and `LLVolumeTriangle` (`llvolumeoctree.h`) copy constructors | clang `bugprone-copy-constructor-init` (2) | `LLCamera`: its copy constructor default-constructed the base and assigned; `= default`. `LLVolumeTriangle`: the reference count is deliberately not copied (a copy starts at zero); `NOLINT` with the reason. |
| `llvolume.cpp` `createOctree` | clang `bugprone-pointer-arithmetic-on-polymorphic-object` | False positive: `new LLVolumeTriangle[n]` indexed as `LLVolumeTriangle`; `NOLINT` with the reason. |
| macro arguments (4) | clang `bugprone-macro-parentheses` | `CHECK_FINITE` and `U8_TO_F32` parenthesised; `s_curve` and `lerp_m` went with the dead file below. |

## Dead code removed

All unreachable by name: no include, no use, no setting, XUI file or script mentions them.

- `llperlin.cpp`, `llperlin.h` (`LLPerlinNoise`): not used anywhere in the repository. It took its three float-loop
  findings (`clang-analyzer-security.FloatLoopCounter`), two macro-parenthesis findings (`s_curve`, `lerp_m`), a lazy `init()` that two
  threads could race on, and its macros-to-enum finding with it.
- `camera.h`, `coordframe.h`: one-line headers that include `llcamera.h` and `llcoordframe.h`; included by nothing.
- In `llmath.h`: the `BOGUS_ROUND` branch of `ll_round` and `round_int` (x86 inline assembly), the macros `LL_EXP_INDEX`
  and `LL_MAN_INDEX`, and the constants `LL_DOUBLE_TO_FIX_MAGIC` and `LL_SHIFT_AMOUNT` (constexpr). `LL_EXP_A` and
  `LL_EXP_C` (macros) became constexpr globals.

## Fix-it families applied (each is its own commit)

| Family | Count | What was done |
|---|---|---|
| `modernize-use-override` | 19 | Applied (the fix-it is correct). |
| `modernize-use-equals-default` | 11 | Applied; the fix-it's two-line form joined by hand. |
| `modernize-use-emplace` | 8 | Applied (all `push_back(LLVector3(...))`). |
| `modernize-loop-convert` | 25 | Applied, then reviewed by hand: the tool names the variable after the container and wrote `unsigned char &`; one body still indexed the container (an `llassert`, would not compile with asserts on) and was rewritten. |
| `modernize-use-default-member-init` | 26 | Applied; the fix-it left empty initializer lists and, in `LLVolumeFace`'s constructor, a dangling `#if` block (finished by hand). `LLProfile` and `LLPath` constructors are `= default`. |

## Fix-it families and findings left, with the reason

| Check | Count | Why it was left |
|---|---|---|
| `cppcoreguidelines-pro-type-member-init` | 233 | Checked by class. The members of the vector, matrix, quaternion and colour classes are set by the constructor body or by `init()`; the `LLVector4a`/`LLMatrix4a` locals are written by the next statement and zero-filling them in the hot paths of `llvolume.cpp` costs time for nothing; `LLXform`, `LLOctreeNode`, `LLSphere`, `LLJointRiggingInfo`, `LLOctreeTriangleRayIntersect` and `LLVolumeOctreeListener` initialise through helpers called from the constructor. The scalar members of `LLVolumeFace`, `LLProfile`, `LLPath`, `LLVolumeLODGroup` and `LLVolumeMgr` got default member initialisers (above). |
| `performance-type-promotion-in-math-fn` | 13 | `sqrt`, `sin`, `fabs`, `pow` on floats run in double. Changing them to `sqrtf` and the like changes the last bit of the result; the plan asks for identical results. |
| `modernize-use-std-numbers` | 11 | `std::numbers::pi_v<float>` differs from the literals in `llmath.h` by 1e-9 to 9e-8 (one float step), and the two in `llvolume.h` (`3.14159f`) are marker values in the padding of `PathPt`, not pi. Moving a constant changes results by a bit; the plan asks for identical results. |
| `performance-avoid-endl` | 12 | Debug dumps of the octree and the volume to a caller's stream: removing the flush changes what a reader of a running log sees (llcommon kept the same one in its log file). `ndoctreelog.cpp`'s one has a `NOLINT` with the reason. |
| `modernize-macro-to-enum` | 7 | `OCTREE_DEBUG_COLOR_*` appear only in commented-out profiler lines; an enum constant would be an `int` where the profiler wants a colour code. |
| `clang-analyzer-core.NullDereference` (`mIndices`, 5) and `CallAndMessage` (`mProfilep`, 1) | 6 | Paths where `resizeIndices` ran out of memory or the face is empty: the loops are sized from the same count, so an empty buffer runs no iteration; the allocation-failure path has no recovery in the generators (the unpack path, which does have one, checks). `mProfilep` is allocated with `new` in the constructor and never null. Left, not suppressed. |
| `clang-analyzer-deadcode.DeadStores` (`distance_squared`, 2) | 2 | See above. |
| MSVC C6246 (local hides outer variable) | 22 | Nested loop counters (`i`) and a few `min_tc`/`max_tc` in `LLVolumeFace` generators; each is a legitimate inner scope. Renaming them in a 7,400-line file only risks typos. |
| MSVC C6262 (stack use 16 to 17 KB) | 6 | The `importFile` and `importLegacyStream` readers of the legacy prim file format keep one 16 KB line buffer; not recursive, not on a worker thread's small stack (viewer-side import runs on the main thread). |
| MSVC C6386 (`lloctree.h` `mChild`) | 1 | `mChildCount >= 8` is tested (`LL_ERRS`) before the store; the analyser does not know `LL_ERRS` does not return. |
| MSVC C6001 (`matMulBoundBox` `mask`) | 1 | All six elements are cleared by the loop above. |
| `LLLine`, `LLQuaternion2` | | **Removed (dead code).** `LLLine` was used only by its own tests; `LLQuaternion2` (header, inline file, and the `LLVector4a::setRotated`/`setRotatedInv` overloads that took it) had no user in `indra/`, scripts, CMake, settings or XUI. Both files, their tests and the CMake entries are gone. |

## Summary

- **Real bugs fixed: 10**, counted as distinct defects: `LLSphere::collapse` iterator; `is_approx_equal` x/-x (and the
  aliasing in it and `is_zero`); the F64 32-bit truncation; the `LL_FAST_EXP` shared static; `equals3`/`equals4` at
  tolerance 0; empty-vector `&v[0]`; octree log (use after free, race, retry); ignored `sscanf` results; `lerp(t, q)` w
  component; `slerp(t, -1)` NaN. Smaller fixes besides: four log lines printing a `U8` as a character, three missing
  `default:`, dead stores, macro parentheses, `LLCamera`'s copy constructor.
- **Dead code removed:** `LLLine`, `LLQuaternion2`, `LLPerlinNoise`, two forwarding headers, two dead macros, two dead constants and an inline-assembly branch.
- **Interface changes:** none to llmath's interfaces (`LL_FAST_EXP` keeps its name; `LLPerlinNoise` had no user). One caller outside llmath changed behaviour and was edited: `verifyFloatRange`. Owner decision 2026-11-29: the clamping is kept (out-of-range sky and water values are now clamped); an in-world check of a sky with out-of-range values follows after the PR lands.
- **Origin:** all inherited from Linden Lab or Firestorm; none from Vulkanstorm.

# Part 2: style (the second pull request)

The families that only change how the code is written, one commit per family plus one formatting commit, each title
ending in `(style)`. Each
commit was proven by the analysis workflow's identical-compiled-code check (`doc/clean/analysis.md`, "Identical
compiled code"): on the final head all 10 commits compile to the same objects (after
the `__LINE__` normalisation described below) in the compiled configuration (Linux,
GCC, `LL_RELEASE_FOR_DOWNLOAD`; 31 objects). clang-tidy findings went from 574 to 309 (the baseline shrinks by the same
amount, with no `build` entries). The sites were applied with clang-tidy's own fix-its (run with clang-cl, so the sites
in code the Linux build does not compile were reached too), then reviewed by hand.

## Applied

| Family | Sites | What was done |
|---|---|---|
| `modernize-use-nullptr` | 66 | `NULL` and a literal `0` used as a null pointer became `nullptr`. |
| `modernize-use-using` | 27 | `typedef` became `using`. The tool dropped the `const` of `const_LLVolumeParamsPtr` (`const LLVolumeParams*`); that would not have compiled and was put back by hand. |
| `modernize-redundant-void-arg` | 24 | `f(void)` became `f()`. |
| `modernize-concat-nested-namespaces` | 1 | `nd::octree::debug` in `nd/ndoctreelog.h`, re-indented by hand. |
| `modernize-deprecated-headers` | 1 | `stdint.h` became `<cstdint>` in `llvolume.cpp`. |
| `modernize-type-traits` | 44 | `std::is_x<T>::value` became `std::is_x_v<T>` (all in `static_assert`s). |
| `modernize-return-braced-init-list` | 49 | `return T(a, b)` became `return {a, b}`. In `v4coloru.h` the braced form rejects the narrowing from `int`, so the tool added `static_cast<U8>`, the conversion the constructor call did implicitly. |
| `modernize-use-auto` | 48 | `auto` for casts to a pointer type, `new`, and iterators from `find()`/`begin()`. |
| `modernize-use-designated-initializers` | 5 | The `meshopt_Stream` initializers in `LLVolumeFace::cacheOptimize` name `.data`, `.size`, `.stride`. |

The tool's output `using EChangedFlags = enum ...` and `using eDName = enum ...` is kept as it is.

The identical-compiled-code proof is Linux/GCC only. The auditor additionally parsed the 27 changed headers with clang-cl for Windows (syntax only).

## Dropped or left, with the reason

| Site | Count | Why |
|---|---|---|
| `return mikk::float3(...)` in `MikktData` (`llvolume.cpp`) | 3 | Only `GetTexCoord` (three arguments) differed in the auditor's repro with the real mikk headers: GCC evaluated the constructor's arguments right to left and a braced list is evaluated left to right, so two loads swap; no value changes. The two single-argument returns compiled identically in that repro but stay dropped. |
| `LLColor4::operator LLColor4U` (`v4color.cpp`) | 1 | **Differs** (the object for `v4color.cpp`), same cause as above by a stand-alone repro, not checked on the real object: the four arguments of the constructor call are evaluated in an order the compiler chose, a braced list left to right. The arguments are pure (`ll_round`), so no value changes. Dropped. |
| `#include "math.h"` in `raytrace.cpp` | 1 | **Differs** (`ray_sphere`, `ray_pyramid`, `ray_cylinder` and others). libstdc++'s `math.h` wrapper brings the float overloads of `sqrt` and `fabs` into the global namespace and `<cmath>` alone does not (repro with GCC 16.2: single-precision with the first, double with the second). Restoring the change is not a style change: `fabs(sqrt(x)/y)` at `raytrace.cpp:294` gives a different float for about 22 % of 49.6 million random input pairs (11,065,045), while `sqrt` alone gave the same float for all of them. It is not established that this explains every function that differed. Dropped. **Open, not fixed here:** inline members of `v3math.h` call unqualified `sqrt`/`fabs` (lines 308, 332, 484, 597), so their meaning depends on which header a file included first (`raytrace.cpp` and `llinterp.h` include `math.h`). To be settled in a behaviour change of its own, with every caller checked. |
| `nd/ndoctreelog.cpp` namespace | 1 | **Unproven**: re-indenting the block changed two lines of the `LL_WINDOWS` branch (`gmtime_s`), which the Linux build does not compile. The header's concatenation is kept. |
| `modernize-use-auto` in `llmath.h` (`VEC_TYPE min = (VEC_TYPE)...` in a template, 2) | 2 | The type is a template parameter that is the numeric or vector type the reader needs; `auto` would hide it. Left. |
| `modernize-return-braced-init-list` without a fix-it | 22 | In `v3math.h`, `v3dmath.h`, `llquaternion.cpp`, `llsphere.cpp`, `llbboxlocal.cpp`, `m3math.cpp`, `llcamera.cpp` and `v4math.cpp` the tool reports the finding but offers no fix (several of these classes have `explicit` constructors). Not rewritten by hand. Left. |

Out of scope, as in part 1 (they can change behaviour or results): `pro-type-member-init`, `type-promotion-in-math-fn`,
`use-std-numbers`, `avoid-endl`, `macro-to-enum`, `use-scoped-lock`, and the `loop-convert`, `use-equals-default`
and analyzer findings listed above.

## Line-number effects

Two commits change line counts: `ndoctreelog.h` (6 fewer lines, no `__LINE__` or assert in it), and the formatting
commit: `v4coloru.h` gains 9 lines and `llvolumeoctree.cpp` loses 2, so the line numbers that three `LL_ERRS` messages in
it report move by 1 or 2. The identical-code check replaces `__LINE__` before it compares. Every other style commit
replaces lines one for one.
