# Working on Vulkanstorm

Read this file in full before working in either checkout. [TODO.md](TODO.md) gives the order of work and the current
qualification status. These rules apply to every agent, including planners, reviewers and testers.

**Keep the existing viewer usable. Work bottom-up, one subsystem at a time.** Preserve visual quality first. Profile
from the start, eliminate unnecessary work, bound what remains and measure the result. Keep new features outside the
cleanup.

## Define the scope and finish the work

1. **Check the starting point.** Verify the checkout, branch, source and destination commits, local changes and the
   relevant TODO item. Read the owning code, tests and callers. Preserve unrelated work.
2. **State the scope.** Name the subsystem, observed problem, behaviour to preserve, planned change, exclusions and
   measurable finish line. Reuse existing evidence when it still describes this code. Consult the relevant
   literature, starting with *GPU Gems* and the *Real-Time Rendering*, 3rd edition survey for graphics work.
3. **Propose before editing.** Get Anne's approval for the specific change. Work through the full approved scope,
   including debugging and validation, without asking again. A roadmap entry by itself does not authorise edits. If
   scope changes or an unexpected side effect emerges, explain the consequences and recommendation before proceeding
   with the affected work. Never hide a trade-off in a workaround.
4. **Finish the approved work.** Run commands, fix failures and collect evidence directly. Continue independent work
   through blockers. Bring Anne a concrete decision only when needed. Report material issues promptly. Defer
   unrelated findings to the owning subsystem. Do not send messages or publish changes without authorisation.
5. **Close with evidence.** Verify the actual destination and diff. Report the exact commit or local state, what
   changed, measured results, remaining risks and any action needed. Distinguish implemented, compiled, tested,
   qualified, integrated and shipped.

Approved code, visuals, settings, wording and decisions stay frozen. Report a newly found defect or incompatibility
and seek approval for the correction. Do the same for indirect changes. Build **82842** and the work settled by
2026-12-27 remain the foundation. Use the current build to measure today's behaviour. Earlier studies describe the
code they measured. Pre-reset history is archived off-tree at `H:\vulkanstorm\archive-2026-10-02-clean-base`.

## One subsystem at a time

