# Vulkanstorm development conventions

> [!CAUTION]
> ## ⚠️ DO NOT FORK IN REPO FOR THIS CODEBASE
>
> No agent may make an exception to this rule, for any reason.
>
> **One thing, one implementation.** Every part of the viewer exists once, on the line it belongs to. Never build or keep a second version of the same code beside the first, and never let it grow apart from it. Forbidden, among other forms:
>
> - **Parallel rewrites.** Writing your own version of a branch's work for another line, instead of bringing over the commits that were built, tested and approved. The 2026-12 llrender redesign was lost this way: about 96 % of the code lines added to `vkstorm-release` by #688–#709 were new code that came neither from the approved build nor from the redesign branch.
> - **Variant switches.** Selecting different code paths by executable name, build-folder name or a hidden flag (for example `-proxy`, `-grid`, `-resident` or `-demand` builds of one tree). A behaviour that needs to be switched is a debug setting; everything else has one path.
> - **Copies of files or subsystems** (`foo2.cpp`, `foo_new.h`, a second renderer or shader set kept "for comparison") and experiment folders that hold an alternative viewer.
> - **Long-lived divergent branches.** A feature branch returns to its line through its PR, or it is closed. A branch is never kept alive as a second product.
>
> **How work moves instead.** Approved work reaches another line as its own commits (cherry-pick `-x`, rebase, or the PR itself), so the code that ships is the code that was tested. When those commits cannot apply, stop and tell the owner; do not rewrite them quietly.
>
> **Claims need proof.** "X is in release" is only said when the commits or the diff show it. Saying it otherwise is a false report.
>
> **Experiments end.** An experiment is merged through its PR or deleted when it has answered its question. Its notes may stay, but its alternative code does not.

- Prefer correct, performant, maintainable code. Report measured results and qualification limits accurately.
- `vkstorm-release` is the release/default branch. Incorporate new features only through PRs after qualification and testing on their feature branches.
- Develop new features only on feature branches created from `vkstorm-devel`. Use the `codex/` prefix by default.
- Product lines start from the tip of `vkstorm-release`, to build on what is proven rather than on the newest development. The planned lines are a fresh Rust line (see below) and then `vkstorm-vulkan`, created once the Rust port is complete (`doc/vulkan/direction-2026-10-29.md`). Feature work for a product line branches from that line and returns to it through PRs; `vkstorm-devel` is not its base.
- No Rust line exists. `vkstorm-rust` was archived on 2026-11-18 (tag `archive/vkstorm-rust/2026-11-18`), and so was `vkstorm-core-rust` (last release `ffi-v0.5.4`). No Rust branch is created until the C++ is clean and lean and the OpenGL renderer is modern and performant; the port then restarts on a fresh line cut from the tip of `vkstorm-release`.
- Apply hotfixes and patches directly on `vkstorm-release` in the main checkout (`C:\Users\annes\source\repos\vulkanstorm`), compile them as `Release` with LTO enabled, and produce an installer. Do not create or retain redundant worktrees or staged viewer copies for release patches. PRs are for feature/integration branches unless a concrete reason warrants an exception. Only hotfixes, critical fixes, or security patches may be directly committed to `vkstorm-devel`.
- Never merge either release or development into the other. Integrate selected changes through a dedicated feature/integration branch and PR. Before every merge verify the destination branch and source.
- Merges flow one way: a feature or PR branch is merged into its base line through its PR. Never merge a base line (`vkstorm-*`) into a feature or PR branch, including GitHub's "Update branch", and never instruct an agent to. To bring base changes into a feature branch, rebase it onto the base, cherry-pick them, or land the branch and follow up. `scripts/check_no_base_merges.py` enforces this in CI (Check PR) and, after `scripts/install-git-hooks.sh`, locally.
- Never merge legacy `master` or `origin/master` into any active branch.
- Keep development-only rendering hooks, capture harnesses, and profiling probes out of `vkstorm-release`. Run `scripts/tests/check_release_hooks.py` on release changes. Ordinary viewer debug facilities and standalone tools are permitted.
- Feature work uses a feature branch and `RelWithDebInfo`, using the Release viewer's features and dependencies, without generating an installer. Release patches use `Release`.
- Use the existing Autobuild workflow. Stage runtime libraries, plugins, shaders, and application assets so the development viewer runs directly from its staged directory. Compiling the executable alone does not complete the build.
- Each release platform has its own tag, advanced only by that platform's successful CI Release build of vkstorm-release: `windows-latest` and `linux-latest` on every push, `linux-lts` (ubuntu:24.04) on demand. `stable` is promoted on demand from those three by Promote stable, and the previous stable becomes `oldstable`. Canary publishes `experimental-*` and devel publishes `preview-*`, on demand; neither moves `windows-latest`, `linux-latest`, `linux-lts`, `stable` or `oldstable`. On a 403 from a publish job, move the tag by hand as doc/release_channels.md describes.
- Pre-reset history is archived off-tree at `H:\vulkanstorm\archive-2026-10-02-clean-base`.
- Licence: Vulkanstorm is licensed under `GPL-3.0-or-later` (`LICENSE`, `NOTICE.md`, `doc/licensing.md`; decided 2026-11-08, the LGPL-2.1 option is dropped). Linden Lab and Firestorm code stays LGPL-2.1, with its headers unchanged, and is combined into Vulkanstorm, which as a whole is licensed GPL-3.0-or-later (LGPL-2.1 is compatible with inclusion in a GPL-3.0 work). New files carry `SPDX-License-Identifier: GPL-3.0-or-later`; Linden Lab and Firestorm headers stay unchanged. A new linked or bundled library must be compatible with GPL-3.0 (no proprietary, GPL-2.0-only or extra-restriction licences); add it to the audit in `doc/licensing.md`. Proprietary SDKs (Vivox, KDU, FMOD, Havok, BugSplat, Discord Social SDK) are not built or shipped.

