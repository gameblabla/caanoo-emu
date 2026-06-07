# gles1vk

`gles1vk` is a self-contained C11 OpenGL ES 1.x-to-Vulkan layer for Linux. It is not based on ANGLE or Mesa. The project owns the GLES state tracker, builds with a plain Makefile, and dynamically loads the system Vulkan loader at runtime.

This is still an early implementation. It now has a GLES 1.1 state tracker, VBO/client-array normalization, CPU texture storage, a minimal internal EGL ABI, observable pbuffer rendering, and Vulkan device/queue/command-buffer bootstrap infrastructure. The old X11/XPutImage window bootstrap has been removed. Window surfaces are now described through self-contained XCB or Wayland native descriptors and are routed only through Vulkan WSI surface creation. Vulkan WSI swapchain ownership, acquire/present plumbing, CPU-fallback framebuffer upload to swapchain images, a direct transfer clear/present path, a render-pass-backed Vulkan clear path over swapchain framebuffers, and an initial hardware graphics pipeline for simple colored triangle-list draws are now implemented. Full fixed-function Vulkan draw emission is not complete yet.

## Performance profiling build notes

This tree includes runtime attribution for real game captures. Set `G1VK_PROFILE=1` to emit interval summaries, `G1VK_PROFILE_INTERVAL=1` for one line per presented frame, and `G1VK_PROFILE_EVENTS=1` for per-draw fast-path rejection events. See `PERF_PROFILING.md` for the exact command lines and field meanings. Fast-path presents no longer force an unconditional `vkQueueWaitIdle`; set `G1VK_PRESENT_WAIT_IDLE=1` to restore that older behavior for comparison.

## Current implementation

- Builds `libGLESv1_CM.so.1`, `libGLESv1_CM.so`, `libEGL.so.1`, and `libEGL.so` with a plain Makefile.
- C11 source only.
- No ANGLE or Mesa dependency.
- No X11/Xlib dependency and no `libX11.so` runtime loader.
- No Vulkan SDK header dependency; the required Vulkan ABI subset is declared in `src/vk_min.h`.
- Runtime dynamic loading of `libvulkan.so.1` through `dlopen`/`vkGetInstanceProcAddr`.
- Vulkan backend bootstrap when a compatible ICD is available:
  - instance extension enumeration
  - opportunistic enablement of `VK_KHR_surface`, `VK_KHR_xcb_surface`, and `VK_KHR_wayland_surface`
  - physical-device and graphics queue-family selection
  - device extension enumeration
  - opportunistic enablement of `VK_KHR_swapchain`
  - logical device and queue creation
  - host-visible buffer allocation/upload
  - transient command pool
  - reusable primary command buffer
  - fence-backed one-shot submit helpers
- Vulkan WSI native-window path:
  - self-contained `G1VK_NativeWindow` descriptor in `include/EGL/egl.h`
  - `G1VK_NATIVE_PLATFORM_XCB` for `xcb_connection_t*` + `xcb_window_t`
  - `G1VK_NATIVE_PLATFORM_WAYLAND` for `wl_display*` + `wl_surface*`
  - `eglCreateWindowSurface` accepts a pointer to `G1VK_NativeWindow`
  - `eglCreatePlatformWindowSurfaceEXT` forwards to the same descriptor path
  - WSI surface creation uses `vkCreateXcbSurfaceKHR` or `vkCreateWaylandSurfaceKHR`
  - `vkGetPhysicalDeviceSurfaceSupportKHR` is queried for the selected queue family
  - surface capabilities, surface formats, and present modes are queried
  - `VkSwapchainKHR` creation/destruction for WSI window surfaces
  - swapchain image enumeration and image-view creation
  - acquire/present semaphore creation and destruction
  - synchronous acquire/upload/present path in `eglSwapBuffers` using `vkAcquireNextImageKHR`, `vkCmdCopyBufferToImage`, and `vkQueuePresentKHR`
  - render-pass-backed simple color-clear path for WSI surfaces using `VkRenderPass`/`VkFramebuffer` and `vkCmdBeginRenderPass` without CPU framebuffer upload
  - first Vulkan graphics pipeline path for one simple colored triangle-list draw per frame
  - static SPIR-V shader modules for position/color passthrough with GLES-to-Vulkan Y correction
  - `VkPipelineLayout`/`VkPipeline` creation and teardown per swapchain format/render pass
  - dynamic viewport/scissor, vertex buffer binding, index buffer binding, and `vkCmdDrawIndexed` emission
  - transfer clear fallback using `vkCmdClearColorImage`
  - CPU fallback framebuffer conversion to swapchain format (`R8G8B8A8` or `B8G8R8A8`)
  - bottom-left GLES framebuffer origin converted to top-down WSI presentation order
