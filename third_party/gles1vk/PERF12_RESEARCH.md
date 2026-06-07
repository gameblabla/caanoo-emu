# PERF12 fallback audit

This pass audited `draw_is_simple_vulkan_candidate()` and the upload/queue path for cases that were being sent to CPU raster even though Vulkan can implement them exactly for GLES1 2D content.

## Implemented safe replacements

1. **Single active non-zero texture unit**
   - Old behavior: if only texture unit 1+ was enabled, the draw was rejected as `nonzero-texture-unit-only` because the Vulkan shader only reads attribute location 2 from `texcoord[0]`.
   - New behavior: if exactly one texture unit is enabled, any unit index is accepted. The active unit's transformed texcoord is copied into shader slot 0 during queueing. This is exact for the single-texture GLES1 pipeline because disabled earlier units do not alter `previous` color.

2. **Non-full `glColorMask`**
   - Old behavior: any non-RGBA color mask forced CPU fallback.
   - New behavior: accepted on Vulkan. The pipeline cache already keys by `colorWriteMask`, so Vulkan can implement this exactly.

3. **More real-texture `GL_COMBINE` mappings**
   - Added exact mappings to existing Vulkan shader paths for:
     - `COMBINE RGB=MODULATE(texture, primary/previous), A=MODULATE(texture, primary/previous)` -> standard modulate shader.
     - `COMBINE RGB=REPLACE(texture), A=REPLACE(texture)` -> replace preprocessing over modulate shader.
     - `COMBINE RGB=REPLACE(texture), A=MODULATE(texture, primary/previous)` -> new fast op using modulate shader with RGB forced to white and alpha preserved.
   - Existing optimized paths for `GL_MODULATE`, `GL_REPLACE`, `GL_ADD`, and the Rhythmos hot `COMBINE ADD + alpha MODULATE` remain.

## Left as CPU fallback intentionally

These are not safe to approximate without more Vulkan infrastructure or shader variants:

- Real multitexture with two or more sampleable texture units.
- `GL_DECAL` and `GL_BLEND` real-texture env modes, because they require fragment shader formulas involving texture alpha or env constant mixing.
- `GL_SUBTRACT`, `GL_ADD_SIGNED`, `GL_INTERPOLATE`, and DOT3 combine cases for real textures, unless reduced to one of the exact shader forms above.
- Lighting, fog, point sprite, wide lines, point-size arrays, stencil/depth paths on the WSI fast path.
- Arbitrary alpha-test on real textures. Only the existing safe/explicit cases remain fast.

## Diagnostics to check next

Run with:

```sh
G1VK_PROFILE=1 G1VK_PROFILE_INTERVAL=1 G1VK_PROFILE_EVENTS=1 G1VK_LOG_FASTPATH=1
```

The intended improvement is fewer `fallback_reasons` entries for:

- `nonzero-unit`
- `color-mask`
- `texture-env/missing`

If `texture-env/missing` remains dominant, the detailed `fastpath_skip` line now needs to be read for the exact `comb_rgb`, `comb_a`, sources, operands, and scale.
