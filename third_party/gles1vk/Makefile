CC ?= cc
AR ?= ar
PREFIX ?= /usr/local
BUILD ?= build
G1VK_REVISION ?= 3.1-perf19
LIBNAME = libGLESv1_CM.so.1
SONAME = libGLESv1_CM.so.1
LINKNAME = libGLESv1_CM.so
EGL_LIBNAME = libEGL.so.1
EGL_SONAME = libEGL.so.1
EGL_LINKNAME = libEGL.so

CFLAGS ?= -O3 -g
WARN = -Wall -Wextra -Wpedantic -Wmissing-prototypes -Wstrict-prototypes -Wshadow -Wconversion
CPPFLAGS += -Iinclude -Isrc -DG1VK_BUILD_REVISION=\"$(G1VK_REVISION)\"
CFLAGS += -std=c11 -fPIC -fvisibility=hidden $(WARN)
LDFLAGS += -shared
LDLIBS += -ldl -lm

SRC = \
	src/buffer.c \
	src/context.c \
	src/cts_compat.c \
	src/draw.c \
	src/ff_state.c \
	src/fbo.c \
	src/fixed.c \
	src/framebuffer.c \
	src/gl_api.c \
	src/library.c \
	src/matrix.c \
	src/profiler.c \
	src/raster.c \
	src/texture.c \
	src/vk_loader.c
OBJ = $(SRC:%.c=$(BUILD)/%.o)
EGL_SRC = src/egl.c
EGL_OBJ = $(EGL_SRC:%.c=$(BUILD)/%.o)
DEP = $(OBJ:.o=.d) $(EGL_OBJ:.o=.d)

.PHONY: all clean install example examples pkgconfig bench bench-titlepath bench-titlepath-pbuffer bench-pbuffer bench-game bench-log renderdoc-game renderdoc-bench renderdoc-help

all: $(BUILD)/$(LIBNAME) $(BUILD)/$(LINKNAME) $(BUILD)/$(EGL_LIBNAME) $(BUILD)/$(EGL_LINKNAME)

$(BUILD)/$(LIBNAME): $(OBJ)
	$(CC) $(LDFLAGS) -Wl,-soname,$(SONAME) -o $@ $^ $(LDLIBS)

$(BUILD)/$(LINKNAME): $(BUILD)/$(LIBNAME)
	ln -sf $(LIBNAME) $@

$(BUILD)/$(EGL_LIBNAME): $(EGL_OBJ) $(BUILD)/$(LINKNAME)
	$(CC) $(LDFLAGS) -Wl,-soname,$(EGL_SONAME) -Wl,-rpath,'$$ORIGIN' -o $@ $(EGL_OBJ) -L$(BUILD) -lGLESv1_CM $(LDLIBS)

$(BUILD)/$(EGL_LINKNAME): $(BUILD)/$(EGL_LIBNAME)
	ln -sf $(EGL_LIBNAME) $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

example: all
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_vbo.c -L$(BUILD) -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_vbo

examples: example $(BUILD)/$(EGL_LINKNAME)
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_more.c -L$(BUILD) -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_more
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_pbuffer.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_pbuffer
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_draw.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_draw
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_lighting_fog.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_lighting_fog
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_wsi_descriptor.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_wsi_descriptor
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_sdl_x11_native.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_sdl_x11_native
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_vk_backend.c -L$(BUILD) -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_vk_backend
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_copytex_mipmap.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_copytex_mipmap
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_texture.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_texture
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_multitex.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_multitex
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_combine.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_combine
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_stencil_depth.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_stencil_depth
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_fbo.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_fbo
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_etc1.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_etc1
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_drawtex.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_drawtex
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_clip_plane.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_clip_plane
	$(CC) $(CPPFLAGS) -std=c11 examples/smoke_egl_point_sprite.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/smoke_egl_point_sprite
	$(CC) $(CPPFLAGS) -std=c11 examples/bench_egl_pbuffer.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/bench_egl_pbuffer
	$(CC) $(CPPFLAGS) -std=c11 examples/bench_egl_titlepath.c -L$(BUILD) -lEGL -lGLESv1_CM -Wl,-rpath,'$$ORIGIN' -o $(BUILD)/bench_egl_titlepath


BENCH_SECONDS ?= 20
BENCH_PROFILE ?= 1
BENCH_ENV = G1VK_PROFILE=$(BENCH_PROFILE) G1VK_PROFILE_INTERVAL=1 G1VK_LOG_FASTPATH=0

bench: bench-titlepath

bench-pbuffer: examples
	$(BENCH_ENV) LD_LIBRARY_PATH=$(abspath $(BUILD)):$$LD_LIBRARY_PATH $(BUILD)/bench_egl_pbuffer