- GLES error queue and thread-local current context.
- EGL 1.4-style bootstrap entry points:
  - `eglGetDisplay`
  - `eglGetPlatformDisplayEXT`
  - `eglInitialize` / `eglTerminate`
  - `eglQueryString`
  - `eglBindAPI` / `eglQueryAPI`
  - `eglGetConfigs` / `eglChooseConfig` / `eglGetConfigAttrib`
  - `eglCreateContext` / `eglDestroyContext`
  - `eglCreatePbufferSurface` / `eglCreateWindowSurface` / `eglCreatePlatformWindowSurfaceEXT` / `eglDestroySurface`
  - `eglMakeCurrent`
  - `eglSwapBuffers` / `eglSwapInterval`
  - `eglQuerySurface`
  - `eglGetCurrentDisplay` / `eglGetCurrentContext` / `eglGetCurrentSurface`
  - `eglGetProcAddress`
- Pbuffer CPU framebuffer fallback:
  - RGBA8 color storage
  - float depth storage
  - 8-bit stencil storage
  - `glClear` writes the current pbuffer fallback
  - `glReadPixels(..., GL_UNSIGNED_BYTE, ...)` reads from the current read surface
  - `glDrawArrays` / `glDrawElements` rasterize into pbuffers on the CPU fallback path
- Matrix stacks for modelview, projection, and per-active texture matrix.
- Float and fixed-point matrix entry points for the implemented transform API.
- VBO lifecycle and CPU shadow storage:
  - `glGenBuffers`
  - `glBindBuffer`
  - `glBufferData`
  - `glBufferSubData`
  - `glDeleteBuffers`
  - `glIsBuffer`
  - `glGetBufferParameteriv`
- Client-array state for vertex, normal, color, and texture coordinate arrays.
- `glActiveTexture` and `glClientActiveTexture` for four texture units.
- Texture object lifecycle, CPU texture storage, and Vulkan texture resources for basic 2D unsigned-byte textures:
  - `glGenTextures`
  - `glBindTexture`
  - `glTexParameteri` / `glTexParameterf` / `glTexParameterx`
  - vector texture parameter wrappers and texture parameter queries
  - `glTexImage2D`
  - `glTexSubImage2D`
  - `glCopyTexImage2D`
  - `glCopyTexSubImage2D`
  - `glGenerateMipmapOES` and `GL_GENERATE_MIPMAP` CPU mipmap generation
  - `glDeleteTextures`
  - `glIsTexture`
  - Vulkan-side RGBA8 texture upload into `VkImage` objects for WSI fast paths
  - `VkImageView` creation across uploaded mip levels
  - `VkSampler` creation from GLES min/mag filter and wrap state
  - combined-image-sampler descriptor set layout/pool/set allocation and descriptor updates
  - per-texture-unit enable state for `GL_TEXTURE_2D`
  - texture matrices are applied during draw staging for each texture coordinate unit
  - CPU fallback composes enabled texture units sequentially using their per-unit texture-env state
  - CPU fallback supports nearest and bilinear texture filtering for unsigned-byte texture levels
  - texture-env and pointer query entry points for compatibility code
  - ETC1 compressed RGB texture upload through `glCompressedTexImage2D` / `glCompressedTexSubImage2D` using CPU ETC1 decode into canonical RGB8 shadow storage
  - `GL_NUM_COMPRESSED_TEXTURE_FORMATS` / `GL_COMPRESSED_TEXTURE_FORMATS` report `GL_ETC1_RGB8_OES`
  - `GL_COMBINE` texture-env state tracking for RGB/alpha combine modes, sources, operands, and RGB/alpha scale
- Pixel unpack/pack alignment via `glPixelStorei`.
- Basic fixed-function render state tracking:
  - enable/disable caps, including `GL_LIGHT0`-`GL_LIGHT7`
  - clear color/depth/stencil
  - viewport and scissor
  - depth func/mask and `glDepthRangef`/`glDepthRangex`
  - stencil func/mask/op and masked stencil clears
  - polygon offset state/fallback for filled triangles
  - color mask
  - blend factors
  - cull face/front face
  - alpha func
  - shade model
  - point size and line width
  - current color and current normal
  - material, light model, and per-light state
  - fog state
