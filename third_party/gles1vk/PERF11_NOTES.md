# gles1vk 3.1-perf11 notes

This revision targets the remaining title/prompt-screen slowdown after perf10.

Changes:

- Keeps perf10's regression fix: WSI submit-fence waits are safe by default.
- Optimizes the fast framebuffer texture presenter further: the 320x240 fallback framebuffer texture is now updated inside the same command buffer used for presentation after the first allocation, instead of using a separate one-shot texture upload submit/fence every frame.
- Reuses the static presentation quad vertex/index buffers instead of re-uploading them every frame.
- Adds Vulkan fast-path coverage for real-texture `GL_ADD` texture environment, mapped to the existing add+alpha-modulate shader path. This is a common GLES1 2D fade/overlay path and avoids CPU raster fallback when prompt/title overlays use GL_ADD.
- Updated revision banner to `3.1-perf11`.

A/B switches retained:

```sh
G1VK_DISABLE_FAST_FB_PRESENT=1
G1VK_DEFER_SUBMIT_WAIT=1
```
