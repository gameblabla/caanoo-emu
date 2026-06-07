# gles1vk 3.1-perf8 notes

This revision addresses a visual regression visible when comparing the gles1vk and Mesa screenshots: UI/game textures were visibly nearest-sampled/blocky under the Vulkan fast path.

## Change

The Vulkan texture sampler now treats the GLES1 default `GL_NEAREST_MIPMAP_LINEAR` min filter as linear when only level 0 exists. This matches the observed Caanoo/Pollux/Mesa behavior for normal single-level 2D assets and avoids blocky minified UI textures.

Explicit `GL_NEAREST` is still honored. Explicit `GL_LINEAR`, `GL_LINEAR_MIPMAP_NEAREST`, and `GL_LINEAR_MIPMAP_LINEAR` already mapped to Vulkan linear filtering and remain unchanged.

## Strict mode

For conformance experiments, restore literal mipmapped-nearest Vulkan behavior with:

```sh
G1VK_STRICT_MIPMAP_MIN_FILTER=1
```

## Revision

The colored startup banner is now `3.1-perf8`.