- CPU-canonical draw staging:
  - resolves client arrays and VBO-backed arrays
  - converts vertex/color/normal/texcoord data to a fixed float staging vertex format
  - expands unsigned-byte and unsigned-short element indices to 32-bit staging indices
  - lowers `GL_LINE_LOOP`, `GL_LINE_STRIP`, `GL_TRIANGLE_STRIP`, and `GL_TRIANGLE_FAN` into explicit line/triangle index lists
  - uploads staged vertex/index buffers to Vulkan host-visible buffers when Vulkan is available
- CPU pbuffer raster fallback for staged fixed-function draws:
  - `GL_POINTS`, `GL_LINES`, and lowered triangle modes
  - modelview/projection transform and viewport mapping
  - smooth and flat color interpolation
  - depth test/write and depth-range mapping
  - stencil test/update operations (`KEEP`, `ZERO`, `REPLACE`, `INCR`, `DECR`, `INVERT`)
  - polygon offset for filled triangles
  - alpha test
  - blending for the implemented GLES blend factors
  - color mask and scissor test
  - front/back culling
  - per-enabled-unit CPU `GL_TEXTURE_2D` sampling across four texture units, with nearest/linear filtering, classic texture-env modes, and `GL_COMBINE` modes (`REPLACE`, `MODULATE`, `ADD`, `ADD_SIGNED`, `INTERPOLATE`, `SUBTRACT`, `DOT3_RGB`, `DOT3_RGBA`)
  - fixed-function lighting for `GL_LIGHT0` through `GL_LIGHT7`
  - material ambient/diffuse/specular/emission/shininess
  - light model ambient and two-sided state tracking
  - linear, exponential, and exponential-squared fog
  - square CPU fallback for point size and conservative thick-line fallback
  - `GL_OES_point_sprite` coordinate replacement for textured point sprites
  - `GL_OES_point_size_array` per-vertex point sizes from client arrays or VBOs

## Not complete yet

- General Vulkan graphics pipeline coverage. Version 2.5 fast-paths simple WSI draws for untextured color primitives and single-texture unit-0 `GL_MODULATE` primitives. The Vulkan texture path allocates `VkImage`, `VkImageView`, `VkSampler`, descriptor set layouts, descriptor pools, descriptor sets, and uploads RGBA8-converted mip levels through `vkCmdCopyBufferToImage`. Lighting, fog, alpha-test, depth/stencil, culling, multi-draw frames, multi-texture, non-modulate texture env modes, and thick point/line state still use CPU fallback rasterization plus WSI presentation.
- Fixed-function shader generation and pipeline cache for the full GLES1 state space.
- Wayland/XCB convenience window creation. The layer accepts native handles; it does not create windows itself.
- Exact conformance edge cases.

The current pbuffer/window draw path stages canonical data and then uses a CPU fallback rasterizer for points, lines, and triangles. For Vulkan WSI window surfaces, `eglSwapBuffers` now either clears the acquired swapchain image through a render-pass-backed framebuffer path, emits a Vulkan-native graphics draw for simple colored or single-textured point/line/triangle frames, falls back to `vkCmdClearColorImage` when needed, or uploads the fallback framebuffer into the acquired swapchain image with `vkCmdCopyBufferToImage` and presents it through `vkQueuePresentKHR`.

## Build

```sh
make
```

This produces:

```text
build/libGLESv1_CM.so.1
build/libGLESv1_CM.so -> libGLESv1_CM.so.1
build/libEGL.so.1
build/libEGL.so -> libEGL.so.1
```

Build and run the examples:

