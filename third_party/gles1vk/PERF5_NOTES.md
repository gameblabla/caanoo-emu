# gles1vk 3.1-perf5 notes

`perf_log4(2).txt` showed that the remaining pathological frames still fell back to the CPU renderer:

- `gpu=0 cpu=6`
- `raster` roughly 78-85 ms per frame
- full `framebuffer_copies=1/307200b`
- `fallback_reasons texture-env/missing=6`

The `fastpath_skip` state revealed the missed texture environment mode:

```text
env=GL_COMBINE
combine_rgb=GL_ADD
combine_alpha=GL_MODULATE
src_rgb=GL_TEXTURE / GL_CONSTANT / GL_CONSTANT
src_alpha=GL_TEXTURE / GL_PREVIOUS / GL_CONSTANT
op_rgb=GL_SRC_COLOR / GL_SRC_COLOR / GL_SRC_ALPHA
op_alpha=GL_SRC_ALPHA / GL_SRC_ALPHA / GL_SRC_ALPHA
alpha_func=GL_GREATER alpha_ref=0
blend=GL_SRC_ALPHA / GL_ONE_MINUS_SRC_COLOR
```

`perf4` only handled the `GL_TEXTURE + GL_PREVIOUS` variant.  `perf5` handles the logged `GL_TEXTURE + GL_CONSTANT` variant on the Vulkan path by copying `GL_TEXTURE_ENV_COLOR.rgb` into the queued vertex color and using the existing texture-plus-color shader.  Primary alpha is preserved for `texture.a * previous.a`, and the alpha-test-zero shader variant is still used.

This is a general GLES1 combine lowering, not a game-specific texture-name or draw-count special case.
