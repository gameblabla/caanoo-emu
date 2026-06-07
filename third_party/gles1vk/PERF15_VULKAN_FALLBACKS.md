# gles1vk 3.1-perf15 Vulkan fallback implementation pass

This revision converts the previously listed no-CPU diagnostic fallback classes from pure warnings into Vulkan-backed paths where the current WSI renderer can represent them.

Implemented/expanded:

- `glDrawTex*OES`: the Vulkan path now uses the same queued compositor path as normal textured draws instead of the older narrow unit-0-only MODULATE/REPLACE gate. It now supports non-zero texture units, scissor, alpha-test cases handled by the queued path, color masks, and additional texture env states already supported by the draw fast path.
- non-fast-path `glClear` on the window surface: color clears that are not eligible for direct render-pass clear can be represented as a Vulkan clear quad with the GLES clear color, scissor, and color mask state. Depth/stencil clears still update the logical framebuffer state; they have no swapchain-visible attachment in the current WSI render pass.
- `eglSwapBuffers` CPU framebuffer-presentation fallback: the no-CPU mode no longer substitutes a black/clear frame. It uses the Vulkan logical-framebuffer texture presenter, so this path is Vulkan presentation instead of a skipped/unimplemented warning.
- `glDrawArrays` / `glDrawElements`: the already-queued Vulkan path remains the primary implementation, with the broader fast paths added in perf12/perf13. Unsupported arbitrary fixed-function state is still left as unimplemented rather than approximated silently.

Remaining warnings in `G1VK_DISABLE_CPU_FALLBACKS=1` should now correspond to genuinely unsupported fixed-function behavior, not these wrapper fallback classes themselves.
