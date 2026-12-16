<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llwindow: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llwindow` on release-clean 0e6be2ffeeb, 2026-12-16. Sources: a
read of every file in `indra/llwindow` that the Windows and Linux builds compile (`llwindowwin32.cpp`, `lldragdropwin32.cpp`,
`lldxhardware.cpp`, `llwindowsdl2.cpp`, `llkeyboard.cpp`, `llwindow.cpp`, `llwindowheadless.cpp`, `lllinuxzink.h`), the history of
the lines that look wrong (`git log -L`, to find out why they are as they are), and the first analysis run. Every case is
Linden Lab or Firestorm code unless it says otherwise. Part 1 changes no interface (signatures, ownership, contracts); one
private method got a parameter (`updateWindowRect`); other private members were added or changed as well: `getSurfaceSize` (SDL2), `teardown` and `releaseTarget` plus the `mOleInitialized` flag (drag and drop), and the two window title members, now `std::wstring`. What would need an
interface change is in "API notes". Dead code and style are only listed in "For part 2".

"Test n" is a test of the `llwindow_safety` integration test (`indra/llwindow/tests/llwindow_safety_test.cpp`). It runs
headless: it uses `LLWindowHeadless` and the keyboard and text-input code that every window shares. The window system
itself (Win32 messages, OLE, COM, WMI, SDL and X11) cannot run in the Linux test job, so those rows are "read-checked
only": read line by line, and compiled by every CI build (MSVC on the Windows build, clang and gcc on Linux, and MSVC
/analyze plus clang-tidy in the Analysis run). Tests 1 to 8 pass on the old code on purpose (they pin what the code does today before it is changed; they are the first commit). Test 9 is the one test that fails on the old code (the `setMinSize` fix). Tests 10 and 11 pin two fixes for undefined behaviour in the formal sense; no failure of the old code is demonstrated for them: the translator is a static member, so the old `gKeyboard->` form does not fault on any compiler we use, and glibc's `toupper` accepts the negative values a `char` can hold, which UBSan does not report either.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| `llwindow.cpp` `LLWindow::setMinSize` | When the window is asked to enforce the minimum at once, the new size was `llmin(current, minimum)` per axis: it never grew a window that was too small (on that axis the size stayed), and it cut the other axis down to the limit. `setSize` right above it uses `llmax`. History (`git log -L`): EXP-1485 (`20221c8e778`) introduced `llmin` in both `setSize` and `setMinSize`; EXP-1756 (`ed431700ed7`) changed `setSize` to `llmax` and `setMinSize` was missed. The viewer calls it with `do_not_enforce` at start (`llviewerwindow.cpp` 2071) and with the default (enforce) at 2822. | `llmax`. This is a behaviour change on purpose: a window smaller than the limits grows to them. It also applies to a fullscreen mode smaller than the minimum (the `getMaximized()` test is false there): the owner should look at that in world. Test 9 (fails on the old code). |
| `llkeyboard.cpp` `LLKeyboard::keyFromString` | `toupper(instring[0])` with a `char` that is negative for a byte above 0x7F (the first byte of a UTF-8 name): undefined behaviour by the standard (glibc accepts it and UBSan does not report it). | Cast to `unsigned char`. Test 10 pins the result; it does not fail on the old code. |
| `llkeyboard.cpp` `stringFromKey`, `stringFromMouse`, `stringFromAccelerator` | The translator is a static member, but it was reached through `gKeyboard->`: formally a null dereference when `gKeyboard` is null (any caller before the window exists, and the tests); in practice no compiler faults on it, since no member of the object is read. | Use the static directly. Test 11 pins the result with a null `gKeyboard`; it does not fail on the old code. |
| `llwindowwin32.cpp` `WM_INPUT` | The raw input was read into a 1024-byte stack buffer sized by the size query, whose only guard was an `llassert` (gone in a release build): a bigger packet was a stack overflow. The buffer was a `U8` array cast to `RAWINPUT*` (alignment). The mouse speed was read uninitialised when `SystemParametersInfo` failed. | `alignas(RAWINPUT)`; the size must be one the buffer holds before the data call; `speed` has a default. Read-checked only. |
| `llwindowwin32.cpp` `WM_IME_REQUEST` | `result` was returned without a value when `handleImeRequests` said no: a garbage return value to Windows. | Zero, and only returned when the request was handled; otherwise `DefWindowProc`. Read-checked only. |
| `llwindowwin32.cpp` IME composition (`handleCompositionMessage`) | The clause list size was a `LONG` compared with an unsigned size: a negative error value passed the check and the loop read far outside the buffer. The attribute loop had no bound on the offsets it read. | Signed check; the loop stops at the size. Read-checked only. |
| `llwindowwin32.cpp` IME reconversion (`find_context`, `IMR_RECONVERTSTRING`) | The focus position and length from the application were used in `substr` without clamping: a start past the end throws `std::out_of_range` inside the window procedure (terminates the viewer). | Clamped into the text. Read-checked only. |
| `llwindowwin32.cpp` `WM_COPYDATA` | The data was copied as `cbData` bytes without a terminator and the receiver (`LLViewerWindow::handleDataCopy`) reads it as a C string; a null `lpData` was not checked. The copy was owned by a raw pointer that leaked when the work item never ran. | Copy of `cbData + 1` bytes, zero-terminated, in a `shared_ptr` the lambda owns. Read-checked only. |
| `llwindowwin32.cpp` `WM_DEVICECHANGE` | `l_param` read without a null check for the arrival and removal events. | Guard. Read-checked only. |
| `llwindowwin32.cpp` `WM_PAINT`, `WM_SETFOCUS`, `WM_MOUSEWHEEL`, `WM_MOUSEHWHEEL`, `WM_MOVE`, `WM_SIZE` | These read `window_imp->mWindowHandle` (a member the main thread writes in `recreateWindow` and `close`) instead of the `h_wnd` the message came for: a torn read on another thread; `GetUpdateRect` failure left `update_rect` uninitialised. | `h_wnd` everywhere in these handlers (`updateWindowRect` takes the window as a parameter); `update_rect` zeroed. Read-checked only. |
| `llwindowwin32.cpp` `moveWindow`, `setTitle`, `flashIcon`, `allowLanguageTextInput`, `setCustomIcon`, `maximize`, `setSizeImpl(LLCoordScreen)` (its restore step), `bringToFront`, `focusClient`, and the `glReady` post in `createContext` | The lambdas posted to the window thread captured `this` and read `mWindowHandle`, `mWindowThread` and `mWindowTitle` on that thread. They can run after `close()` or after the window is deleted (the window thread outlives the window by design: `wakeAndDestroy` detaches it). | Each lambda captures the thread object (`self`) and the values it needs by copy, and reads `self->mWindowHandleThrd`. This is the pattern `recreateWindow` already used. Read-checked only. |
| `llwindowwin32.cpp` constructor, `setTitle`, `recreateWindow` (`mWindowTitle`, `mWindowClassName`) | Fixed-size `WCHAR` buffers: 50 characters for an empty title or class name, 256 otherwise, and `setTitle` wrote up to index 255 (and `mbstowcs(..., 255)` into the 50-character buffer): a heap overflow on any `setTitle` after an empty-title construction. A failed `mbstowcs` result (`(size_t)-1`) was also used as a length, and `mbstowcs` in the C locale garbled a UTF-8 title. | Both are `std::wstring` now, converted from UTF-8 with `ll_convert<std::wstring>`; empty gives `L"OpenGL Window"`; no fixed size, no truncation, no `delete[]`. The strings are read on the main thread only (constructor, `setTitle`, `recreateWindow`); the window thread gets copies (the lambda captures by value). The class name string outlives the registered class (it is a member of the window object; the class is never unregistered by name). The Firestorm TODO about non-ASCII names in `setTitle` is answered by this. Read-checked only. |
| `llwindowwin32.cpp` `pasteTextFromClipboard` | The clipboard text was handled as a C string with no bound: a clipboard block without a terminator was read past its end. | Bounded by `GlobalSize` with `wcsnlen`. Read-checked only. |
| `llwindowwin32.cpp` `getNativeAspectRatio` | With no resolutions it read `resolutions[-1]`. | Returns 4:3. Read-checked only. |
| `llwindowwin32.cpp` pixel format choice | `wglChoosePixelFormatARB` returns the number of matches, which can exceed the 256 entries of the array; the loop that follows read past it. | Clamped to the array. Read-checked only. |
| `llwindowwin32.cpp` constructor, `SPI_GETMOUSEVANISH` (ctor and `WM_SETTINGCHANGE`) | `SystemParametersInfo` writes a `BOOL` (4 bytes) into the `bool mMouseVanish` (1 byte): a 3-byte overwrite of the members next to it. `mCurrentGamma` and `mMouseMask` were never initialised. | A local `BOOL`; the two members initialised. Read-checked only. |
| `llwindowwin32.cpp` `getSystemUISize`, `checkDXMem` | The `GetProcessDpiAwareness` result was not checked and `dpi_awareness` was uninitialised; `QueryVideoMemoryInfo` result unchecked with `info` uninitialised; `rect` uninitialised. | Initialised, results checked, fall back to the known VRAM figure. Read-checked only. |
| `lldragdropwin32.cpp` `DragEnter` | A null `GlobalLock` result was dereferenced, and the dropped text was read as a C string with no bound. | Guard; `strnlen` bounded by `GlobalSize`. Read-checked only. |
| `lldxhardware.cpp` `get_wstring` | When `GetProp` failed or the value had a type the switch does not handle, the output buffer was left uninitialised and `get_string` read it as a C string. A null `BSTR` was passed to `wcsncpy`. `%d` was used for an unsigned long. | The buffer starts empty, null `BSTR` handled, `%lu` and `%ld`. Read-checked only. |
| `lldxhardware.cpp` `getDriverVersionWMI` | `bstrVal` of a `VARIANT` was read without checking `vt == VT_BSTR` (a controller with no driver version has a null value: a null dereference). | Skip a controller whose caption or version is not a string. Read-checked only. |
| `llwindowsdl2.cpp` `mSurface` (constructor, `getSize`, `convertCoords`, `destroyContext`) | The pointer was never initialised and is set only in fullscreen mode and on a resize event, so in a window that had not been resized it was a garbage pointer read by `getSize` and by every coordinate conversion (mouse motion). `destroyContext` left it pointing at a surface SDL frees with the window. | Initialised to null, reset in `destroyContext`; `getSurfaceSize` (new private helper) uses the surface if there is one and the size of the SDL window otherwise, so a window that has not been resized yet still has a size. Read-checked only. |
| `llwindowsdl2.cpp` `filterSelectionClearRequest` | A `SelectionClear` event was read through the `xselectionrequest` member of the `XEvent` union (type confusion): the `selection` atom it compared is at another offset, so it never matched and the clipboard text was not released when another program took the selection. | `xselectionclear`. Read-checked only. |
| `llwindowsdl2.cpp` `setSelectionText`, `setMinSize`, `x11_set_urgent`, `makeContextCurrent`, `destroySharedContext`, `createSharedContext`, `getPosition` | No null checks: a null `Display` (Wayland, or after `destroyContext`), a null result of `XAllocSizeHints` and `XAllocWMHints`, a null shared context (the render worker in `llvertexbuffer.cpp` does not check what `createSharedContext` returned), a null window, and uninitialised `x`, `y`. | Guards. Read-checked only. |
| `llwindowsdl2.cpp` `makeSDLCursorFromBMP` | The byte offset into the cursor bitmap was an `unsigned char`: it wrapped for a cursor larger than 16 by 16 (the cursor files are 32 by 32: offsets up to 127, but a 64 by 64 cursor wraps). A null result of `SDL_CreateRGBSurface` was used. | `int`; null checked. Read-checked only. |
| `llwindowsdl2.cpp` `FL_FindLocale` logging | `locale->country` and `locale->variant` can be NULL and were streamed to the log (UB for a `const char*`). | Guarded. Read-checked only. |
| `lllinuxzink.h` `activate` | `dlerror()` returns NULL when no error is pending, and `std::string = NULL` is undefined behaviour. | Guard. Read-checked only (`tests/linux_zink_loader_test.cpp` covers the loader; it needs a GLX display and is not built by this PR). |
| `llwindowsdl2.cpp` `spawnWebBrowser` | The protocol whitelist was a substring test (`find(...) != npos`): `javascript:x#http:` or any URL that contains `http:` anywhere passed, and the string goes to `launch_url.sh`. The Windows build tests for a prefix (`== 0`). | Prefix, like Windows. Read-checked only. |

