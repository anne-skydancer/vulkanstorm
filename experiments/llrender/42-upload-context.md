<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 42. Check shared GL uploads on the worker thread

The [M5 display guard](../../indra/llwindow/llwindowgl46.h) admits the
presentation context. Texture and media uploads use a separate shared
context. A non-null handle alone could previously enable both queues even
when the worker failed to bind it. The renderer and GPU profiler could then
run without a current context.

## Startup and shutdown

[LLImageGL](../../indra/llrender/llimagegl.cpp) initially disables both
routes. The existing controls are `RenderGLMultiThreadedTextures` and
`RenderGLMultiThreadedMedia`. If neither is requested or the GL version
fails the existing upload threshold, no thread starts. The
[thread pool](../../indra/llcommon/threadpool.cpp) accepts a configured
width override. Zero workers would leave the queue undrained and multiple
workers would compete for one context, so either case now selects the
display thread.

1. The display thread creates the share. The new worker binds it, checks
   the actual current context and drawable, initializes its thread-local
   renderer and only then creates its Tracy context.
2. The display thread waits once at startup for that result. Only success
   publishes the requested routes to [texture](../../indra/newview/llviewertexture.cpp)
   and [media](../../indra/newview/llviewermedia.cpp) producers. There is no
   per-upload handshake. Startup still depends on the driver returning.
3. If creation, launch, binding or renderer setup fails, the worker queue
   closes and any launched thread joins. The existing display-thread
   routes take over. When launching fails before any worker exists, the
   display thread disposes of the unused share.
4. On normal shutdown the worker drains accepted jobs, shuts down its
   renderer, detaches the shared context and deletes it. Application shutdown
   can close the pool first. The [derived destructor](../../indra/llrender/llimagegl.h)
   also closes it before destroying any state the worker may still use.
   Image cleanup clears both route flags before deleting the worker.
5. A texture can still arrive after the queue closes. If `postTo` returns
   false, the caller releases any debug copy, puts the request on the normal
   display queue once, and releases the reference reserved for the callback.
   The [caller test](proof/upload_post_test.cpp) compiles the actual scheduling
   function with and without thread checks and exercises both accepted and
   rejected posts. It assumes an accepted job can still deliver its callback.
   Loss of the main reply queue after acceptance remains a separate case.

On [Windows](../../indra/llwindow/llwindowwin32.cpp) the existing single
attempt to share the primary context's requested version stays in place.
M5 also verifies the worker's actual 4.6 core profile. A worker has no
presentation requirements. On [SDL2](../../indra/llwindow/llwindowsdl2.cpp),
creating a second context temporarily changes the display thread's binding.
The viewer now checks restoration before handing over the share. A failed
restore discards the share and attempts to recover the display. If the
display itself remains unavailable, initialization stops because neither
route can safely use GL. The SDL2 version ladder and existing window-size
workaround remain in place.

## Regression controls

Run `python -B experiments/llrender/proof/upload_context.py` from the
repository root on Windows with the M1 GL headers and MSVC or MinGW.
The [runner](proof/upload_context.py) compiles the viewer's worker class,
startup, cleanup, WGL bind and release, SDL2 shared-context methods, and
thread launch and join loops. The [fixture](proof/upload_context.cpp)
uses real threads with a small queue, controlled renderer and profiler
hooks, and scripted settings and failures.

Both compilers passed on the RTX 5070 Ti with driver 621.47. Fifteen WGL
cases covered disabled uploads, per-route selection, zero and excess workers,
creation, launch and bind failures, a wrong drawable, a compatibility
context, renderer rejection and exceptions, early pool shutdown and direct
cleanup. Each case wrote one texel exactly once and verified its bytes on
the original context after completion. The native cases use a hidden window
and real shared textures. Fifteen scripted SDL2 cases and an additional
unrecoverable display failure checked the SDL branches. No Linux driver,
media plugin, live region, or frame timing was tested by this fixture.
Its explicit GPU waits and readbacks are confined to the test.