```sh
make examples
LD_LIBRARY_PATH=build G1VK_LOG_DRAWS=1 ./build/smoke_vbo
LD_LIBRARY_PATH=build G1VK_LOG_DRAWS=1 ./build/smoke_more
LD_LIBRARY_PATH=build ./build/smoke_egl_pbuffer
LD_LIBRARY_PATH=build ./build/smoke_egl_draw
LD_LIBRARY_PATH=build ./build/smoke_egl_lighting_fog
LD_LIBRARY_PATH=build ./build/smoke_egl_copytex_mipmap
LD_LIBRARY_PATH=build ./build/smoke_egl_texture
LD_LIBRARY_PATH=build ./build/smoke_egl_multitex
LD_LIBRARY_PATH=build ./build/smoke_egl_combine
LD_LIBRARY_PATH=build ./build/smoke_egl_stencil_depth
LD_LIBRARY_PATH=build ./build/smoke_egl_fbo
LD_LIBRARY_PATH=build ./build/smoke_egl_etc1
LD_LIBRARY_PATH=build ./build/smoke_egl_drawtex
LD_LIBRARY_PATH=build ./build/smoke_egl_clip_plane
LD_LIBRARY_PATH=build ./build/smoke_egl_point_sprite
LD_LIBRARY_PATH=build ./build/smoke_egl_wsi_descriptor
LD_LIBRARY_PATH=build G1VK_LOG_VULKAN=1 ./build/smoke_vk_backend
```

`smoke_vbo` exercises VBO upload and `glDrawArrays`. `smoke_more` exercises client arrays, indexed drawing, texture object state, fixed-point wrappers, and more render state. `smoke_egl_pbuffer` creates an EGL pbuffer/context, clears it, and verifies the result with `glReadPixels`. `smoke_egl_draw` draws a colored triangle into a pbuffer and verifies rasterized pixels. `smoke_egl_lighting_fog` exercises material state, `GL_LIGHT0`, normals, linear fog, draw, and readback. `smoke_egl_copytex_mipmap` validates framebuffer-to-texture copy and generated mipmap levels. `smoke_egl_texture` validates pbuffer texturing with texture coordinates and `GL_TEXTURE_ENV_MODE=GL_MODULATE`. `smoke_egl_multitex` validates per-texture-unit enables, two active texture units, texture coordinate arrays for units 0 and 1, and sequential texture-env composition. `smoke_egl_combine` validates `GL_COMBINE` interpolation using texture, primary color, constant color alpha, sources, operands, and alpha combine state. `smoke_egl_stencil_depth` validates stencil func/mask/op behavior, masked color writes, and depth rejection. `smoke_egl_fbo` validates CPU-backed `GL_OES_framebuffer_object` render-to-texture. `smoke_egl_etc1` validates `GL_OES_compressed_ETC1_RGB8_texture` upload/decode/rendering and compressed texture format queries. `smoke_egl_drawtex` validates `GL_OES_draw_texture`, `GL_TEXTURE_CROP_RECT_OES`, and draw-texture pbuffer rendering. `smoke_egl_clip_plane` validates `GL_CLIP_PLANE0`, `glClipPlanef`, `glGetClipPlanef`, `glIsEnabled`, and `GL_MAX_CLIP_PLANES` on the pbuffer fallback path. `smoke_egl_point_sprite` validates `GL_OES_point_sprite`, per-unit `GL_COORD_REPLACE_OES`, and `GL_OES_point_size_array` client-state rendering/query behavior. `smoke_egl_wsi_descriptor` validates the XCB descriptor-based window-surface allocation path without loading X11. `smoke_vk_backend` validates the Vulkan backend bootstrap/empty command-buffer submit when the host has a compatible Vulkan ICD.

## Native window descriptor

Applications that want a window surface pass a `G1VK_NativeWindow*` as `EGLNativeWindowType`:

```c
G1VK_NativeWindow native = {
    G1VK_NATIVE_WINDOW_MAGIC,
    sizeof(G1VK_NativeWindow),
    G1VK_NATIVE_PLATFORM_XCB,
    width,
    height,
    xcb_connection,
    NULL,
    xcb_window
};
EGLSurface surface = eglCreateWindowSurface(dpy, config, (EGLNativeWindowType)&native, NULL);
```

For Wayland, use `G1VK_NATIVE_PLATFORM_WAYLAND`, put `wl_display*` in `display`, `wl_surface*` in `surface`, and leave `window` zero.

## Design notes

The draw staging layer deliberately preserves CPU shadows for buffers and textures. This has three purposes:

1. GLES validation and client-array fallback can work without depending on Vulkan mapping behavior.
2. Unsupported legacy formats can later be emulated by CPU conversion or compute upload paths.
3. The fixed-function shader backend can consume a uniform canonical vertex format first, then be optimized later to use application VBO layouts directly.

The CPU framebuffer is not the final renderer. It is a correctness and ABI milestone that lets context binding, surface lifetime, clears, readback, scissor clears, masks, pack alignment, copy-to-texture, mipmap generation, and basic fixed-function raster output be tested before adding full Vulkan graphics-pipeline primitive emission. Window surfaces are not presented through CPU platform blits; presentation is Vulkan WSI-only. The temporary fallback renderer still rasterizes on the CPU, then transfers pixels to Vulkan swapchain images.

