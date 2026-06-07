# gles1vk 3.1-perf14 no-CPU-fallback diagnostics

This build adds an explicit diagnostic mode:

```sh
G1VK_DISABLE_CPU_FALLBACKS=1
```

When enabled, the Vulkan window backend no longer invokes the CPU rasterizer or
CPU framebuffer-present fallback for unsupported drawing. Instead it prints a
warning and skips the unsupported operation:

```text
gles1vk-unimplemented: CPU fallback disabled; skipped glDrawArrays/glDrawElements reason=... draw=... warning=...
```

Covered fallback sites:

- `glDrawArrays` / `glDrawElements` CPU raster fallback.
- `glDrawTex*OES` CPU rectangle fallback.
- non-fast-path `glClear` window fallback notification.
- `eglSwapBuffers` CPU framebuffer presentation fallback.

For `eglSwapBuffers`, if a queued Vulkan presentation cannot be used while CPU
fallbacks are disabled, gles1vk presents a Vulkan clear instead of uploading the
CPU framebuffer. This keeps the swapchain moving and makes the missing operation
visible in logs without hiding it behind the CPU renderer.

This mode is intentionally not conformant. It is for profiling and Vulkan
backend development only: missing visuals indicate unimplemented Vulkan paths.
