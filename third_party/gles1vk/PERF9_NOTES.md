# gles1vk 3.1-perf9 notes

This build targets the title-screen/prompt slowdown observed with the Vulkan backend at large host window sizes.

Observed pattern from prior profiler logs: after the movie/video section, frames could still fall back to the framebuffer-present path even when all GLES draws were queued as GPU draws. On scaled/high-DPI windows that path converted the 320x240 logical framebuffer into a full swapchain-sized CPU image before upload. In the worst captured case it copied about 31 MB/frame and spent about 26 ms/frame in framebuffer conversion, which explains 26-29 FPS on otherwise trivial UI screens.

Changes:

- Added a fast framebuffer-presentation path for scaled windows. Instead of CPU-resampling the logical framebuffer to the swapchain size, it uploads the logical framebuffer once as a small 320x240 texture and draws a fullscreen/aspect-correct Vulkan quad. This keeps fallback presentation on the GPU and avoids large 2K/4K CPU copies.
- Deferred per-present fence waits by default. Vulkan presentation now relies on the render-finished semaphore for QueuePresent and waits for the command fence only before the command buffer is reused. Set `G1VK_IMMEDIATE_SUBMIT_WAIT=1` to restore the old immediate wait behavior for comparison.
- Added `G1VK_DISABLE_FAST_FB_PRESENT=1` to disable the new fast framebuffer texture-present path for A/B testing.
- Updated revision banner to `3.1-perf9`.

Expected profiler difference:

- Bad scaled-window fallback frames should no longer report `framebuffer_copies=1/31211520b` or `fb_convert=25ms+`.
- With `G1VK_LOG_FASTPATH=1`, the new path reports `gles1vk-fastpath: fast framebuffer texture present 320x240 -> ...`.
