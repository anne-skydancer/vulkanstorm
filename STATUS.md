<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->
# Vulkanstorm: status of the code

What the code on `vkstorm-release` does today, module by module. It is a snapshot of `indra/` as of commit `edd3620e3a8` (2026-12-22); `vkstorm-devel` holds the same code. [TODO.md](TODO.md) says what changes next. This file says what is there now.

It was made from a Doxygen run over all of `indra/` and then checked against the code by hand. The run documented every class, not only commented ones, and drew the class, include and folder graphs with Graphviz. The output stays outside git, about 2.6 GB of HTML and XML. To rebuild it, run Doxygen 1.10 with `EXTRACT_ALL`, `EXTRACT_PRIVATE`, `GENERATE_XML` and `HAVE_DOT` on `indra/`. The repository's own `indra/doxygen/Doxyfile.in` is older and documents only commented code.

## At a glance

| | Today |
| --- | --- |
| Origin | Firestorm, itself a fork of the Linden Lab viewer. Upstream code stays LGPL-2.1; the whole viewer is GPL-3.0-or-later. |
| Size | 3,254 C++ files, about 1.47 million lines, under `indra/`. Doxygen counts 5,723 classes and structs. |
| Vulkanstorm's own C++ | About 45,000 lines in files that carry the GPL-3.0 header (listed below). Every one of them is compiled and used. |
| Language | C++20, required (`indra/CMakeLists.txt:40`). Most code is still written in the older style. |
| Platforms built | Windows (MSVC on `windows-2025`) and Linux (GCC 14 on `ubuntu-latest`, against an Ubuntu 24.04 sysroot). |
| macOS | Not built and not supported, but the code is still there: `LL_DARWIN` in 107 files, Objective-C++ files and 12 CMake branches. |
| Graphics | OpenGL, core profile by default (`RenderGLContextCoreProfile` = 1). OpenGL 4.6 is used when the driver has it. The viewer still runs on 3.3, and Intel below 4.6 is moved down to 3.3 on purpose (`llfeaturemanager.cpp`). |
| Shaders | Mostly generated from Slang. 243 programs come from Slang output and 55 more link Slang with handwritten GLSL at run time. 44 handwritten GLSL files are still loaded, and 196 handwritten GLSL files are kept only as fallbacks. |
| Image codec | neo-j2k, linked statically, decodes JPEG 2000. OpenJPEG is still compiled in (`llimagej2coj`). |
| Audio | SoLoud. FMOD Studio and OpenAL are present but off. |
| Voice | WebRTC (`llwebrtc`). Vivox is gone. |
| Installer | Inno Setup on Windows. Velopack is present but off. |

## Modules

Sizes are C++ lines. "Uses" lists the other modules a module includes most, by number of include lines.

### Foundation

| Module | What it does | Size | Uses |
| --- | --- | ---: | --- |
| `llcommon` | The base of everything: strings, logging, error handling, settings values (LLSD), threads and work queues, event pumps, timers, the fast timers used for profiling, memory helpers, singletons, process launch. Every other module depends on it. | 100,765 | `llmath` (2) |
| `llmath` | Vectors, matrices, quaternions, bounding boxes, the octree, the volume (prim and mesh shape) generator `llvolume`, colours, random numbers. Has SSE2 vector types (`llvector4a`). | 37,069 | `llcommon` |
| `llfilesystem` | Paths, the local disk cache for assets and the file system helpers. | 6,190 | `llcommon` |
| `llxml` | XML parsing (Expat) and the XML trees used by the UI and settings. | 7,696 | `llcommon`, `llmath` |
| `llmeshoptimizer` | A wrapper around meshoptimizer: index and vertex reordering and simplification. | 496 | `llmath` |

### Network and data

| Module | What it does | Size | Uses |
| --- | --- | ---: | --- |
| `llmessage` | The Second Life UDP protocol (message template, circuits, packing), asset and transfer handling, HTTP helpers on top of `llcorehttp`, the inbound priority queues (`llmessagepriority.h`, ours). | 58,788 | `llcommon`, `llmath`, `llcorehttp` |
| `llcorehttp` | The HTTP client: request queues, policies and retries, on libcurl. Cleaned up on `release-clean`, not on release. | 22,614 | `llcommon` |
| `llinventory` | Inventory items and folders, permissions, sale info, parcels, settings assets. | 16,543 | `llcommon`, `llmath`, `llmessage` |
| `llprimitive` | Prims: shape parameters, texture entries, materials (legacy and glTF), the mesh model format (`llmodel`) and its loaders. | 19,716 | `llcommon`, `llmath`, `llmessage` |
| `llphysicsextensionsos` | The open replacement for Havok: VHACD convex decomposition and a stub pathfinding library. | 1,907 | `llcommon`, `llmath` |

