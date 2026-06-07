# gles1vk 3.1-perf19 notes

## Targeted issue

`profile1.log` shows the title/prompt slowdown happens with CPU fallback disabled and no CPU rasterization:

- `cpu=0`
- `raster=0`
- `framebuffer_copies=0`
- slow section: repeated 2 MiB texture uploads per frame (`tex_gpu=2/2097152b` or nearby)

That means the remaining title/prompt slowdown is not the old software renderer path. It is texture upload churn.

## Fixes

### 1. Avoid false dirty FBO texture uploads

The FBO attachment path previously marked the attached color texture dirty after every FBO draw call, even when CPU fallback drawing had been disabled and no CPU framebuffer pixels changed. With `G1VK_DISABLE_CPU_FALLBACKS=1`, unsupported no-window/FBO draws can be skipped deliberately; marking the FBO texture dirty in that case caused unchanged 512x512 texture shadows to be uploaded every frame.

`g1vk_fbo_mark_bound_attachments_dirty()` now checks the framebuffer dirty rectangle. It only marks the texture dirty if CPU raster/clear actually changed the aliased FBO storage. It also propagates the dirty rectangle to the texture level instead of blindly marking the whole level.

### 2. Skip dirty texture uploads when no shadow pixels changed

A texture can become `gpu_dirty` for reasons other than changed pixels. The Vulkan upload path now tracks the texture shadow-write serial uploaded to the GPU. If a texture is marked dirty but the shadow serial and dirty rectangles show no changed pixels, the queued Vulkan presenter clears the dirty flag without uploading the image again.

This specifically targets `gpu_uploads=2/2097152b` frames that occur with `tex_shadow=0.000ms`, where gles1vk was uploading large textures even though no new shadow texture pixels had been recorded.

### 3. Benchmark/RenderDoc Makefile cleanup

`make bench` now makes clear that the standalone titlepath benchmark is pbuffer/no-window in this source tree. Use `make bench-game GAME='...'` for the actual WSI/Gamescope command.

The RenderDoc Makefile helper now uses the current `renderdoccmd capture --capture-file ...` spelling rather than the older `-o` form.

## Expected profile change

The slow title/prompt section should stop repeatedly reporting large texture uploads with no shadow writes, e.g.:

```text
gpu_uploads=2/2097152b
tex_shadow=0.000ms
tex_gpu=5..12ms
```

If large uploads remain, the next log should be checked for accompanying `texture shadow_uploads` and `tex_shadow` values. If shadow writes are nonzero, the game is genuinely rewriting those textures; if they stay zero, another non-pixel dirty source remains.
