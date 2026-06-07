# gles1vk 3.1-perf4 notes

This revision adds a colored startup banner and targets the remaining slow path seen in `perf_log3.txt`.

Startup banner:

```text
gles1vk: revision 3.1-perf4 built <compiler __DATE__ __TIME__>
```

The banner uses ANSI color and is printed once per process when a gles1vk context is created.

Performance change:

`perf_log3.txt` shows the non-intro slowdown is no longer upload or presentation bound. The late frames are CPU fallback frames, normally 4-6 fallback draws per frame, with the fallback reason `texture-env/missing`. The detailed profile-event state is a real 512x512 RGBA texture with GLES1 `GL_COMBINE` state:

- RGB combine: `GL_ADD`
- Alpha combine: `GL_MODULATE`
- RGB sources: `GL_TEXTURE`, `GL_PREVIOUS`
- Alpha sources: `GL_TEXTURE`, `GL_PRIMARY_COLOR`
- Alpha test: enabled, `GL_GREATER`/`GL_GEQUAL`, reference 0

perf4 adds Vulkan fast-path support for that exact alpha-transparency idiom:

```text
rgb = clamp(texture.rgb + primary.rgb, 0, 1)
alpha = texture.a * primary.a
```

When alpha test is `> 0`, perf4 uses a fragment shader variant that discards zero-alpha fragments instead of forcing the whole frame through the CPU rasterizer. This is intended to remove the `texture-env/missing` fallback from the slow section.

If a later log still falls back, keep `G1VK_PROFILE_EVENTS=1`; the `fastpath_skip` line is still the decisive diagnostic.