### Avatars

| Module | What it does | Size | Uses |
| --- | --- | ---: | --- |
| `llcharacter` | The skeleton, joints, keyframe and procedural motions, the motion controller, gestures and BVH import. | 16,328 | `llcommon`, `llmath` |
| `llappearance` | Wearables, visual params, texture baking for system avatars and the avatar appearance base class. Also builds the appearance utility. | 13,928 | `llcommon`, `llmath`, `llrender` |

### Images and audio

| Module | What it does | Size | Uses |
| --- | --- | ---: | --- |
| `llimage` | Image formats (JPEG 2000 front end, PNG, JPEG, TGA, BMP), raw images, scaling and the image decode worker. | 11,560 | `llcommon`, `llmath` |
| `llimagej2cneo` | The neo-j2k JPEG 2000 codec, built from a pinned source archive and linked statically (`indra/cmake/NeoJ2K.cmake`). The default on Windows and Linux. It borrows three rule headers from `llimagej2coj`. | 725 | `llimage`, `llimagej2coj` |
| `llimagej2coj` | The OpenJPEG codec, used only with `USE_NEOJ2K=OFF`. Its folder also holds three codec-independent rule headers (`llj2creduce.h`, `llj2cdecodeguard.h`, `llj2cdecoderlimits.h`) that neo-j2k uses, and the OpenJPEG-based tests. | 2,863 | `llimage` |
| `llkdu` | The Kakadu codec wrapper. Not built (`INSTALL_PROPRIETARY` is off in CI), but still in the tree and still listed in `indra/CMakeLists.txt`. Kakadu was removed from `release-clean` (#628), not from release. | 2,423 | `llcommon` |
| `llaudio` | The audio engine interface and its back ends: SoLoud (on), FMOD Studio and OpenAL (off), streaming audio, Vorbis encoding, wind. | 9,049 | `llcommon`, `llfilesystem` |

### Rendering, window and UI

| Module | What it does | Size | Uses |
| --- | --- | ---: | --- |
| `llrender` | The OpenGL layer. See "Rendering" below. | 32,180 | `llcommon`, `llmath` |
| `llwindow` | The window, the OpenGL context and input: Win32 on Windows, SDL2 on Linux (an SDL1 path is still in the tree), the macOS Cocoa path (unused), keyboards, joysticks, IME. | 23,309 | `llcommon`, `llrender` |
| `llui` | The XUI widget toolkit: floaters, panels, buttons, lists, text editors, menus, the layout system, notifications and the XML that builds windows from skins. | 105,243 | `llcommon`, `llmath`, `llrender`, `llwindow`, `llxml` |

### Plugins, crash handling and tests

| Module | What it does | Size | Uses |
| --- | --- | ---: | --- |
| `llplugin` | Runs media plugins as separate processes (SLPlugin) and talks to them over a pipe. | 7,394 | `llcommon` |
| `media_plugins` | The plugins themselves: CEF (web) on Windows and Linux, libVLC (video) on Windows, GStreamer 1.0 on Linux. The `gstreamer010` folder is no longer built. | 12,668 | `llplugin`, `llcommon` |
| `llwebrtc` | WebRTC voice, built as its own library. | 3,476 | none |
| `llcrashlogger`, `win_crash_logger`, `linux_crash_logger` | Crash report collection. BugSplat is used only when a BugSplat database is configured, which Vulkanstorm does not do. | 1,645 | `llcommon` |
| `viewer_components` | The login module and small shared pieces. | 850 | `llcommon` |
| `test`, `integration_tests` | The unit test framework (tut), shared test helpers and the integration tests. Each module also has its own `tests/` folder. | 14,695 | `llcommon`, `llmessage`, `llui` |

### The viewer: `newview`

`newview` is the application: 1,850 files and 946,767 lines, about two thirds of the code. It uses every module above. In rough groups, by file name:

| Group | Files | Lines | What it covers |
| --- | ---: | ---: | --- |
| UI floaters (`llfloater*`, `fsfloater*`) | 356 | 133,622 | Every window of the viewer. |
| UI panels (`llpanel*`, `fspanel*`) | 181 | 90,513 | The panels inside them, Preferences included. |
| Firestorm additions (`fs*`, `rlv*`, `nd*`, `ao*` and others) | 198 | 79,871 | Firestorm's own features: RLVa, the AO, radar, contact sets, the chat command line, the area search, LSL preprocessing and many tools. |
| Pipeline and rendering | 72 | 63,376 | `pipeline.cpp` (the frame), the spatial partition, faces and drawables, sky, water, environment, reflection probes, shadows, glTF scene and the viewer's shader manager. |
| Inventory | 50 | 55,919 | Inventory model, views, folders, outfits, the marketplace. |
| App, settings, windows | 50 | 51,721 | `llappviewer` (start-up, main loop, shutdown), `llviewerwindow`, settings, the feature table, the frame display, menus and statistics. |
| Mesh, textures, images | 46 | 44,998 | The mesh repository, texture fetch and cache, viewer textures, materials and uploads. |
| Agent, camera, tools | 86 | 44,730 | The agent (you), the camera, movement, the build and edit tools and manipulators. |
| Viewer objects (`llvo*`) | 23 | 40,839 | The kinds of world objects: volumes, avatars, trees, grass, water, sky, particles. |
| Network, region, start-up | 70 | 40,640 | Regions and their capabilities, the message handlers, parcels, the event poll, login and start-up. |
| Chat, IM, voice, people | 72 | 36,504 | Chat, IM, conversations, groups, notifications and voice. |
| Avatars and appearance | 46 | 26,789 | `llvoavatar`, wearables, attachments, the outfit manager, avatar physics. |
| Media, audio, web | 17 | 10,663 | Media on prims, web browsing and audio streams. |
| Draw pools (`lldrawpool*`) | 26 | 9,603 | The draw pools that render each kind of geometry in each pass. |
| Everything else | 477 | 181,688 | Among the largest: `SMAAAreaTex.h` (15,005 lines of data), `llselectmgr.cpp` (9,427), `llviewerobject.cpp` (8,490), the script editors, the minimap, the file picker, the certificate store, the inventory API client (`llaisapi.cpp`), gestures and the fast timer view. |

## Rendering

The renderer is the Firestorm deferred renderer, with Vulkanstorm's additions. Its state today:

- **The core OpenGL layer is still the old one.** It emulates immediate mode (`gGL.begin`, with a hashed vertex-buffer cache), keeps its own matrix stack, binds one texture unit at a time (`LLTexUnit`), sets state through scoped enable/disable objects (`LLGLState`) and looks up uniforms by name. Textures use mutable `glTexImage2D`, and single-channel images are widened to RGBA on the CPU. Occlusion queries end in a blocking read.
- **A GL 4.6 path runs beside it.** The geometry device (`llgeometrydevice`, `llgeometrygl.h`, `llgeometryarena.h`, `llmeshsupply.h`) puts the existing vertex buffers into shared pages and draws them in multi-draw indirect batches of up to 64. It is active only in the main view and is still fed by `LLVertexBuffer`, per-unit texture binds and `gGL.syncMatrices()`. Frame targets (`llframetargets.h`, `llframegl.h`, `llwindowgl.h`), texture transfer from the decode workers (`lltexturetransfer.h`) and the joint palette buffer (`llgeometrypalette.h`, `llpalettebuffer.h`) belong to the same work, merged 2026-12-20/21 (#689–#697).
- **Shaders come from Slang.** `slangc` writes GLSL 4.60. Python generators in `scripts/shaders/` (25 scripts) drive it, and `scripts/shaders/coverage_inventory.py` keeps the ledger of every program. Many Slang files still call GLSL directly (67 `__intrinsic_asm` functions in 35 of 108 files). Programs are routed at run time through `llslangroutes.inl` (232 routes), with `#define` injection and handwritten GLSL linked in. That hybrid is what [TODO.md](TODO.md) removes.
- **The GL3 path is still alive.** Feature masks for GL3, pre-3.0 and eight-or-fewer texture units still apply, together with the version ladder in `llgl.cpp`, the `glVertexAttribPointer` fallback and GL3 shader retries. The terrain functions `renderFull4TU` and `renderFull2TU` (`lldrawpoolterrain.cpp`) hold all 16 `glTexGen` calls and have no callers.
- **Editing tools hold about half** of the immediate-mode and matrix-stack code.

Vulkanstorm's rendering additions, all compiled in:

| Feature | Where | State |
| --- | --- | --- |
| Stochastic transparency | `llstochastic*.h/.cpp`, `llalphameasure*`, `llslangmeasure.inl` | On, fixed (no user setting): 8 samples per pixel with a temporal history, blue noise and a per-object layer rank. |
| Atmosphere and sky light | `llatmosphericlight.h` | A renderer-free model of the sun and sky light on a surface. Its tests check it against the GLSL. |
| Night sky | `llnightsky.h/.cpp` | On by default (`RenderNightSky` = 1): real stars and the Milky Way for a place on Earth. |
| Volumetric clouds | `llvolumetricclouds.*`, `llcloudscape.h`, `llcloudnoise.*`, `llcloudoptics.h` | Off by default (`RenderVolumetricClouds` = 0). |
| Cloud shadows | `llcloudshadow.h`, `llcloudshadowmap.*` | The flat cloud layer's shadow on the ground. |
| Shadow method | `llshadowmethod.h` | `RenderShadowMethod` = 0 (Legacy) by default. 2 is Stochastic, 1 is retired. |
| Sun cascades | `llshadowcascadefit.h`, `lldirectionalshadowgate.h` | Stable cascades (world-anchored texel snapping), and skipping them when the light is too dim to show. |
| Projector shadows | `llprojectorshadows.*`, `llprojectorshadowpool.h`, `llprojectorgrid.h` | One depth tile per projector, in two shared atlases (Stochastic method). |
| Point-light shadows | `llpointshadowcache.h`, `llpointshadowpages.h`, `llshadowpagetable.h`, `llproxy*.h`, `lllamp*.h` | Six faces per lamp in a paged cache. Avatars are drawn into it through simplified proxy geometry. |
| Shadow updates | `llshadowdirtyfeed.*`, `llshadowmotion.h`, `llshadowbridge.h`, `llshadowseatstate.h`, `llshadowreceiver.h` | Tracks what changed in the scene, so cached shadows are redrawn only where needed. |
| Occlusion queue | `llocclusionqueue.h` | The rule for which spatial groups get an occlusion query. |
| Avatar presentation | `llfirstmesh.h`, `llavatarpresentation.h`, `llcompositeperson.h`, `llskinpalettecache.h` | An avatar once shown stays shown through LOD and outfit changes. Covers partial bodies and the age of the skin palette cache. |
| Capture | `llframecapture.h` | Snapshot capture across several display calls. |

## Other Vulkanstorm code

| Area | Where | What it does |
| --- | --- | --- |
| Teleport | `newview/teleport/` (about 5,000 lines) | A rebuilt teleport (#693): a pure state machine (`teleport_core`) and a controller that connects it to the message handlers, RLVa, the outfit check, parcel readiness and the progress screen. |
| Mesh downloads | `llmeshrepository.cpp`, `llmeshretry.h`, `lljointnumtable.h` | One waiting list per mesh, answered in full as soon as the mesh arrives, as in Firestorm; the own avatar first, then people from the nearest to the farthest; retries for mesh headers and physics shapes, and a joint table the mesh threads can read without touching the avatar. |
| People completed | `llworncomplete.h`, `llworncompletion.*` | Once a second, what people wear is compared with what the simulator lists for them; when pieces stop coming, their region is asked for everything (the mode of Area Search and the 360 photo). Someone with less than three quarters of their pieces stays a cloud meanwhile, five minutes at most. Ported from Aurora Viewer. |
| Texture fetch | `lltexturefetchpolicy.h`, `lltexturecachefast.h` | Bounded retries and request order, worn textures included, plus checked headers for the fast texture cache. |
| Outfit check | `lloutfitcheck.h` | The rules of the attachment check, with a standalone test. |
| Scene bookkeeping | `llsceneadmission.h`, `llscenepublication.h`, `llsurfacebindings.h` | Per-update admission of new objects, and one owner for what the main view publishes each frame. |
| Inbound messages | `llmessage/llmessagepriority.h` | Sorts incoming UDP packets into high and low priority queues. |
| JPEG 2000 rules | `llj2creduce.h`, `llj2cdecodeguard.h`, `llj2cdecoderlimits.h` | The discard-level rule and the checks that refuse bad codestreams before memory is allocated, shared by both codecs. |
| Script editor, version, CPU | `llscripteditorposixfile.h`, `llversionparser.h`, `llcpucheck_win.cpp` | External script editor files, version string parsing and the Windows CPU check (AVX2). |

Most of these come with renderer-free tests in `indra/newview/tests/`, about 17,000 lines across all modules.

## Where the code differs from the plan

- **Kakadu:** still in the tree on release, though not built. It was removed only from `release-clean`.
- **OpenJPEG:** neo-j2k includes three headers from the OpenJPEG module. Those must move before the module can be deleted.
- **macOS:** dropped as a platform, still present in the code.
- **GL3 and the hybrid shaders:** still present.
- **Cleaned libraries:** `llprimitive`, `llcorehttp`, `llmessage` and part of `llwindow` were cleaned up on `release-clean`, which was cut at `537be74479` before the December renderer and Slang work. Release does not have those clean-ups.