The next milestone should broaden the Vulkan graphics path: add shader variants or generated SPIR-V for multi-texture/non-modulate texture env modes, depth/stencil attachments, alpha test/discard, fog, lighting, and multi-draw command buffering.


## 1.9 notes

Added CPU-backed `GL_OES_framebuffer_object` support: framebuffer/renderbuffer object names, bind/delete/query APIs, color texture attachment, color/depth/stencil renderbuffer storage, completeness checks, render-to-texture via RGBA8 texture level aliasing, and default-framebuffer restore on `glBindFramebufferOES(..., 0)`. Vulkan WSI remains free of X11/Xlib dependencies.


## 2.0 notes

Added `GL_OES_compressed_ETC1_RGB8_texture` support on the correctness path. `glCompressedTexImage2D` and `glCompressedTexSubImage2D` now validate ETC1 RGB8 blocks, decode them in software to canonical RGB8 texture storage, mark Vulkan texture copies dirty, and interoperate with CPU fallback rendering, mipmap generation, FBO texture dirty tracking, and Vulkan texture upload. `glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS)` and `glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS)` report `GL_ETC1_RGB8_OES`. Vulkan WSI remains free of X11/Xlib dependencies.


## 2.1 notes

Added `GL_OES_draw_texture` on the correctness path. The layer now exposes `glDrawTex{s/i/f/x}OES` and vector variants, tracks `GL_TEXTURE_CROP_RECT_OES` through `glTexParameter*`, and renders crop-rect textured screen-space rectangles into pbuffers, FBOs, and the CPU fallback path used before Vulkan WSI upload/present. This is useful for GLES1-era 2D UI/HUD and sprite paths. Vulkan WSI remains free of X11/Xlib dependencies.


## 2.2 notes

Added core GLES1 clip-plane support on the correctness path. The layer now tracks `GL_CLIP_PLANE0` through `GL_CLIP_PLANE5`, exposes `glClipPlanef`, `glClipPlanex`, `glGetClipPlanef`, and `glGetClipPlanex`, reports `GL_MAX_CLIP_PLANES`, and evaluates enabled clip planes in eye space during CPU fallback rasterization. The direct Vulkan fast path now defers to the fallback path when clip planes are enabled. This drop also adds `glGetFixedv`, `glGetLightfv`, `glGetLightxv`, `glGetMaterialfv`, and `glGetMaterialxv` to close common fixed-function query ABI gaps. Vulkan WSI remains free of X11/Xlib dependencies.

## 2.2 notes

Added core GLES1 clip-plane support on the correctness path. `GL_CLIP_PLANE0` through `GL_CLIP_PLANE5`, `GL_MAX_CLIP_PLANES`, `glClipPlanef`, `glClipPlanex`, `glGetClipPlanef`, and `glGetClipPlanex` are now implemented. Clip equations are transformed by the inverse-transpose of the current modelview matrix at set time, and enabled planes are evaluated in eye space by the CPU fallback rasterizer. Added fixed-function query helpers for lights/materials and fixed-point state queries.

## 2.4 notes

Added `GL_OES_point_sprite` and `GL_OES_point_size_array` on the correctness path. `GL_POINT_SPRITE_OES` is now an enableable capability, `GL_COORD_REPLACE_OES` is tracked per texture unit through the `GL_POINT_SPRITE_OES` tex-env target, and point rasterization can generate sprite texture coordinates per fragment. Added `glPointSizePointerOES`, `GL_POINT_SIZE_ARRAY_OES` client-state handling, point-size array VBO/client pointer staging, and pointer/type/stride/buffer-binding queries for compatibility with particle and sprite workloads. Vulkan WSI remains free of X11/Xlib dependencies.


## CTS-oriented 2.4 additions

