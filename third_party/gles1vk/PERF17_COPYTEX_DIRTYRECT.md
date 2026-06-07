# perf17 notes

`profile1.log` showed the remaining title/prompt slowdown was not CPU raster fallback:
CPU fallback was zero, framebuffer copies were zero, and the bad section repeatedly uploaded two full 512x512 RGBA textures per frame.  The missing time was consistent with framebuffer-to-texture feedback/copy work plus full texture re-upload, not with primitive rasterization.

Changes in this revision:

- Added dirty rectangles to texture shadow levels.
- `glCopyTexImage2D` now reuses an existing same-size level instead of reallocating it every call.
- `glCopyTexImage2D` and `glCopyTexSubImage2D` now use row/span copies from the RGBA framebuffer instead of per-pixel helper calls for RGBA/RGB cases.
- Repeated same-geometry `glCopyTexImage2D` only marks the in-bounds framebuffer source area dirty.  This avoids uploading the unchanged black/default border of 512x512 feedback textures when the logical framebuffer is only 320x240.
- The batched Vulkan texture-upload path now uploads dirty rectangles for reusable single-level textures instead of always uploading the entire texture image.
- CopyTex paths now contribute to `tex_shadow` profiling so future logs reveal framebuffer-copy-to-texture CPU time directly.

Expected profile change in the title/prompt section:

- The repeated `texture ... gpu_uploads=2/2097152b` should fall substantially, typically toward the actual 320x240 copied region size rather than two full 512x512 uploads.
- If the game still updates two feedback textures every frame, some upload traffic remains, but it should no longer be full-texture traffic.
