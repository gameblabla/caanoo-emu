# gles1vk 3.1-perf6 notes

This build targets the movie/transparent-section failure seen in the perf5 log.

## Diagnosis

perf5 was queuing the movie/game draws on the GPU (`gpu=4 cpu=0` around the first decoded movie frame), but `eglSwapBuffers` then rejected queued-draw presentation and fell back to presenting the CPU framebuffer.  Since the CPU framebuffer had not rasterized those GPU-only draws, the movie path showed a black screen while CPU-forced mode still worked.

The proximate cause was the queued Vulkan renderer requiring every textured draw in a frame to share one texture-env pipeline. The movie/game frame mixes texture-env states, so preflight rejected the frame even though the individual draws were supported.

## Changes

- Added a small per-window Vulkan graphics pipeline cache keyed by topology, blend state, color mask, texture-env shader variant, and swapchain format.
- Queued-draw presentation now supports mixed simple/textured and mixed texture-env draws in a single frame.
- `submit_queued_draws` selects the proper cached pipeline per draw instead of assuming one textured pipeline for the whole frame.
- Reused Vulkan texture images for same-size dynamic texture updates. This avoids destroying/recreating image, memory, view, sampler, and descriptor state every video frame.
- Revision banner is now `3.1-perf6`.

## Expected result

During the movie section, the log should stop showing repeated:

```
gles1vk-fastpath: framebuffer-present fallback frame queued=4 cpu_fallback=0
framebuffer_copies=1/307200b
```

The movie frame should be presented via queued Vulkan draws instead of the stale CPU framebuffer.
