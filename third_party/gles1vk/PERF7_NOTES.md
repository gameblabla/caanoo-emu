# gles1vk 3.1-perf7 notes

This revision targets the movie-compositing regression after `3.1-perf6`: the movie texture is visible through the Vulkan path, but the game/HUD graphics that should appear over it are not visible.

Diagnosis:

- The perf5 log showed the movie section as four queued GPU draws per frame with a 320x240 / 307200-byte texture update and no CPU rasterization. The old path then fell back to framebuffer presentation (`queued=4 cpu_fallback=0`), which explained the black movie frame.
- Perf6 fixed that by allowing mixed queued pipelines, so the movie is now visible.
- The remaining symptom is consistent with the dynamic fullscreen movie texture being submitted after the overlay draws in the queued Vulkan compositor, covering the overlay. The CPU/compat path effectively treats that dynamic video plane as a background.

Changes:

- Added per-texture shadow-write serials.
- At swap/present time, detect a newly updated fullscreen texture matching the logical framebuffer size, i.e. the 320x240 RGBA movie frame path.
- When detected, submit that dynamic fullscreen draw first in the queued Vulkan render pass, preserving the original order of all other draws afterward. This makes the movie a background plane and keeps HUD/note/UI graphics visible on top.
- The heuristic is enabled by default and can be disabled for conformance/debugging with:

```sh
G1VK_DISABLE_VIDEO_BACKGROUND_REORDER=1
```

- With `G1VK_LOG_FASTPATH=1`, the compositor prints a line when this path is active:

```text
gles1vk-fastpath: queued compositor drew dynamic fullscreen video background before N overlay draw(s)
```

- Revision banner is now `3.1-perf7`.

Expected result:

- Movie remains visible.
- Graphics/HUD/note overlays should render over the movie again.
- The movie section should remain on the queued Vulkan path rather than reverting to CPU raster or framebuffer-present fallback.