This drop adds the remaining GLES 1.0 function names listed by VK-GL-CTS `modules/egl/teglGetProcAddressTests.inl` and the remaining EGL 1.4 entry points from the same file. The newly added GLES compatibility entry points are `glHint`, `glLogicOp`, `glSampleCoverage`, `glSampleCoveragex`, `glPointParameter*`, `glPolygonOffsetx`, `glMultiTexCoord4*`, and `glGetTexParameterxv`. The newly added EGL entry points are conservative EGL 1.4 stubs or queries: `eglQueryContext`, `eglCreatePixmapSurface`, `eglCreatePbufferFromClientBuffer`, `eglBindTexImage`, `eglReleaseTexImage`, `eglSurfaceAttrib`, `eglCopyBuffers`, `eglWaitClient`, `eglWaitGL`, `eglWaitNative`, and `eglReleaseThread`.

A helper probe is provided at `tools/cts_getproc_probe.py`. It parses a VK-GL-CTS checkout and verifies that every GLES1 and EGL 1.4 function named by the CTS get-proc-address table resolves through this library's `eglGetProcAddress`.

The uploaded VK-GL-CTS source archive could not be configured fully in this container because its external SPIR-V dependencies are missing (`external/spirv-tools` / SPIR-V headers). The local CTS-derived get-proc-address probe passes for the GLES1 and EGL 1.4 symbol lists.


## 2.5 notes

Performance-oriented changes in this drop:

- CPU fallback framebuffers now maintain a dirty rectangle for color writes.
- Scissored clears, rasterized primitives, draw-texture paths, and fallback pbuffer/window rendering mark only the affected color bounds.
- Vulkan WSI fallback presentation now uploads only the dirty rectangle when the framebuffer size matches the swapchain extent, instead of converting and uploading the entire framebuffer every frame.
- Direct Vulkan clear/draw presentation resets the CPU dirty rectangle after successful present, avoiding stale fallback uploads on later frames.
- Draw staging and raster temporary vertex arrays avoid zero-filling where every element is explicitly initialized.
- Added `examples/bench_egl_pbuffer.c` as a reproducible CPU-fallback microbenchmark.

The dirty-rectangle optimization targets the compatibility path: frames that still fall back to CPU rasterization but are presented through Vulkan WSI. It does not replace the direct Vulkan graphics path; it reduces the cost of the remaining fallback path while generated shader variants are still incomplete.

## 2.6 notes

Performance-oriented changes in this drop:

- Full-channel color clears now use a row-wise packed RGBA8 fill path instead of the generic per-channel per-pixel loop.
- Depth clears and full-mask stencil clears now use tighter row loops; full-mask stencil clears use `memset` per row.
- The CPU fallback triangle rasterizer now has a simple-color fast path for the common untextured/unblended/no-depth/no-stencil/no-scissor case. It uses incremental edge functions and writes RGBA8 directly, bypassing per-pixel texture/fog/blend/depth/stencil dispatch.
- The pbuffer benchmark now reports separate clear-only, triangle-only, and combined clear+draw timings.
- Default optimization was raised from `-O2` to `-O3` while still allowing callers to override `CFLAGS`.

The benchmark remains a CPU-fallback benchmark. The long-term performance target is still to migrate more state combinations to Vulkan-native graphics pipelines and reserve CPU rasterization for legacy edge cases.

## 2.8 notes

- Fixed SDL2/X11 native window compatibility. `eglCreateWindowSurface` no longer assumes `EGLNativeWindowType` is a `G1VK_NativeWindow*`; that crashed when SDL2 passed an X11 `Window` XID such as `0x05200002`.
- Added Xlib-native Vulkan WSI routing through `VK_KHR_xlib_surface` using only opaque `Display*`/Window handles. The library still does not link to X11/Xlib.
- Added `EGL_EXT_platform_x11` / `EGL_KHR_platform_x11` advertisement and `EGL_PLATFORM_X11_EXT/KHR` constants.
- Added `examples/smoke_egl_sdl_x11_native.c` to reproduce the SDL2 call shape that used to segfault.

## 2.7 notes

This drop adds a reproducible CTS-oriented path. `make install` now installs
`glesv1_cm.pc` and `egl.pc` under `$(PREFIX)/lib/pkgconfig`, which lets
VK-GL-CTS discover this layer without hand-written pkg-config files.

For the uploaded VK-GL-CTS tree used during development, configuration required
`-DDEQP_DISABLE_VK_VIDEO_TESTS=ON`; otherwise CMake attempted to fetch shaderc
from the network. The supplied external dependency bundle was otherwise usable.

A helper script is provided:

```sh
make clean && make install PREFIX=/tmp/gles1vk
G1VK_CTS_LOG_DIR=/tmp/gles1vk-cts-logs \
  tools/run_cts_egl_gles1_smoke.sh /path/to/VK-GL-CTS /tmp/gles1vk /tmp/cts-build
```

