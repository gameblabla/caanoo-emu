# gles1vk performance log findings and patch notes

Input log: `perf_log.txt` from the Rhythmosplay/Caanoo run with `G1VK_PROFILE=1`, `G1VK_PROFILE_INTERVAL=1`, `G1VK_PROFILE_EVENTS=1`, and `G1VK_LOG_FASTPATH=1`.

## Findings

The slow part is not generic EGL swap or Vulkan presentation. Until the gameplay-like section, most frames stay on the Vulkan queued fast path with `cpu=0` and `raster=0.000ms`.

Two bottlenecks appeared in the log:

1. Repeated full texture GPU uploads even when there was no CPU-side texture upload in that frame. Example pattern:
   `tex_shadow=0.000ms`, but `tex_gpu=14-32ms` and `gpu_uploads=5-9/5-9MB` per frame. This strongly implies state churn marked textures dirty without changing texture pixels, most likely repeated `glTexParameteri` calls with values that were already set.

2. At frame 1246 and onward, all visible work falls off the Vulkan fast path and into the CPU rasterizer. The log shows per-frame `cpu=4`, `gpu=0`, `raster=70-95ms`, a full `framebuffer_copies=1/307200b`, and stable fallback reasons: `texture-env/missing=3 alpha-test=1`.

## Changes in this build

### Avoid redundant texture invalidation

`glTexParameteri(GL_TEXTURE_MIN_FILTER)`, `GL_TEXTURE_MAG_FILTER`, `GL_TEXTURE_WRAP_S`, `GL_TEXTURE_WRAP_T`, and `GL_GENERATE_MIPMAP` now mark the texture dirty only when the value actually changes.

This should remove repeated full Vulkan texture reuploads caused by games that set the same sampler state every draw/frame.

### Fast-path missing/undefined texture state

The CPU rasterizer samples undefined/missing textures as white. The Vulkan draw path previously treated this as unsupported and fell back to CPU. The Vulkan fast path now handles unit-0 missing/undefined texture state exactly for these texture env modes:

- `GL_MODULATE`: white texture is a no-op.
- `GL_REPLACE`: output becomes white.
- `GL_DECAL`: RGB becomes white while alpha remains primary alpha.
- `GL_ADD`: RGB saturates to white while alpha remains primary alpha.
- `GL_BLEND`: RGB becomes texture-env color while alpha remains primary alpha.
- default `GL_COMBINE` state where white texture is equivalent to no-op modulation.

Real sampled textures still use the existing shader-supported modes, `GL_MODULATE` and `GL_REPLACE`, so unsupported real texture-env combinations remain CPU fallback for correctness.

### Fast-path constant-alpha alpha test

The Vulkan path now handles alpha test without fragment discard when the post-env vertex alpha is constant across the draw. If the constant alpha passes, the draw is queued normally; if it fails, the draw is skipped without forcing a framebuffer CPU fallback. Real textured alpha-test still only uses the existing safe sprite approximation for `alpha > 0` plus SRC_ALPHA-style blending.

## What to look for in the next log

The intended result is that the slow section no longer reports:

- `cpu=4 gpu=0`
- `raster=70-95ms`
- `framebuffer_copies=1/307200b`
- `fallback_reasons texture-env/missing=3 alpha-test=1`

If there are still fallbacks, send the new log with:

```sh
G1VK_PROFILE=1 \
G1VK_PROFILE_INTERVAL=1 \
G1VK_PROFILE_EVENTS=1 \
G1VK_LOG_FASTPATH=1
```

The remaining fallback reasons will now be narrower and should point to the next unsupported GLES1 fixed-function feature.
