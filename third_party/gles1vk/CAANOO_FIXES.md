# Caanoo / Rhythmos gles1vk fixes

This tree is based on gles1vk 2.8 and includes the changes needed by the Caanoo virtualizer cleanup branch.

## Changes

- Added GLES1 packed pixel upload constants to the local GLES headers:
  - `GL_UNSIGNED_SHORT_5_6_5`
  - `GL_UNSIGNED_SHORT_4_4_4_4`
  - `GL_UNSIGNED_SHORT_5_5_5_1`
- `glTexImage2D()` and `glTexSubImage2D()` now accept packed 565/4444/5551 uploads.
- Packed upload data is unpacked to byte-based RGBA/RGB/L/A texture storage before sampling.
- Legacy GLES1 internal formats `1`, `2`, `3`, and `4` are normalized to valid symbolic formats.
- Raw XCB native-window handles are accepted where SDL2 exposes an XCB-backed window.
- Optional `G1VK_DEFAULT_WINDOW_WIDTH` and `G1VK_DEFAULT_WINDOW_HEIGHT` environment variables provide fallback dimensions for opaque SDL2/WSI handles.
- The direct Vulkan draw path for window surfaces is bypassed for now. The CPU fixed-function raster path is presented instead, because the direct path does not yet cover enough GLES1 fixed-function state for Caanoo-era titles.

## Build

Use the parent project Makefile or build this directory as before. The parent project installs the resulting libraries into:

```text
third_party/build/lib/libEGL.so.1
third_party/build/lib/libGLESv1_CM.so.1
```

## Follow-up fixes after SDL2/sdl12-compat testing

- `eglGetDisplay(native_display)` now chooses the native platform from `G1VK_NATIVE_PLATFORM` or `SDL_VIDEODRIVER` when SDL2 does not call `eglGetPlatformDisplayEXT()`. This prevents the Wayland path from treating a `wl_display*` as an Xlib `Display*` and crashing inside libX11/vendor GLX during `eglSwapBuffers()`.
- Texture object name `0` is now implemented as the GLES default texture object for bound `GL_TEXTURE_2D` operations. Rhythmos commonly binds/uploads through texture 0 (`Hard ID = 0` in its logs); Mesa accepts that behavior, while the previous gles1vk code treated texture 0 as no texture and therefore rendered black.
- Bound-texture sampling paths now resolve texture 0 through the default texture object, while `glGenTextures`, `glDeleteTextures`, and `glIsTexture(0)` keep normal GL object-name semantics.