The helper builds `deqp-egl` and runs a pbuffer-focused EGL/GLES1 smoke slice
under Xvfb when no display is available. The layer itself still does not link
against X11; Xvfb/X11 is only used by the CTS `x11_egl` target harness.

## gles1vk-3.1 SDL2 Vulkan window performance path

This drop keeps the SDL2/X11 native-window crash fix from 2.8, but changes the default
window-surface renderer from CPU-raster-then-upload to a Vulkan-first batched renderer
for common GLES1 game frames.

Supported Vulkan batched window draws in this drop:

- `glDrawArrays` / `glDrawElements` after primitive lowering to points, lines, or triangles.
- Client arrays and VBO-backed arrays.
- Modelview/projection pre-transform into Vulkan clip space.
- Single texture unit 0 `GL_TEXTURE_2D` with `GL_MODULATE`.
- Vulkan texture images, image views, samplers, and descriptors from existing texture objects.
- Common GLES blend factors, including the usual sprite path `GL_SRC_ALPHA`, `GL_ONE_MINUS_SRC_ALPHA`.
- Batched multi-draw frames submitted in one render pass at `eglSwapBuffers`.
- `GL_OES_draw_texture` sprites through generated textured quads.

Unsupported fixed-function states still fall back to the existing correctness path. To force
the old behavior for debugging, set:

```sh
G1VK_DISABLE_VULKAN_DRAWS=1
```

The library still does not link against X11. SDL2/X11 native handles are passed only as
opaque `Display*` and XID values to Vulkan WSI.


## gles1vk-3.1 SDL2 Vulkan texture/present fix

This release fixes the first Vulkan-first SDL2 window regression from 2.9.
The queued WSI renderer no longer uploads dirty textures or creates descriptors
from inside an active render pass, and it performs all queued-frame preflight
before `vkAcquireNextImageKHR`. This prevents the logos.png loading hang observed
with SDL2/X11 native windows and avoids leaving a swapchain image acquired when
a textured fast path cannot be submitted.

Textured fast-path draws now pre-upload their unit-0 texture at draw-queue time.
If the upload cannot complete, the draw falls back immediately to the CPU
correctness path instead of queuing an invalid GPU frame.

## gles1vk-3.1 SDL2 fast-path diagnostics and widening

This release keeps the 3.0 SDL2/X11 native-window compatibility fix and adds
more practical Vulkan coverage for SDL2 game frames:

- `GL_SCISSOR_TEST` no longer forces the SDL2 window path to CPU fallback for
  otherwise simple draws. The queued Vulkan renderer stores the GLES scissor box
  per draw and emits the corresponding Vulkan dynamic scissor.
- Common sprite alpha-test state no longer forces fallback when it is equivalent
  in practice to alpha blending: `GL_ALPHA_TEST` with `GL_GREATER`/`GL_GEQUAL`
  and a reference near zero is accepted when the draw is textured and uses
  `GL_SRC_ALPHA`/`GL_ONE_MINUS_SRC_ALPHA`-style blending. The Vulkan shader does
  not yet implement arbitrary alpha-test discard; this is a targeted fast path
  for the common GLES1 sprite idiom.
- `G1VK_LOG_FASTPATH=1` now prints whether frames are presented through the
  Vulkan draw queue or through the CPU framebuffer upload path, and logs the
  first-order fallback reason for rejected draws.

For the Caanoo/SDL2 translation project, run once with:

```sh
G1VK_LOG_FASTPATH=1 G1VK_LOG_VULKAN=1 ./your_launcher
```

Useful signs:

- `presented frame gpu_draws=...` means the frame stayed on the Vulkan path.
- `framebuffer-present fallback frame ...` means the frame still used the CPU
  raster/upload path.
- `fallback reason=...` identifies the GLES state that still needs a Vulkan
  implementation or a safe compatibility fast path.


## 3.1-perf14

Adds `G1VK_DISABLE_CPU_FALLBACKS=1`, a diagnostic mode that skips CPU fallback rendering and emits `gles1vk-unimplemented` warnings for unsupported Vulkan paths. See `PERF14_NO_CPU_FALLBACKS.md`.

## 3.1-perf13

Restores safe submit-fence waiting by default after the perf9 deferred-wait regression that could hang the early logo/fade sequence. The fast framebuffer texture presenter remains enabled.
