# gles1vk 3.1 perf3 notes

This build targets the second RhythmosPlay profile log.

The slow runtime section is no longer texture upload or swapchain bound. The log shows many frames with all draws on the CPU fallback path, for example frames with `gpu=0`, `cpu=4..6`, full 320x240 framebuffer copies, and `raster` around 70-110 ms. The only remaining fast-path rejection in that log is `texture-env/missing`.

Changes in this build:

- The window Vulkan fast path now accepts enabled texture unit 0 when the bound texture object is missing or incomplete.
- A genuinely missing/deleted non-zero texture object now follows the CPU rasterizer behavior and ignores the texture unit rather than forcing a fallback.
- An incomplete/default texture object is treated as the CPU rasterizer's virtual white texel, and the GLES1 texture environment is folded into vertex colors before queueing the Vulkan draw.
- The virtual-white path now handles `GL_MODULATE`, `GL_REPLACE`, `GL_DECAL`, `GL_ADD`, `GL_BLEND`, and general `GL_COMBINE` state for unit 0.
- `G1VK_PROFILE_EVENTS=1` now logs detailed state for each fast-path rejection: caps, texture enable/binding, level-0 definition, texture env/combine operands, alpha test, and blend state. This is intended to make the next log actionable if any path still falls back.

Expected result:

The post-intro alpha/transparent overlay frames should stop showing repeated `fallback_reasons texture-env/missing=N`. The important target is that the slow section moves from `gpu=0 cpu=4..6 raster=70..110ms framebuffer_copies=1/307200b` to mostly or entirely GPU queued draws with `raster=0.000ms`.

Run with:

```sh
G1VK_PROFILE=1 \
G1VK_PROFILE_INTERVAL=1 \
G1VK_PROFILE_EVENTS=1 \
G1VK_LOG_FASTPATH=1 \
LD_LIBRARY_PATH=/path/to/gles1vk-3.1-perf3/build:$LD_LIBRARY_PATH \
./your_game 2>&1 | tee gles1vk-perf3.log
```

If it is still slow, the new `gles1vk-profile-event: fastpath_skip ...` lines will include the exact state that rejected the draw.
