# Vulkanstorm tools conventions

> [!CAUTION]
> ## ⚠️ DO NOT FORK IN REPO FOR THIS CODEBASE
>
> No agent may make an exception to this rule, for any reason.
>
> **One thing, one implementation.** Every part of the code exists once, on the line it belongs to. Never build or keep a second version of the same code beside the first, and never let it grow apart from it. Forbidden, among other forms:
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

- `vkstorm-tools` holds standalone tools (Skin Studio, `tools/skin-editor`), no viewer code. Feature work goes on `codex/` branches made from `vkstorm-tools` and returns through a PR. Merges flow one way: never merge a base line (`vkstorm-*`) into a feature or PR branch, including GitHub's "Update branch".
- Licence: `GPL-3.0-or-later` (`NOTICE.md`; decided 2026-11-08, the LGPL-2.1 option is dropped). Skin Studio code carries `SPDX-License-Identifier: GPL-3.0-or-later`; the skin library copied from the viewer keeps Linden Lab and Firestorm headers (LGPL-2.1, unchanged, combined into a GPL-3.0-or-later whole; LGPL-2.1 is compatible with inclusion in a GPL-3.0 work); artwork and third-party components keep their own terms. A new dependency must be compatible with GPL-3.0.
