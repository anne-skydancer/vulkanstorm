<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# The C++ cleanup on release-clean

`release-clean` was cut from the tip of `vkstorm-release` (537be74479) on 2026-11-25. It is a work branch: the base of
the clean C++ code that the later Rust rewrite starts from. Pushes to it build and publish nothing; pull requests into it
get the full CI.
No `<Vulkanstorm>` markers and no upstream merges. `release-clean` is the clean base of the Rust port, not a product line:
cleanup commits do not carry per-line `<Vulkanstorm>` markers (the commit messages say what changed and why), and the branch
takes no merges from upstream Firestorm or Linden Lab. Linden Lab and Firestorm licence headers stay unchanged. Markers
that earlier hotfixes left in the code are kept as they are.

## One branch per subsystem, one at a time

Each subsystem gets its own branch `clean/<subsystem>`, cut from the tip of `release-clean`, and lands in `release-clean`
through its pull request before the next branch is cut. The subsystems depend on one another in one direction (everything
uses `llcommon`, most use `llmath`, `newview` uses all), so a later branch always starts from cleaned foundations and no
two cleanup branches change the same interfaces at once.

## Two pull requests per subsystem (from `llmath` on, decided 2026-11-26)

Every subsystem gets the same modernisation, style changes included, so the whole tree reads one way. The changes are
split by what they can do to behaviour, so that review effort goes where behaviour can change:

1. **Bugs and safety.** The defect fixes, the sanitizer and analyser findings, and every fix-it family that can change
   what the code does: `override`, `= delete`/`= default`, by-value and `const&` parameters, scoped locks, `avoid-bind`,
   `pass-by-value`, `use-emplace`, `loop-convert`, `use-ranges`, `use-default-member-init`, and hand edits. This pull
   request is read line by line by the auditor.
2. **Style.** The families that only change how the code is written: `use-auto`, `use-using`, `use-nullptr`,
   `return-braced-init-list`, `concat-nested-namespaces`, `use-designated-initializers` and the like, one commit per
   family. Each commit is proven by identical compiled code: the analysis CI builds the subsystem before and after the
   commit and compares the machine code (`doc/clean/analysis.md`, "Identical compiled code"). A style commit's subject
   ends with the tag `(style)`, for example `llmath: modernize-use-auto (style)`; an untagged commit is not checked. A style commit whose code differs moves to the first pull request and gets a
   full read; the auditor only samples the style pull request for readability.

Both pull requests come from `clean/<subsystem>`; the second is cut after the first has landed. The first pull request
also adds the subsystem's API notes (see "API notes, then an API phase"). `llcommon` (#612, #613)
predates this rule and mixed the two.

## Coroutines (decided 2026-11-26)

Done: the last part landed on `release-clean` on 2026-11-28 (#617). Boost.Fiber and Boost.Context are gone; the
sections below record the plan as decided.

Boost.Fiber and Boost.Context leave the C++: an in-house C++20 task type and main-thread executor replace `LLCoros`'
fibers, every caller is converted, and the fiber-aware locks become `std::` ones. The work has its own branch,
`clean/coroutines`, cut after `clean/llcommon` lands: the new core sits beside the fibers, the callers move library by
library (`llmessage`, login, `newview`) in commits that each build and pass CI, and the fibers go at the end. The run
order stays as it is today with one deliberate change (decision 1 of the survey plan): a coroutine that launches
another no longer waits behind it in Boost's queue, so the run-order oracle's scenarios 3 and 4 differ on the new
executor. `HttpCoroutineAdapter` stays with `co_await` calls.

## Order (bottom-up)

1. Foundations: `llcommon`, then `llmath`.
2. Data and I/O: `llfilesystem`, `llimage` with the J2C back ends (`llimagej2coj`, `llimagej2cneo`), `llxml`,
   `llinventory`, `llprimitive`.
3. Network: `llcorehttp`, then `llmessage`.
4. Platform: `llwindow`. `llrender` is not in this pass: it is cleaned on its own, as the first proof of concept
   for the OpenGL code (decided 2026-12-12, see below).
5. Characters and audio: `llcharacter`, `llappearance`, `llaudio`.
6. The UI toolkit: `llui`.
7. `newview` in slices, one branch per area (`clean/newview-<area>`): the render pipeline and draw pools; objects, prims,
   mesh and physics; avatars and animation; textures and images; light, shadows, sky and water; inventory and assets;
   chat, IM, voice and groups; agent, world, regions, network and login; the app shell (startup, settings, menus);
   floaters and panels; audio, media and web; RLV/RLVa; the Firestorm and contributor features.
8. The rest: `llplugin` and `media_plugins`, the crash loggers, `viewer_components`, `llwebrtc`, `llmeshoptimizer`,
   `llphysicsextensionsos`, the test framework (Kakadu's `llkdu` was removed on 2026-12-02, #628).

## llrender on its own (decided 2026-12-12)

The next stretch covers steps 3 to 6 and 8 of the order above: `llmessage`, `llwindow`, `llcharacter`,
`llappearance`, `llaudio`, `llui` and the rest. `llrender` is taken out of it and done separately, as the first proof
of concept for cleaning the OpenGL code; its scope and method are decided when it starts. `newview` (step 7) is
its own process, on the same principles.

## After the cleanup (decided 2026-12-13)

Two projects of their own, started only once the cleanup and its debugging are done:

- **Library swaps.** `boost::regex` becomes PCRE2 (Perl syntax, the closest to today's patterns; match limits for
  chat text), `boost::json` becomes yyjson, and `boost::url` becomes libcurl's URL API (`curl_url`, already shipped).
  Each new library goes into the audit in `doc/licensing.md`.
- **Boost elimination**, the whole tree: about 300 files and 40 Boost libraries, including `boost::bind` (to lambdas),
  `boost::signals2` (the event pumps and UI callbacks; a design study first), Boost.Wave (the LSL preprocessor) and
  Boost.Asio under websocketpp. It starts with a feasibility check and a survey, as any project does.

## API notes, then an API phase (decided 2026-12-12)

The cleanup keeps every interface as it is: signatures, ownership and the contracts between libraries do not change
(the coroutines work is the one exception). An interface whose shape causes bugs is recorded, not changed, in an
**API notes** section of the subsystem's findings document (`doc/clean/<subsystem>-findings.md`): what the interface
is, the bug or risk its shape causes, and the callers it reaches. Examples from `llcorehttp`: nothing states which
thread may destroy a user `HttpHandler`; `LLHttpSDHandler` deletes itself after its reply; `setHeadersOnly(true)` also
turns off TLS peer verification; `HttpResponse::getTransferStats()` is always empty.

After the bottom-up pass (all of the order below, `newview` included), the API notes become the list for an **API
phase**, ordered by the bugs each interface causes. It changes only interfaces whose shape causes bugs (ownership,
thread rules, error reporting, hidden side effects) and converts every caller in the same pull request. It does not
restyle interfaces for their own sake: the Rust rewrite designs its own APIs, so the C++ phase is worth doing where it
removes a bug class or makes a contract explicit for the port to match.

## Inventory (`vkstorm-devel` tip, 2026-11-25)

1,604 `.cpp` files, 178 of them tests: `newview` 922, `llcommon` 148, `llui` 112, `llmessage` 85, `llmath` 51, `test` 31,
`llcorehttp` 29, `llrender` 28, `media_plugins` 22, `llinventory` 22, `llcharacter` 21, `llprimitive` 20, `llwindow` 19,
`llappearance` 16, `llimage` 14, `llaudio` 12, `llfilesystem` 10, `llplugin` 8, the rest 32.
