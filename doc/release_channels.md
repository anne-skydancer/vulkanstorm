<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->
# Release channels

Every published viewer build is a GitHub release on a tag of its own, one per
platform. A platform's tag advances only when its own build succeeds, so a
failed or skipped platform never holds back another.

## Download editions

| Edition | Source | Configuration | Windows installer | Linux archive |
|---|---|---|---|---|
| Standard | `vkstorm-release` | `Release` | `windows-latest` | `linux-latest` |
| Development | `vkstorm-devel` | `RelWithDebInfo` | `preview-windows` | `preview-linux-latest` |

Both editions set `LL_RELEASE=1`. Standard adds `LL_RELEASE_FOR_DOWNLOAD=1`.
Development adds `LL_RELEASE_WITH_DEBUG_INFO=1`, which enables assertions and
extra diagnostics. Each edition leaves the other macro undefined. Only
Development compiles `llwindebug.cpp` on Windows. The CI build checks the
generated viewer compiler settings before compilation.

Standard retains its existing installer identity and file names. Development
uses the `Vulkanstorm-Development` channel, its own Windows installer ID and
a separate default Linux installation directory and menu entry. Windows
debug symbols are excluded from the installer. Development Linux binaries
keep debug information. Both editions use Clang, AVX2 and ThinLTO.

Standard packages are built on release pushes. To stage Development packages,
dispatch Build Windows and Build Linux on `vkstorm-devel` with `publish`
selected. Both run the RelWithDebInfo regression targets. Pushes to devel
and pull requests continue to qualify the viewer without packaging it.

## Platforms

**Build Viewer** (`build-viewer.yaml`) runs two independent job chains on
eligible pushes and pull requests. The checks can start at the same time.

| Platform | Checks | Build | Publish when eligible |
|---|---|---|---|
| Windows | `checks-windows` | `windows` | `publish-windows` |
| Linux | `checks-linux` | `linux` | `publish-linux` |

Each checks job runs the common repository tests and its platform's compiler
checks, then plans that platform with `planPlatform()` in
`scripts/ci_publish_latest.cjs`. Each build waits only for its own checks.
The publisher waits only for its platform and locks its own tag.
`.github/build-platforms.json` holds the runners, compilers, packages and tags.
When one build succeeds and the other fails checks or compilation, the run
summary names both outcomes under **Action required**. The failed job stays
red. Neither publisher waits for the summary.

**Build Windows** (`build-windows.yaml`) and **Build Linux** (`build-linux.yaml`)
are independent manual entry points. Each calls Build Viewer for just its
own platform. Cancelling an automatic run stops both platforms. A newer
push supersedes the previous run for the same PR or development line.
Release pushes queue behind an active release run. Manual runs have their
own concurrency groups. Feature branches build through their pull requests.
Tags never trigger builds.

### Reading build progress

`Scheduled` announces work. `Completed` counts a Clang job once its object
exists, is nonempty and has changed during the build. Clean targets show
completed objects against the target total. Incremental targets show the
number rebuilt because the build system can skip unchanged inputs.
Archiving, linking and packaging are separate from compilation.
After a minute without output, the log reports the number of completions,
time since the last object and, when available, runner CPU usage, available
memory and tool process counts. These are runner-wide samples.

