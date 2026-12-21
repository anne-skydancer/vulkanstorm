<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Renderer optimization TODO

## 1. Flexiprims animated by region wind appear to lag

- [ ] **Open · Reported 21 December 2026.** Flexible prims appear slow to respond to region wind. The delay has not yet been measured. Separate a late response to a gust from motion that advances in visible steps.

### How to isolate the delay

1. Replay the same change in wind velocity against identical flexible prims. Keep flexibility, tension, drag and gravity fixed. Include a prim with zero wind sensitivity as a control. Compare close and distant views, then repeat under scene loading.
2. On one timeline, record when the viewer decodes the region wind, when each prim samples it, when the simulated tip moves, when the geometry is rebuilt and when the new shape first appears on screen. Compare the tip trajectory with Firestorm 7.2.5 using the same inputs.
3. Check small projected sizes, long frames and a prim returning to view. Record how often the viewer skips an update, how long a rebuild waits and whether the simulation discards elapsed time.

### Where to look

[Wind decoding](../indra/newview/llvlmanager.cpp) feeds [the region wind field](../indra/newview/llwind.cpp).
[Object updates](../indra/newview/llviewerobjectlist.cpp) call
[`LLVolumeImplFlexible::updateClass`](../indra/newview/llflexibleobject.cpp).
The existing scheduler uses projected area and `RenderFlexTimeFactor` to spread work over 1–32 ticks of a 60 Hz clock.
At the longest interval, about 533 ms can pass between scheduled updates.
The simulation caps a single elapsed step at 200 ms. Check whether these conditions coincide in the affected scene before attributing the lag to either one.

### Done when

- [ ] Identify the first stage where a reproducible delay appears. Report median and p95 wind-to-display delay, the largest gap between visible updates and the CPU and GPU cost per frame before and after the fix.
- [ ] Verify that nearby and distant flexiprims follow the wind smoothly, preserve their intended damping and return to view without a jump. Keep the existing frame budgets, batching and shader behavior intact.