- `vkstorm-canary` follows upstream Firestorm `master` (`upstream/master`, upstream 7.3.x) and builds Vulkanstorm: it carries `vkstorm-release`'s workflows, build defaults (LTO, AVX2, no proprietary SDKs), `GPL-3.0-or-later` licence and features as its own commits, so every rule here applies to it. Do not reset canary to upstream or merge canary into release/development.
- Bring upstream into canary through a dedicated integration branch and PR that merges `upstream/master`; carry later release changes by cherry-pick. `scripts/check_no_base_merges.py` exempts upstream's commits on canary's chain and any merge the upstream ref can reach (upstream's own history); canary's own commits are protected like any base line, and without the upstream ref fetched everything is checked.
- Canary builds: a push or a pull request builds RelWithDebInfo (`planPlatform`: no tag, never publishes); an on-demand (`workflow_dispatch`) build without `publish` is the same RelWithDebInfo test build, with `publish` a Release package published as `experimental-*`. Canary builds never move `windows-latest`, `linux-latest`, `linux-lts`, `stable` or `oldstable`.

## Working rules for agents

These complete the rules above for every agent (planner, surveyor, coder, reviewer, auditor, checker) and for anyone else working in this repo.

- Git: base lines (`vkstorm-*`) are never force-pushed and never merged into a feature or PR branch. A feature or PR branch may be rebased onto its base and pushed with `--force-with-lease`; cherry-picking (`-x`) and re-cutting the branch (a new branch from the base tip with the PR's commits cherry-picked, and a new PR that supersedes the old one) remain alternatives. GitHub's stacked pull requests are allowed; inside a stack, bring a lower layer's commits up by rebasing the stack, not by cherry-picking. Once a PR is open, add commits only when the owner asks. The review pipeline's own fix commits (reviewer and auditor findings applied by the coder, then the checker) are part of producing the PR and are allowed until it is handed to the owner; after hand-off, add commits only when the owner asks.
- Worktrees go in `<repo>\work\<name>`, never beside the repository.
- Compiled fixture and integration tests run with `TMPDIR` (POSIX) or `TEMP`/`TMP` (Windows) pointing to the repo's `.fixture-tmp` folder, which is excluded from Defender.
- Smoke launches use a scratch APPDATA/LOCALAPPDATA with no saved credentials, so they can never log in. Changes that touch rendering, shutdown or login need a Release build that reaches the world (owner-assisted) before they are called safe.
- Before adding cleanup, frees, caching or shared/static state to a function, check every caller and every thread that runs it (worker threads with shared GL contexts call the same `shutdown()` paths).
- OpenGL behaviour outside the change must stay identical. Renderer-free logic gets equivalence tests where a GLSL twin exists.
- Light and shadow work: the budget is a frame-rate floor (owner, 2026-11-16; it replaces the former +5 % over the 82178 Stochastic frame): about 60 fps standing still in a crowded room (about 60 avatars) and never below 25 fps while moving, at the default tier. Every stage's PR reports its own cost in ms and in fps against that floor; the owner's in-world check is the frame-level gate.
- No Preferences entries unless the owner asks. Structural parts of a method are debug settings. Tuning panels (such as the Sky tab) and diagnostics live on `vkstorm-devel` only and are left out of every integration into `vkstorm-release`.
- Bugs are hotfixes (see above), applied to every line the bug exists on. PRs are for features, studies and integrations.
- CI and workflow changes are validated by `ci-lint` only, never by a viewer build; documentation-only changes are not linted and do not require a viewer build.
- Review threads (Copilot or others) get a reply, with the fixing commit or the reason to decline, and are then resolved; none is left silent or open.