bench-titlepath: examples
	@echo "bench-titlepath uses a pbuffer/no-window path in this standalone tree; use make bench-game GAME=... for live Vulkan WSI timing."
	$(BENCH_ENV) G1VK_BENCH_FRAMES=$${G1VK_BENCH_FRAMES:-900} LD_LIBRARY_PATH=$(abspath $(BUILD)):$$LD_LIBRARY_PATH $(BUILD)/bench_egl_titlepath

bench-titlepath-pbuffer: bench-titlepath

bench-game: all
	@if [ -z "$(GAME)" ]; then echo "usage: make bench-game GAME='./your_game args' [BENCH_SECONDS=20]"; exit 2; fi
	$(BENCH_ENV) LD_LIBRARY_PATH=$(abspath $(BUILD)):$$LD_LIBRARY_PATH timeout $(BENCH_SECONDS)s sh -c '$(GAME)' 2>&1 | tee gles1vk-bench-game.log
	@python3 tools/profile_summary.py gles1vk-bench-game.log || true

bench-log:
	@if [ -z "$(LOG)" ]; then echo "usage: make bench-log LOG=profile.log"; exit 2; fi
	@python3 tools/profile_summary.py $(LOG)

renderdoc-help:
	@echo "GUI: qrenderdoc -> Launch Application -> Executable: your launcher/game -> Environment adds LD_LIBRARY_PATH=$(abspath $(BUILD)) and G1VK_PROFILE=1"
	@echo "CLI: make renderdoc-game GAME='./your_game args'"
	@echo "Vulkan layer fallback: ENABLE_VULKAN_RENDERDOC_CAPTURE=1 LD_LIBRARY_PATH=$(abspath $(BUILD)):... ./your_game, then press F12"

renderdoc-game: all
	@if [ -z "$(GAME)" ]; then echo "usage: make renderdoc-game GAME='./your_game args'"; exit 2; fi
	@mkdir -p renderdoc
	G1VK_PROFILE=1 G1VK_PROFILE_INTERVAL=1 G1VK_LOG_FASTPATH=1 LD_LIBRARY_PATH=$(abspath $(BUILD)):$$LD_LIBRARY_PATH renderdoccmd capture --capture-file renderdoc/gles1vk-game sh -c '$(GAME)'

renderdoc-bench: examples
	@mkdir -p renderdoc
	G1VK_PROFILE=1 G1VK_PROFILE_INTERVAL=1 G1VK_LOG_FASTPATH=1 LD_LIBRARY_PATH=$(abspath $(BUILD)):$$LD_LIBRARY_PATH renderdoccmd capture --capture-file renderdoc/gles1vk-bench-title $(BUILD)/bench_egl_titlepath

install: all
	install -d $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/lib/pkgconfig $(DESTDIR)$(PREFIX)/include/GLES $(DESTDIR)$(PREFIX)/include/EGL
	install -m 755 $(BUILD)/$(LIBNAME) $(DESTDIR)$(PREFIX)/lib/$(LIBNAME)
	install -m 755 $(BUILD)/$(EGL_LIBNAME) $(DESTDIR)$(PREFIX)/lib/$(EGL_LIBNAME)
	ln -sf $(LIBNAME) $(DESTDIR)$(PREFIX)/lib/$(LINKNAME)
	ln -sf $(EGL_LIBNAME) $(DESTDIR)$(PREFIX)/lib/$(EGL_LINKNAME)
	install -m 644 include/GLES/gl.h include/GLES/glext.h $(DESTDIR)$(PREFIX)/include/GLES/
	install -m 644 include/EGL/egl.h $(DESTDIR)$(PREFIX)/include/EGL/
	{ echo 'prefix=$(PREFIX)'; echo 'exec_prefix=$${prefix}'; echo 'libdir=$${exec_prefix}/lib'; echo 'includedir=$${prefix}/include'; echo 'Name: gles1vk GLESv1_CM'; echo 'Description: GLES 1.1 fixed-function implementation over Vulkan/CPU fallback'; echo 'Version: 2.8'; echo 'Libs: -L$${libdir} -lGLESv1_CM'; echo 'Cflags: -I$${includedir}'; } > $(DESTDIR)$(PREFIX)/lib/pkgconfig/glesv1_cm.pc
	{ echo 'prefix=$(PREFIX)'; echo 'exec_prefix=$${prefix}'; echo 'libdir=$${exec_prefix}/lib'; echo 'includedir=$${prefix}/include'; echo 'Name: gles1vk EGL'; echo 'Description: EGL 1.4 shim for gles1vk'; echo 'Version: 2.8'; echo 'Requires: glesv1_cm'; echo 'Libs: -L$${libdir} -lEGL'; echo 'Cflags: -I$${includedir}'; } > $(DESTDIR)$(PREFIX)/lib/pkgconfig/egl.pc

clean:
	rm -rf $(BUILD)

-include $(DEP)