A CI change is validated as a CI change: **CI lint** (`ci-lint.yaml`) runs on
pull requests that touch `.github/`, the CI scripts or `autobuild.xml`
(actionlint, the scripts' tests, `scripts/tests/test_ci_files.py`). The build
workflows skip a pull request or a push that changes only CI files and
documentation; a dispatch always builds. Two paths under `.github/` do start
viewer builds, because they decide how the viewer is compiled:
`.github/build-platforms.json` and `.github/actions/viewer-build/`.

| Platform | Built | Package | Floor |
|---|---|---|---|
| `windows` | windows-2025, ClangCL and lld-link with the Microsoft runtime and SDK, Inno Setup installer | `*_Setup.exe` | Windows 10 (64-bit) |
| `linux` | GitHub's `ubuntu-latest` with Clang and LLD against the Ubuntu 24.04 sysroot (`scripts/ci/linux-sysroot/`), GCC 14 runtime libraries and the packages of `autobuild.xml` | `*-linux.tar.xz` | glibc 2.39, GLIBCXX_3.4.33 and CXXABI_1.3.15, enforced by CI for Ubuntu 24.04 and newer |

The packages no longer bundle
the Mesa/Zink runtime (`USE_MESAZINK` off): Zink was withdrawn from the
viewer, a Vulkan build will supersede it, and its code is kept (tag
`archive/zink/2026-10-29`).

**Minimum requirements.** Every package needs a processor with AVX2
(x86-64-v3): most Intel Core processors from Haswell (2013) on and AMD Zen or
Excavator and newer. Some Pentium, Celeron and Atom models and some virtual
machines do not have it. On Windows the viewer checks this before anything
else runs and shows a message if the processor lacks it; the installer
refuses to install (silent installs too). The Linux launcher (`firestorm`
wrapper script) checks it the same way. The Windows installer also needs
Windows 10 or newer; Windows 7, 8 and 8.1 are no longer supported.

Pull requests build RelWithDebInfo for qualification and never publish.
A FreeBSD build with `freebsd-latest`, `experimental-freebsd-latest` and
`preview-freebsd-latest` is planned.

## PR readiness

The `PR readiness` workflow (`pr-readiness.yaml`, `scripts/ci_pr_readiness.py`)
sets a commit status named **PR readiness** on every open pull request's head
and keeps one sticky comment on it (marker `<!-- pr-readiness -->`, edited in
place by the bot, never a new comment per run). It reruns on the events that
can change the answer: PR open, push, reopen, ready for review and base
change; reviews and review comments; the end of a Build Viewer, Build Windows, Build Linux,
Check PR, CI lint, Vulkanstorm CodeQL (CodeQL on canary), FreeBSD runner image or PR review event run; and a
push to a `vkstorm-*` line, which can make an open PR conflict. One run per PR
at a time.

- `success`: ready. The builds `windows` and `linux` are green (a
  skipped viewer job is not green), no other check is running or failed, and
  no review thread is open. A PR that changes only CI files and documentation
  (the automatic workflow's `paths` list, read from the PR's base line) builds
  no viewer and needs no builds.
- `pending`: waiting for builds or other checks, open review threads (the
  comment lists them with their P0-P3 badge), or GitHub's mergeability.
- `failure`: a check failed (named in the status) or the PR conflicts with its
  base. Only the newest run of each workflow counts, so a rerun or an edited
  description replaces an older failure.
- `error`: the readiness run itself failed; see its run.

What it does not cover. GitHub has no workflow event for resolving a thread,
so a resolve (and an unresolve) shows at the next event above; rerun the
`PR readiness` workflow to refresh it. The `workflow_run` trigger is live only
once the workflow is on `vkstorm-release`, the default branch. A PR that
conflicts cannot start `pull_request` workflows, so a conflict is found only
through the push to its base line. A fork PR's own events have a read-only
token: its status is written by the Check PR `workflow_run`, and for a review or review comment by the `PR review event` workflow, an empty unprivileged job whose `workflow_run` re-evaluates the open PRs (no artifact, nothing from the fork is read). The readiness job itself skips every event of a fork PR, its own pull_request events included, so a read-only run never fails on a write for another PR. Every run evaluates all open PRs, so the single waiting run that the concurrency group keeps never drops another PR's update.

Drafts get the status too. It is for reading, not a required check; no branch
protection depends on it. The script only reads the PR through the API and
never runs its code. `scripts/tests/ci_pr_readiness_test.py` tests the verdict
and the GitHub plumbing offline and runs in CI lint.

## Tags

| Tag | Source | When |
|---|---|---|
| `windows-latest` | vkstorm-release, `windows` | every push, automatically; takes GitHub's Latest badge |
| `linux-latest` | vkstorm-release, `linux` | every push, automatically |
| `stable` | the designated `windows-latest` and `linux-latest` releases, promoted together into one release; nothing is rebuilt | on demand: Promote stable |
| `oldstable` | the previous `stable` | moved by each stable promotion |
| `archive/stable-installers` | the outgoing `oldstable` packages, with `SHA256SUMS-<version>.txt` and a table row | added to by each stable promotion |
| `experimental-windows`, `experimental-linux-latest` | vkstorm-canary, one per platform, pre-releases | on demand: the platform's Build workflow with `publish` |
| `preview-windows`, `preview-linux-latest` | vkstorm-devel, one per platform, pre-releases | on demand: the platform's Build workflow with `publish` |

Dispatch Build Windows or Build Linux to run only that platform. With `publish` set, it builds the corresponding package and sends it to
that line's tag for the platform. Without it, it only builds.

On vkstorm-canary (Vulkanstorm on upstream Firestorm `master`, 7.3.x), a push
or a pull request builds RelWithDebInfo: no tag moves and nothing is
published. A dispatch without `publish` is the on-demand RelWithDebInfo test
build; with `publish` it publishes the Release package as
`experimental-<platform>`.

Only vkstorm-release, vkstorm-canary and vkstorm-devel publish. vkstorm-canary
and vkstorm-devel never move `windows-latest`, `linux-latest`,
`stable` or `oldstable`.

Each release carries its packages and `SHA256SUMS.txt`. The CI summary sits
between `<!-- vulkanstorm-<tag>-start -->` and `<!-- vulkanstorm-<tag>-end -->`,
with the run id that published it; notes outside those markers are kept. A
late older run never replaces a newer one, and an older source commit never
moves a tag backwards.

`freebsd-image-*` releases are CI infrastructure: the FreeBSD guest image of
`scripts/ci/freebsd`. They are never a viewer build. Nothing publishes to them,
promotes them, or offers them for download.

## Updates

The viewer's update check does not read these tags. It queries the grid's
viewer version manager (VVM, `llvvmquery.cpp`) with the viewer's channel,
version and platform. Downloads are offered from the releases above:
`windows-latest` for Windows and `linux-latest` for Linux (Ubuntu 24.04 and
newer).

## Promoting stable

Run **Promote stable** on vkstorm-release. Its inputs name the releases to take
the Windows and Linux packages from; they default to
`windows-latest` and `linux-latest`. Before anything is written,
the run reads every package. Then it:

1. adds the outgoing `oldstable` packages to `archive/stable-installers`, with
   `SHA256SUMS-<version>.txt` and a row in its table;
2. gives `oldstable` the current `stable` packages and notes, and moves the
   `oldstable` tag to `stable`'s commit;
3. gives `stable` the promoted packages, and moves the `stable` tag to the
   Windows package's source commit. The release names the source release and
   commit of each package.

Every step uploads before it replaces, so a rerun continues where a failed
run stopped. Edit the stable release notes by hand afterwards.

## Hiding downloads

Keep downloads hidden until avatar display in crowded regions is reliable.
Successful builds alone do not authorize a visibility change.

While the repository Actions variable `VKSTORM_DOWNLOADS_HIDDEN` is `true`, the
publish jobs of the Windows and Linux builds still upload the new
packages and update the notes and the tag, but leave the release a draft, and
Promote stable keeps `stable` and `oldstable` drafts. Unset it, or set anything
else, and releases are published as usual on the next build. The value must be
`true` (case and spaces are ignored). Canary and devel publish through the same
script, so they are hidden too once this change is carried to `vkstorm-canary`
and `vkstorm-devel`.

## When the token cannot move a tag (403)

The workflow token cannot move or create a tag whose move crosses a change
to `.github/workflows` ("Resource not accessible by integration" on
`git.updateRef`). This happens on the first publication after a workflow
change. Finish such a publication by hand, once the build has succeeded:

1. move the tag to the build's commit:
   `git push --force origin <commit>:refs/tags/<tag>` (or create it);
2. in the release, rewrite the `<!-- vulkanstorm-<tag>-start/end -->` block
   with the commit, the run URL and the file list, and rename any
   `*.upload-<run>` assets to their names;
3. delete the superseded packages (`_Setup.exe`, `.tar.xz`) and keep any
   unrelated files.

For a stable promotion, do the same for `oldstable` and `stable` in the order
given above.
