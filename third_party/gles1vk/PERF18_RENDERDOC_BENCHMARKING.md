# perf18 RenderDoc and benchmark pass

This revision adds a local benchmark harness for the Rhythmos/Caanoo title-screen pattern and a Makefile workflow for RenderDoc captures.

## What the uploaded `profile1.log` showed

The slow section is not a CPU fallback. It has `cpu=0`, `raster=0`, and no framebuffer copies. The drop to roughly 26-29 FPS correlates with two 512x512 RGBA texture uploads every frame, i.e. 2,097,152 bytes per frame. The average slow-frame `tex_gpu` time in the supplied log is about 5-6 ms, with spikes above 10 ms.

## Performance changes in perf18

1. Host upload buffers are persistently mapped instead of mapped/unmapped on every upload.
2. Upload buffers prefer `HOST_VISIBLE | HOST_CACHED` memory when the driver exposes it. This is important on discrete GPUs where host-coherent memory can be uncached and slow for multi-megabyte memcpy traffic.
3. Non-coherent cached upload memory is flushed with `vkFlushMappedMemoryRanges`.
4. Reused upload buffers now grow geometrically instead of being recreated for small size changes.
5. RGBA and RGB texture upload conversion paths now have direct row-copy fast paths.
6. Large full-texture upload hashing is disabled by default above 256 KiB. You can override this with `G1VK_TEXTURE_UPLOAD_HASH_BYTES=N`; set `0` to disable content hashing entirely.

Useful A/B switches:

```sh
G1VK_FORCE_COHERENT_UPLOAD_MEMORY=1   # use old-style coherent upload memory preference
G1VK_TEXTURE_UPLOAD_HASH_BYTES=0      # disable full-upload hashing entirely
G1VK_TEXTURE_UPLOAD_HASH_BYTES=2097152 # allow hashing up to 2 MiB
G1VK_IMMEDIATE_TEXTURE_UPLOADS=1      # disable deferred/batched texture uploads
```

## Benchmark targets

Build all examples and benchmarks:

```sh
make clean
make -j$(nproc)
make examples
```

Run the synthetic title/prompt workload:

```sh
make bench-titlepath
```

The benchmark emulates the observed hot path: two 512x512 RGBA texture updates per frame, 11 blended/texture-env draws, clear, and swap. You can tune it:

```sh
G1VK_BENCH_FRAMES=1800 \
G1VK_BENCH_UPLOADS=2 \
G1VK_BENCH_QUADS=11 \
G1VK_BENCH_TEX_W=512 \
G1VK_BENCH_TEX_H=512 \
make bench-titlepath
```

Run the existing simple pbuffer benchmark:

```sh
make bench-pbuffer
```

Run both local benchmarks:

```sh
make bench
```

Run the actual game for a timed profiling sample:

```sh
make bench-game GAME='./your_game args' BENCH_SECONDS=20
```

Summarize a profile log:

```sh
make bench-log LOG=profile1.log
```

## RenderDoc targets

Capture the synthetic title benchmark:

```sh
make renderdoc-bench
```

Capture the game:

```sh
make renderdoc-game GAME='./your_game args'
```

This writes capture files under `renderdoc/`.

If the command-line hook does not capture the Vulkan work, use the Vulkan layer activation path instead:

```sh
ENABLE_VULKAN_RENDERDOC_CAPTURE=1 \
G1VK_PROFILE=1 \
G1VK_PROFILE_INTERVAL=1 \
G1VK_LOG_FASTPATH=1 \
LD_LIBRARY_PATH=/path/to/gles1vk/build:$LD_LIBRARY_PATH \
./your_game
```

Then press F12 at the title/prompt screen. Open the resulting `.rdc` capture in `qrenderdoc`.

## What to inspect in RenderDoc

For the title/prompt slowdown, inspect one of the slow frames and check:

1. Whether there are two large `vkCmdCopyBufferToImage` calls targeting 512x512 textures.
2. Whether the copy source is a single combined staging buffer or separate uploads.
3. Whether the staging buffer memory type is cached or coherent-only.
4. Whether texture uploads occur before the draw pass in the same command buffer.
5. Whether the frame has around 8-11 small draw calls after the uploads.
6. Whether GPU time is actually spent in transfer, fragment work, or present/vblank.

