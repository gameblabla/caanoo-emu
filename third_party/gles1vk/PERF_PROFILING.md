# gles1vk runtime performance profiling

This tree adds low-overhead runtime attribution intended for real games, not just synthetic tests.

## Build

```sh
make clean
make -j$(nproc)
```

Use the generated `build/libEGL.so.1` and `build/libGLESv1_CM.so.1` in the same way as the previous gles1vk build.

## Run a game with profiling

Recommended first pass:

```sh
G1VK_PROFILE=1 \
G1VK_PROFILE_INTERVAL=60 \
G1VK_LOG_FASTPATH=1 \
LD_LIBRARY_PATH=/path/to/gles1vk/build:$LD_LIBRARY_PATH \
./your_game 2>&1 | tee gles1vk-profile.log
```

For a short capture with per-draw fast-path rejection lines:

```sh
G1VK_PROFILE=1 \
G1VK_PROFILE_INTERVAL=1 \
G1VK_PROFILE_EVENTS=1 \
G1VK_LOG_FASTPATH=1 \
LD_LIBRARY_PATH=/path/to/gles1vk/build:$LD_LIBRARY_PATH \
./your_game 2>&1 | tee gles1vk-profile-verbose.log
```

Send back the resulting `gles1vk-profile.log` or `gles1vk-profile-verbose.log`.

## What the lines mean

`gles1vk-profile: frames=...` summarizes each interval. Important fields:

- `wall`: elapsed interval time.
- `swap`: time spent inside `eglSwapBuffers`.
- `draws`, `gpu`, `cpu`: total draw calls, Vulkan-window queued draws, and CPU fallback raster draws.
- `staged_client`: bytes read from client arrays, useful for client-array churn.
- `gpu_uploads`: host-visible Vulkan buffer uploads.

`gles1vk-profile: time ...` breaks down likely bottlenecks:

- `stage`: client/VBO array normalization into canonical vertices.
- `lower`: index decode and primitive lowering, for example strips/fans to triangles.
- `raster`: CPU fallback rasterization. If this dominates, the game is missing the Vulkan fast path.
- `vk_queue`: time spent queueing draw data for the Vulkan fast path.
- `gpu_buffer`: host-visible buffer creation/mapping/copy time.
- `tex_shadow`: GLES texture upload/decode/canonical CPU texture storage time.
- `tex_gpu`: Vulkan texture image/sampler/descriptor upload time.
- `fb_convert`: CPU framebuffer-to-swapchain byte conversion.
- `fb_upload`: upload of the CPU framebuffer to the swapchain staging buffer.
- `acquire`, `submit_wait`, `queue_present`, `wait_idle`: presentation/synchronization costs.

`gles1vk-profile: fallback_reasons ...` shows why draws missed the Vulkan path:

- `fixed-function`: lighting, fog, depth/stencil, culling, point sprite, or similar state forced CPU correctness rasterization.
- `texture-env/missing`: unsupported texture env mode or missing texture storage.
- `multi-texture`: more than unit 0 was enabled.
- `alpha-test`, `topology`, `blend-factor`, `color-mask`, `wide-line`, `point-size`, `clip-plane`: specific unsupported fast-path states.

## Runtime switches

- `G1VK_PROFILE=1`: enable interval summaries.
- `G1VK_PROFILE_INTERVAL=N`: print every N `eglSwapBuffers` calls. Use 60 for normal runs, 1 for short captures.
- `G1VK_PROFILE_EVENTS=1`: print per-draw fast-path rejection events.
- `G1VK_LOG_FASTPATH=1`: keep the existing fast-path/fallback diagnostic lines.
- `G1VK_PRESENT_WAIT_IDLE=1`: restore the old explicit `vkQueueWaitIdle` after fast-path presents. By default this build avoids that extra stall.
- `G1VK_DISABLE_VULKAN_DRAWS=1`: force CPU correctness path for comparison.