## Leaks

| Where | What went wrong | Fix |
|---|---|---|
| `llwindowwin32.cpp` `Post` | When `PostMessage` failed (queue full or the window gone) the heap `std::function` handed to it was never freed. | Deleted on failure. Read-checked only. |
| `llwindowwin32.cpp` `copyTextToClipboard` | The `HGLOBAL` leaked when `GlobalLock` or `SetClipboardData` failed (the system owns it only after `SetClipboardData` succeeds). | `GlobalFree` on those paths. Read-checked only. |
| `lldragdropwin32.cpp` `init` | Re-creating the window (fullscreen toggle) registered a new drop target without releasing the old one, and the `OleInitialize` count was never balanced. | Every `init` releases the old target (`releaseTarget()`) after the new `OleInitialize()` and balances the previous `init`'s `OleUninitialize()`; `teardown()` (revoke, release, `OleUninitialize` when `init` initialised OLE) runs in the destructor and in `reset`. Read-checked only. |
| `lldxhardware.cpp` `getDriverVersionWMI` | Four paths left WMI objects unreleased (the enumerator and the current object when a property query failed), and the early returns after `CoInitializeEx` failed called `CoUninitialize` without a matching call or skipped it. | Local guards pair `CoInitializeEx` with `CoUninitialize` and release the locator, the services, the enumerator and the current object on every path. Read-checked only. |
| `lldxhardware.cpp` `getDisplayInfo` | `CoUninitialize` was called whatever `CoInitializeEx` returned (after `RPC_E_CHANGED_MODE` it tears down the thread's other apartment). `release_version` was uninitialised. | Only after a success; zeroed. Read-checked only. |
| `llwindowsdl2.cpp` `destroyContext` | `SDL_GL_DeleteContext(mContext)` was never called: the main OpenGL context leaked on every `switchContext` and at exit. Callers checked: `destroyContext` runs from the destructor, `close` and `switchContext` on the main thread; worker threads use their own shared contexts (`createSharedContext`), which are not affected. | Deleted after `shutdownGL` and before the video subsystem is closed. Read-checked only. |
| `llwindowsdl2.cpp` `createSharedContext` | The small struct leaked when the context could not be created. | Deleted. Read-checked only. |
| `llwindowsdl2.cpp` `getSelectionText` | The property data was not freed when the owner answered with an empty property. | Freed in every case. Read-checked only. |
| `llwindowsdl2.cpp` `makeSDLCursorFromBMP` | The loaded surface leaked when the width is not a multiple of 8. | Freed. Read-checked only. |

## Races

| Where | What went wrong | Fix |
|---|---|---|
| `llwindowwin32.cpp` the lambdas listed under "Crashes" (window-thread lambdas that capture `this`) | The window can be closed or deleted while its queue still holds work that reads its members. | See above. |
| `llwindowsdl2.cpp` `exec_cmd` | After `fork()` the child of a multithreaded process called `freopen` and the logger, which take locks another thread may have held at the fork: a deadlock in the child (the parent waits for it forever). Also `waitpid` was not retried after `EINTR`. | The child uses only `open`, `dup2`, `close`, `execv`, `_exit`; the parent logs the failure from the exit status and retries `waitpid`. Read-checked only. |

## Other

| Where | What went wrong | Fix |
|---|---|---|
| `lldragdropwin32.cpp` `init` | `NOERROR != OleInitialize` treated `S_FALSE` ("already initialised on this thread") as a failure: after the first window of a process (any fullscreen toggle or restart of the window) drag and drop was dead. | `FAILED(...)`. Read-checked only. |
| `llwindowsdl2.cpp` `grab_property` | `SDL_WaitEvent` has no timeout: the 1 second deadline was only tested after an event arrived, so a selection owner that never answers (a hung application holding the clipboard) froze the viewer until some event came. | `SDL_WaitEventTimeout` with the time that is left. Read-checked only. |
| `llwindowsdl2.cpp` `SDL_MOUSEMOTION` | `event.button.x/y` was read for a motion event. The two members sit at the same offsets, so nothing changes at run time: a type-punning cleanup. | `event.motion`. Read-checked only. |
| `llwindowwin32.cpp` `Post`, `recreateWindow` | When `PostMessage` failed in `recreateWindow` the work item was freed (after the leak fix) but the promise was never set, so `future.get()` blocked the main thread for good. Only `recreateWindow` calls `Post` (checked). | `Post` returns whether it posted, and copies an lvalue functor instead of moving it; on failure `recreateWindow` posts the same work to the window thread's work queue (the path used when there is no old window). Read-checked only. |
| `llwindowwin32.cpp` `recreateWindow` | `updateWindowRect` was called with the member `mWindowHandle` that the main thread has not set yet at that point (it is set after `future.get()`), so it always failed and `mRect` stayed stale for the new window. | It takes the window as a parameter and gets `self->mWindowHandleThrd`: `mRect` is now really updated (a visible change: anything that reads it right after the window is created sees the real rect). Read-checked only. |
| `llwindowwin32.cpp` `setDPIAwareness`, `getSystemUISize`, `checkDXMem` | `LoadLibrary` for `shcore.dll` and `d3d11.dll` searched the application folder first. | `LoadLibraryEx(..., LOAD_LIBRARY_SEARCH_SYSTEM32)`: a copy of these DLLs in the application folder is no longer loaded (nobody should ship one; Windows provides both). Read-checked only. |
| `llwindowsdl2.cpp` `createSharedContext` | The "tickle" resize (size minus one, then back) that works around blocky fonts on the login screen runs only when `getSize` succeeds. | With the fix to `getSize` above it now succeeds in a window that has not been resized yet, so the tickle now runs there too (it was skipped or read garbage before). Behaviour change on Linux; the owner should look at the login screen in world. |

## API notes

Things that need a change of interface or of a caller outside `indra/llwindow`; none is done in part 1.

- `LLWindow::setMinSize` now grows a window that is smaller than the limits (see the first row). The two callers in `llviewerwindow.cpp` already pass the limits they want; nothing to change, but it is a visible change of behaviour at start.
- `createSharedContext()` can return null and `LLGLWorkerThread` (`llvertexbuffer.cpp`) does not check it. The window side is safe now (null accepted by `makeContextCurrent` and `destroySharedContext`), but the worker will then run without a context. The caller should fail the thread start.
- `WM_IME_REQUEST` is answered on the window thread against `mPreeditor`, which the main thread owns (text editing code). A real fix needs the window thread to ask the main thread and wait; that changes the threading contract of `LLPreeditor`.
- A pending window-procedure call can still hold a `window_imp` while the main thread deletes the window after `close()` (the user data is cleared first, but a call already past that point holds the pointer). The fix is to give the window a shared lifetime (reference count) that the thread holds; that changes the ownership of `LLWindow`.
- `gGLManager.mVRAM` is written from the window thread in `checkDXMem` and read by the render thread (a plain data race on an integer).
- `getDirectInput8()` returns an object `LLWindowWin32` creates and never releases; the caller cannot know it is shared.
- `RegisterDeviceNotification` in the constructor is called with a null window handle (the window does not exist yet): it always fails. Needs the registration to move after window creation.
- `captureMouse()` calls `SetCapture` on the main thread for a window the window thread owns: Windows ignores it. The capture would have to be done on the window thread.
- `openFile` passes any path to `ShellExecuteEx` with the "open" verb: the caller must vet the file.
- `mMessageQueue.pushFront` can block the window thread when the main thread stalls.
- `LoadLibrary(L"opengl32.dll")` in the constructor is left as it is: it uses the normal search path, which finds a bundled copy first. Whether a bundled `opengl32.dll` is intended is a question for the build owner.
- The static `driver_version` in `getDriverVersionWMI` is not per vendor and not thread safe; the one caller (`llappviewer.cpp`) calls it once, with one vendor.
- `llcommon`'s `wstring_wstring_length_from_utf16_length` and `utf16str_wstring_length` take signed offsets without a lower bound (outside this library).

Found, not fixed in part 1 (judgement, not safety): `afterDialog` in the SDL window calls `SDL_SetWindowFullscreen(mWindow, 0)` to "restore" fullscreen; `getSupportedResolutions` removes duplicates with `&&` where the test reads like `||`; the fullscreen refresh-rate choice uses an unsigned subtraction; `checkDXMem` has a nested `mIsIntel` test and a dead branch for other vendors; the SDL core profile has no fallback below 4.0 where the Windows path steps down to 3.x; the lazy statics of `getCursorFromString` are not thread safe.

## For part 2 (dead code and style)

Nothing here was changed.

- `llwindowsdl.cpp`, `llkeyboardsdl.cpp` and their headers (the SDL 1 implementation): compiled only `if (USE_SDL1)` in `indra/llwindow/CMakeLists.txt`. A search of the repository for `USE_SDL1` finds it only in `indra/cmake/LLWindow.cmake` and in that `CMakeLists.txt`; no cache entry, preset, workflow or script sets it. SDL 1 also needs `directfb`, `fusion` and `direct`, which no build has. `llwindowsdl.h` is used only to forward to `llwindowsdl2.h` (`#ifdef LL_SDL2`).
- The `if (SOLARIS)` block in `CMakeLists.txt` lists `llwindowsolaris.cpp` and `.h`, which do not exist. `LL_SOLARIS` branches in `llwindowsdl2.cpp` (`exec_cmd`) and elsewhere are never compiled.
- `llwindowmesaheadless.cpp` and `.h`: built only with `BUILD_HEADLESS`; the line in `indra/cmake/Variables.cmake` that turns it on is commented out, and `INSTALL_PROPRIETARY` guards it. No build sets it.
- `llwindowmacosx.cpp`, `llkeyboardmacosx.*`, `llwindowmacosx-objc.*`: not built or compiled by the Windows and Linux CI (the macOS build is being turned into a FreeBSD build); not read in part 1.
- Style: the clang-tidy and MSVC baseline entries in `.github/analysis/baseline/llwindow.json` are the style families (naming, `NULL`, C casts, braces, magic numbers); they belong to part 2 together with the `gDebugWindowProc` switches and the stale `<FS:...>` comments.
- `llwindowmacosx.cpp` `spawnWebBrowser` (about line 1923) has the same substring test of the URL whitelist (`find(...) != npos`) that was fixed in `llwindowsdl2.cpp`. Not edited: the macOS build is not built or compiled by any CI job here.
- The one-off leak of an old drop target when a window is re-created is closed by `LLDragDropWin32::init` (it releases the previous target after the new `OleInitialize`); the drop target is not reset before the old window is destroyed, which is harmless: `RevokeDragDrop` on a destroyed window just fails.

## Part 2: dead code and style

No behaviour change. Every removal below was searched by name over the whole tree (`git grep -I` over `indra/`, `scripts/`, `.github/`, `autobuild.xml`, `indra/cmake`, `viewer_manifest.py`, the settings, XUI and command-line `.xml` files and LEAP code), as well as by build.

### Removed

| What | Lines | Proof it was unused |
|---|---|---|
| `llwindowsdl.cpp`, `llkeyboardsdl.cpp` (the SDL 1 window and keyboard) | 3049 + 323 | Compiled only `if (USE_SDL1)`. `USE_SDL1` appears only in `indra/cmake/LLWindow.cmake` and `indra/llwindow/CMakeLists.txt`; no workflow, preset, script, `autobuild.xml` entry or cache sets it. `LLWindow.cmake` defines `LL_SDL2=1` in the other branch, which every build takes, so `#ifdef LL_SDL2` in the two forwarder headers was always true. The SDL 1 classes share their names with the SDL 2 ones (`LLWindowSDL`, `LLKeyboardSDL`), so the names were checked in the remaining sources: every hit is the SDL 2 code. |
| `llwindowsdl.h`, `llkeyboardsdl.h` | 267 + 60 | Both only did `#ifdef LL_SDL2 #include "llwindowsdl2.h"` / `"llkeyboardsdl2.h"` and carried the SDL 1 declarations in the `#else`. The five includers (`llwindow.cpp`, `llwindowsdl2.cpp` twice, `newview/llappviewerlinux.cpp`, `newview/llfilepicker.cpp`) now include the `...sdl2.h` header directly (two one-line edits outside llwindow). |
| `USE_SDL1` branch of `indra/cmake/LLWindow.cmake` and of `indra/llwindow/CMakeLists.txt` | 21 | As above. Also drops the link libraries `SDL directfb fusion direct`, which no build had. |
| `llwindowmesaheadless.cpp`, `.h` and the `LL_MESA_HEADLESS` branches of `llwindow.cpp`, `llwindowwin32.cpp` | 78 + 123 + 15 | Built only by `if (BUILD_HEADLESS)` (a `llwindowheadless` library). `BUILD_HEADLESS` is set nowhere: the only line that sets it (`indra/cmake/Variables.cmake`, under `INSTALL_PROPRIETARY`) is commented out, and no workflow, preset, script or `autobuild.xml` mentions `BUILD_HEADLESS`, `llwindowheadless` as a target, `LL_MESA` or `OSMesa`. `LL_MESA_HEADLESS` is defined only by the two `BUILD_HEADLESS` blocks (`llwindow` and `llrender`). `LLWindowMesaHeadless` is named only in `llwindow.cpp` (removed). Nothing selects it at run time: the factory chooses by `#if`, not by a setting or option. The `llrender` and `llappearance` `BUILD_HEADLESS` blocks and the `LL_MESA_HEADLESS` tests in `llrender/llgl.cpp` are in other libraries and stay for their parts. The runtime "headless" mode (`LLWindowHeadless` and the `HeadlessClient` setting) is a different thing, is used by the tests, and stays. |
| `if (SOLARIS)` block of `CMakeLists.txt` | 8 | Listed `llwindowsolaris.cpp` and `.h`, which do not exist, and no build defines `SOLARIS`. `LL_SOLARIS` in the guard of `exec_cmd` in `llwindowsdl2.cpp` is dropped (`#if LL_LINUX`); nothing defines `LL_SOLARIS`. |
| Commented-out SDL 1 lines in `indra/cmake/LLWindow.cmake` (`LL_SDL=1`, `use_system_binary(SDL)`, `use_prebuilt_binary(SDL)`) | 6 | `SDL` (1.x) is named nowhere else; the live branch uses `SDL2`. |
| Two `#if 0` blocks in `llwindowwin32.cpp` | 22 | A REALTIME priority class experiment ("keep it in your back pocket") and a `sleep(1)` in the window thread loop. Dead by construction. |
| Total | 4027 deleted, 27 added over the dead-code commit | |

### Kept, with the reason

- Dead `!LL_MESA_HEADLESS` guards remain outside llwindow: `newview/llfilepicker.cpp` (lines 1302, 1395), `newview/lldirpicker.cpp` (257), `newview/llfloaterjoystick.cpp` (4), `newview/llviewerjoystick.cpp` (8) and `llrender/llgl.cpp`. They go with the newview and llrender parts.
- `gDebugWindowProc` and the `DebugWindowProc` setting: read by `llappviewer.cpp`, toggled by a debug menu item in `llviewermenu.cpp`.
- `LLWindowHeadless`, `LLKeyboardHeadless` and `LLSplashScreenHeadless`: used when `use_gl` is false (`HeadlessClient`) and by the `llwindow_safety` test.
- The macOS files and the `LL_DARWIN` branches: not built, untouched by decision (the macOS build is becoming a FreeBSD build). The substring URL whitelist in `llwindowmacosx.cpp` `spawnWebBrowser` is still a note.
- Zink (`lllinuxzink.h` and its test): its own removal PR.
- `doc/vulkan/gl-source-inventory.csv` still lists `llwindowsdl.cpp` and `llwindowmesaheadless.cpp`; it is an inventory of a past state and was not edited.

### Style

One commit per family, each tagged `(style)` so the `codegen` job checks that the compiled code is identical: `modernize-use-override` (the SDL 2 window and keyboard and the headless keyboard; `getFullscreen` and `restoreGLContext` of `LLWindowSDL` are not virtual in `LLWindow` and stay without it), `modernize-use-nullptr`, `modernize-redundant-void-arg`, `modernize-use-using`, `modernize-use-auto`, `modernize-return-braced-init-list`. Lines that no Linux translation unit compiles were left as they were (the `codegen` job cannot prove them): the `U16` key handlers and `handleModifier` (macOS) in `llkeyboardheadless.h`, `ll_try_gtk_init(void)` (`LL_GTK`) and `typedef U16 NATIVE_KEY_TYPE` (non-SDL 2). Only files that the Linux analysis build compiles were touched, so `codegen` can prove them: the Windows files (`llwindowwin32.cpp`, `llkeyboardwin32.cpp`, `lldragdropwin32.cpp`, `lldxhardware.cpp`) are left as they are, since no Linux build can prove a style edit there. Families that can change code (`use-default-member-init`, `use-equals-default`, `loop-convert`, `use-ranges`, `unnecessary-value-param`, `use-emplace`) are left for a later part, as in `llmessage`.

Deviation from `doc/clean/plan.md` ("Two pull requests per subsystem"): `override` is in `(style)` commits here, although the plan lists it with the families that can change code. A wrong `override` is a compile error, never a silent change, and the `codegen` job shows identical output. The four default-member-init edits (and the `LLWindow.cmake` comment removal) are untagged commits, checked by reading, and not baselined. Not restyled for lack of a Linux translation unit: the `U16` key handlers, `handleModifier`, `ll_try_gtk_init(void)`, `typedef U16 NATIVE_KEY_TYPE` and the font-list `#else` branch (see the notes).

### Notes (behaviour, not changed)

- `llwindow.cpp` `LLSplashScreen::create` returns `nullptr` on SDL and `OSMessageBox` still has an `#error` for platforms with none of the window systems; both are as before.
- One line stays unrestyled because no configuration compiles it: the `#else` branch of `LLWindow::getDynamicFallbackFontList` in `llwindow.cpp` (`return std::vector<std::string>();`, unreachable on Windows, Linux and macOS). The same branch of `getDisplaysResolutionList` is compiled on Linux and is now `return {};`.

### Baseline

`.github/analysis/baseline/llwindow.json` shrinks: clang-tidy 217 -> 50 findings (47 -> 29 baseline entries: 18 gone, none raised, none reduced), MSVC 16 unchanged, ASan 0, TSan 0. The nullptr commit exposed four `modernize-use-default-member-init` findings (a `NULL` in a constructor initialiser list hides them: `LLKeyboard::mCallbacks`, `LLWindow::mSupportedResolutions`, `LLWindowSDL::Lock_Display` and `Unlock_Display`); they are fixed in an untagged commit, not baselined.
