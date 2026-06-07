# gles1vk 3.1-perf13 research pass

This pass audits additional CPU fallback gates and moves only exact or provably no-op cases to the Vulkan path.

References checked:

- Khronos OpenGL ES 1.1 specification for fixed-function texture environment semantics.
- Khronos OpenGL glTexEnv reference for COMBINE source/operand semantics.
- Vulkan color blend attachment documentation for exact color-write-mask and blend-factor support.

Implemented fast-path expansions:

1. Stale/identity extra texture units.
   Multiple enabled texture units no longer force CPU fallback when all but one are missing/incomplete/default white textures using identity GL_MODULATE. This is common in GLES1-era engines that leave texture units enabled between sprite batches.

2. Reversed ADD/alpha MODULATE source ordering.
   GL_COMBINE RGB=GL_ADD and ALPHA=GL_MODULATE is now accepted when GL_TEXTURE appears in either source slot, not only source 0. This is exact for SRC_COLOR/SRC_ALPHA operands because ADD and MODULATE are commutative for these arguments.

3. COMBINE RGB=MODULATE, ALPHA=REPLACE(TEXTURE).
   The Vulkan MODULATE shader can represent this exactly by forcing vertex alpha to 1.0 before queueing.

4. COMBINE RGB=ADD, ALPHA=REPLACE(TEXTURE).
   The existing ADD shader can represent this exactly by forcing vertex alpha to 1.0. GL_CONSTANT RGB addends are folded into queued vertex RGB as before.

5. GL_DECAL for textures with no alpha channel.
   When level 0 has an implicit opaque alpha channel, DECAL reduces to RGB=texture and A=primary. The Vulkan MODULATE shader can express that exactly by forcing vertex RGB to white and preserving vertex alpha.

6. No-op fixed-function caps.
   CULL_FACE no longer blocks non-triangle draws. POINT_SPRITE no longer blocks non-point draws. DEPTH_TEST is accepted when it is GL_ALWAYS with depth writes disabled. STENCIL_TEST is accepted when it is GL_ALWAYS and all stencil ops are GL_KEEP.

Still intentionally CPU-only:

- Real multi-texture with two or more meaningful sampled textures.
- GL_BLEND texture env and GL_DECAL with RGBA textures, because they require new fragment shaders or dual-source behavior to be exact.
- DOT3, INTERPOLATE, SUBTRACT, ADD_SIGNED for real textures.
- Arbitrary alpha test on real textures except the existing alpha > 0 shader path.
- Fog, lighting, wide lines, and point-size expansion.

Lavapipe validation:

This container has libvulkan but no installed Mesa Lavapipe ICD (`mesa-vulkan-drivers` is not installed and no `lvp` ICD JSON is present). The Vulkan smoke therefore reports `vk_ready: no`; the build and non-WSI smoke tests pass, but live Lavapipe execution could not be confirmed in this environment.