Follow the [subsystem order](TODO.md#subsystem-order). Take the next branch from the integrated tip. Finish the
current subsystem before opening another cleanup branch. A `newview` area counts as one subsystem. Keep `llrender`
separate for the OpenGL work. Use `release-clean` as historical evidence only. Keep the active viewer on release and
devel.

- **Survey first.** Compare current sources with the relevant `release-clean` findings and commits. Check the exact
  commits before carrying any change forward. Trace inputs, owners, lifetimes, threads, failure paths and consumers.
  Check every caller and thread before adding cleanup, frees, caches or shared state. Workers with shared GL
  contexts can reach the same `shutdown()` paths.
- **Review by risk.** Separate behaviour, safety and ownership changes from mechanical style changes. Review the
  former line by line. When both are needed, land them in that order in separate PRs. Group style commits by
  transformation. Compare generated code under matching build settings. If it differs or equivalence is unproven,
  give the change full review.
- **Keep public contracts stable during cleanup.** Record API problems, affected callers and risks in the subsystem
  findings. A separately approved API change migrates every caller together. Avoid cosmetic API redesign.
- **Use standard C++20 first**, then a suitable shipped library, then a maintained, licence-compatible specialist
  library. Check transitive dependencies. Keep viewer integration small. A custom replacement for a general-purpose
  facility requires separate approval.
- **Close the subsystem** with its fixes, regression tests, before/after evidence, API notes, deferred items and
  integration commit. Recheck affected consumers. Carry forward only evidence that applies to the exact
  implementation.

## DO NOT FORK IN REPO

> [!CAUTION]
> **One thing, one implementation. No agent may make an exception.**

- Never recreate another branch's work, maintain parallel implementations, copy subsystems, keep alternate renderers
  or shader sets, or create a substitute target. No hidden variants selected by executable name, folder, flag or
  build. Use approved debug settings for genuine tuning.
- Move the reviewed commits by PR, rebase or `git cherry-pick -x`. If they do not apply cleanly, stop that transfer
  and report the conflicts. Never substitute a rewrite or transfer approval to different code.
- End experiments when they answer their question. Integrate through the approved PR or close and remove the
  experiment. Keep the findings. Never let a feature branch become a second product.

## Branches and reviews

| Work | Route |
|---|---|
| Cleanup, studies and features | Branch from the current `vkstorm-devel` tip with the `codex/` prefix by default. Return through a PR to devel. |
| Qualified production work | Branch from `vkstorm-release`, bring across the approved commits and open a dedicated integration PR to release. Verify the production diff and exclusions. |
| Bugs and hotfixes | Fix every affected line. Apply approved release patches directly in the main release checkout. Direct devel commits are limited to hotfixes, critical fixes and security patches. |
| Canary | `vkstorm-canary` follows Firestorm `upstream/master`. Merge upstream only through a dedicated canary integration PR. Carry selected release commits separately. Preserve canary's CI, build defaults, licence and features. Never reset it to upstream or merge it into release or devel. |
| Future product lines | Start from the proven release tip only at the agreed milestone. Branch their features from that product line. Rust follows C++ and OpenGL qualification. `vkstorm-vulkan` follows the completed Rust port. |

- `vkstorm-release` is the default branch. The main checkout is `C:\Users\annes\source\repos\vulkanstorm`. Place
  worktrees only under `<repo>\work\<name>`. Use the existing `work\devel` checkout for devel. No extra release
  worktrees or staged viewer copies for patches.
- **Publish qualified hotfixes.** Once an approved hotfix passes local qualification and builds cleanly, commit
  only the fix and its tests and push to the corresponding remote branch without asking again. Fetch that branch,
  fast-forward the applicable local tip with `git merge --ff-only` and verify both tips contain the fix. Repeat for
  each affected line. If the branches diverge or local work blocks the fast-forward, preserve the work and report
  the blocker. Keep download publication and any required in-world acceptance separate.
- Never merge release and devel into one another, merge legacy `master` or `origin/master` into an active line, or
  force-push any `vkstorm-*` base. Never merge a base into a feature branch, use GitHub's **Update branch** or
  direct another agent to do so. Verify source and target before merging.
- Refresh feature branches by rebase, selected cherry-picks or a replacement PR. For stacked PRs, rebase successive
  layers. Use `--force-with-lease` only for an authorised feature history rewrite. See
  [merge checks](scripts/check_no_base_merges.py) and [local hooks](scripts/install-git-hooks.sh).
- Open PRs ready for review unless Anne requests a draft for that PR. Once a PR is open, only Anne may request
  additional commits, except for fixes from its own review process before handoff. With authorisation, reply to each
  review thread with the fix or rationale and resolve it.
- Identify the agent and model in a final `Co-Authored-By:` trailer on each commit and PR description. For example,
  `Co-Authored-By: Codex GPT-6 <noreply@openai.com>`.

## Profiling and acceptance

**Every subsystem needs a resource budget, bounded work, a predictable overload response and a measurable path to recovery.**
Apply these checks to the workload in scope.

- Capture a baseline first. Record build, hardware, driver, settings, workload, cache state and instrumentation.
  Repeat under matched conditions. Separate measured results, estimates and hypotheses.
- Track CPU and GPU time, calls, frame median, p95, p99 and worst frame, time to full detail and peak and steady
  memory. Check first use, sustained load, bursts and recovery. Trace queue depth, oldest age, arrivals,
  completions, retries and overruns where relevant.
- Define limits for time, bytes, concurrency, outstanding work and retries. Explain what happens at capacity.
  Coalesce duplicates, defer fairly and cancel obsolete work. Verify that valid work still progresses and that
  queues drain. Check that moving work to a worker does not overwhelm the consumer.
- **No visual regressions.** Compare every image-affecting commit with the preceding build in matched scenes and
  obtain Anne's in-world check. Always check crowded and build scenes for disappearance or flicker. Stop on a
  regression and fix or revert it within the approved scope before advancing.
- For OpenGL debugging use Firestorm `Firestorm_Release_7.2.5.81788` as the visual reference. Correct unintended
  drift. Fix shared defects here and name any intended image difference. Preserve unrelated GL behaviour. Test
  renderer-independent logic against shader equivalents. Debug before redesign.
- For lighting and shadows at the default tier, aim for about **60 FPS** standing in a room with roughly 60 avatars
  and stay at or above **20 FPS** while moving. Report each PR's cost in milliseconds and FPS. Anne's in-world check
  decides acceptance.
- Proposals must preserve performance and image quality. If no option meets both, report the measured trade-off,
  visible effects and alternatives for Anne to decide.

## Validate at the right level

Run focused checks as work progresses and broader qualification at meaningful integration points. Repeat when a
change, failure or unresolved risk warrants it. Consolidate owner-assisted testing.

| Change | Validation |
|---|---|
| Documentation only | Review the diff, paths, links and intended destinations. No lint or viewer build. |
| CI or workflow only | Use `ci-lint`. Compiler inputs in `.github/build-platforms.json`, `.github/actions/viewer-build/` and `autobuild.xml` also require viewer builds. |
| Local feature or profiling build | Use Autobuild, `RelWithDebInfo`, release features and dependencies, no installer. Enable on-demand Tracy with `-DUSE_TRACY:BOOL=ON -DUSE_TRACY_GPU:BOOL=ON`. Inspect CPU and OpenGL GPU timings per pass with `tracy-profiler`, `tracy-capture` and `tracy-csvexport`. Preserve agreed controls for matched profiling runs. |
| Release code | Run `scripts/tests/check_release_hooks.py`. Build release patches as `Release` with ThinLTO, Tracy off, and produce the installer. Keep profiling probes, capture harnesses, tuning panels and development diagnostics on devel. Ordinary viewer debug facilities and standalone tools are permitted. |
| Rendering, login or shutdown | Require an owner-assisted Release run that reaches the world before declaring the change safe. |

- Use the existing Autobuild toolchain and stage runtime libraries, plugins, shaders and assets. Confirm the staged
  viewer runs. Preserve explicit `/clang:-ffp-contract=off` on Windows.
- Point `TEMP` and `TMP` on Windows or `TMPDIR` on POSIX to the checkout's `.fixture-tmp` for compiled fixtures and
  integration tests. Smoke launches use scratch profiles with no saved credentials and cannot log in. Respect
  field-test pauses. Keep raw logs and captures private.
- Add Preferences entries only at Anne's request. Keep structural choices in debug settings and tuning panels such
  as Sky on devel.

## Packaging and licensing

Follow [release channels](doc/release_channels.md). Keep Windows and Linux checks, builds and publishers independent
and concurrent. Preserve separate manual jobs. A platform advances only its own tag after success.

- Standard uses `Release` on release pushes (`windows-latest` and `linux-latest`). Development uses `RelWithDebInfo`
  and packages on demand (`preview-*`). Canary normally tests `RelWithDebInfo` and packages `Release` on demand
  (`experimental-*`). Preview and experimental builds never move the main tags. Promote `stable` and `oldstable`
  only on request. For a 403 follow the documented tag procedure within authorisation.
- Keep `VKSTORM_DOWNLOADS_HIDDEN=true` and viewer packages in draft until Anne confirms crowded-region avatar
  delivery in world and approves reopening. Successful builds alone cannot lift this hold.
- Vulkanstorm is `GPL-3.0-or-later`. Preserve Linden Lab and Firestorm LGPL-2.1 headers. New files carry
  `SPDX-License-Identifier: GPL-3.0-or-later`. Audit new linked or bundled dependencies in
  [licensing](doc/licensing.md). Exclude proprietary, GPL-2.0-only and extra-restriction licences. Never build or
  ship Vivox, KDU, FMOD, Havok, BugSplat or Discord Social SDK. See [LICENSE](LICENSE) and [NOTICE](NOTICE.md).
