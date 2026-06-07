# perf16 title/prompt performance pass

The profile.log title/prompt section was no longer CPU-bound: frames showed `cpu=0`, `raster=0`, and no framebuffer copies. The dominant backend cost was repeated texture upload work while drawing only a handful of quads, for example repeated frames with ~2 MiB of texture GPU uploads and several milliseconds in `tex_gpu`/`gpu_buffer`.

Changes:

- Added a one-second FPS line when `G1VK_PROFILE=1` is enabled.
- Added deferred dirty-texture upload for queued Vulkan window draws. Reusable dirty textures are now queued immediately, then uploaded once at `eglSwapBuffers` inside the same command buffer as the draw pass.
- Batched all dirty queued textures into a single staging buffer and single Vulkan submit instead of one blocking one-shot transfer submit per dirty texture.
- Reused the texture staging buffer across frames instead of creating/freeing a staging buffer and memory object per upload.
- Added content hashing for dirty textures; if the CPU shadow contents match the last uploaded image, the texture is marked clean without a Vulkan image copy.

Diagnostics:

- Set `G1VK_IMMEDIATE_TEXTURE_UPLOADS=1` to restore the old immediate one-shot texture upload behavior for A/B testing.
- With `G1VK_LOG_FASTPATH=1`, batched uploads print:
  `gles1vk-fastpath: batched N dirty texture upload(s) in queued present, bytes=...`

Expected profile change:

- `tex_gpu` should drop significantly in the title/prompt section.
- `gpu_buffer` should drop because texture staging buffer allocation is no longer repeated.
- `gpu_uploads` may still report bytes copied, but the expensive per-texture fence/submit path should be gone.
