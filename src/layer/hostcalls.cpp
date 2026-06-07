#include "runtime.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <iconv.h>
#include <netdb.h>
#include <poll.h>
#include <sys/select.h>
#include <termios.h>
#include <iostream>
#include <unordered_map>
#include <vector>
#include <fstream>
#include <filesystem>
#include <limits>
#include <memory>
#include <array>
#include <mutex>
#include <dlfcn.h>
#include <png.h>
#if defined(CAANOO_HAVE_SDL2_HEADERS)
#include <SDL.h>
#endif
#if defined(__linux__)
#include <linux/joystick.h>
#endif

namespace caanoo {

static float rf(uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
static uint32_t wf(float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; }
static double rd(Runtime &r, unsigned lo_reg) {
    uint64_t raw = (uint64_t)r.r(lo_reg) | ((uint64_t)r.r(lo_reg + 1) << 32);
    double d; std::memcpy(&d, &raw, 8); return d;
}
static uint32_t wd(Runtime &r, double d) {
    uint64_t raw; std::memcpy(&raw, &d, 8);
    r.setr(1, (uint32_t)(raw >> 32));
    return (uint32_t)raw;
}
static uint32_t arm_errno_addr(Runtime &rt) { static uint32_t p = 0; if (!p) p = rt.mem().alloc(4,4,"errno"); return p; }
static uint32_t set_errno_ret(Runtime &rt, int rc) { rt.mem().write32(arm_errno_addr(rt), errno); return (uint32_t)rc; }
static uint32_t fail_errno(Runtime &rt, int e) { errno = e; rt.mem().write32(arm_errno_addr(rt), e); return 0xffffffffu; }

struct GuestLogSink {
    std::mutex mu;
    std::ofstream file;
    std::string path;
    bool failed = false;
};

static GuestLogSink &guestLogSink() {
    static GuestLogSink s;
    return s;
}

static void guestLogWrite(Runtime &rt, const char *data, size_t n, bool err_stream = false) {
    if (!data || !n) return;
    if (rt.options().guest_log_console) {
        FILE *out = err_stream ? stderr : stdout;
        std::fwrite(data, 1, n, out);
        std::fflush(out);
    }
    const std::string &path = rt.options().guest_log_path;
    if (path.empty()) return;
    GuestLogSink &sink = guestLogSink();
    std::lock_guard<std::mutex> lock(sink.mu);
    if (sink.path != path) {
        if (sink.file.is_open()) sink.file.close();
        sink.path = path;
        sink.failed = false;
        std::error_code ec;
        std::filesystem::path parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
        sink.file.open(path, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!sink.file) sink.failed = true;
        else sink.file << "# caanoo-layer guest stdout/stderr log\n";
    }
    if (!sink.failed && sink.file) {
        sink.file.write(data, (std::streamsize)n);
        sink.file.flush();
    }
}

static void guestLogString(Runtime &rt, const std::string &s, bool err_stream = false) {
    guestLogWrite(rt, s.data(), s.size(), err_stream);
}

struct SurfaceFormatSpec {
    int bits = 32;
    int bytes = 4;
    uint8_t rloss = 0, gloss = 0, bloss = 0, aloss = 0;
    uint8_t rshift = 0, gshift = 8, bshift = 16, ashift = 24;
    uint32_t rmask = 0x000000ffu, gmask = 0x0000ff00u, bmask = 0x00ff0000u, amask = 0xff000000u;
    bool indexed = false;
};

static SurfaceFormatSpec default_surface_format(int depth, uint32_t rmask = 0, uint32_t gmask = 0, uint32_t bmask = 0, uint32_t amask = 0) {
    SurfaceFormatSpec f;
    if (depth <= 0) depth = 16;
    if (depth <= 8) {
        f.bits = 8; f.bytes = 1; f.indexed = true;
        f.rloss = f.gloss = f.bloss = f.aloss = 0;
        f.rshift = f.gshift = f.bshift = f.ashift = 0;
        f.rmask = f.gmask = f.bmask = f.amask = 0;
        return f;
    }
    if (depth <= 16) {
        f.bits = 16; f.bytes = 2;
        f.rmask = rmask ? rmask : 0x0000f800u;
        f.gmask = gmask ? gmask : 0x000007e0u;
        f.bmask = bmask ? bmask : 0x0000001fu;
        f.amask = amask;
    } else if (depth <= 24) {
        f.bits = 24; f.bytes = 3;
        f.rmask = rmask ? rmask : 0x000000ffu;
        f.gmask = gmask ? gmask : 0x0000ff00u;
        f.bmask = bmask ? bmask : 0x00ff0000u;
        f.amask = amask;
    } else {
        f.bits = 32; f.bytes = 4;
        f.rmask = rmask ? rmask : 0x000000ffu;
        f.gmask = gmask ? gmask : 0x0000ff00u;
        f.bmask = bmask ? bmask : 0x00ff0000u;
        f.amask = amask ? amask : 0xff000000u;
    }
    auto setup = [](uint32_t mask, uint8_t &shift, uint8_t &loss) {
        if (!mask) { shift = 0; loss = 8; return; }
        uint8_t s = 0;
        while (s < 32 && ((mask >> s) & 1u) == 0) ++s;
        uint8_t bits = 0;
        while (s + bits < 32 && ((mask >> (s + bits)) & 1u) != 0) ++bits;
        shift = s;
        loss = (bits >= 8) ? 0 : (uint8_t)(8 - bits);
    };
    setup(f.rmask, f.rshift, f.rloss);
    setup(f.gmask, f.gshift, f.gloss);
    setup(f.bmask, f.bshift, f.bloss);
    setup(f.amask, f.ashift, f.aloss);
    return f;
}

static SurfaceFormatSpec read_surface_format(Runtime &rt, uint32_t surface) {
    uint32_t fmt = (surface && rt.mem().isMapped(surface, 8)) ? rt.mem().read32(surface + 4) : 0;
    if (!fmt || !rt.mem().isMapped(fmt, 40)) return default_surface_format(32);
    SurfaceFormatSpec f;
    f.bits = rt.mem().read8(fmt + 4);
    f.bytes = rt.mem().read8(fmt + 5);
    if (f.bits <= 0 || f.bytes <= 0 || f.bytes > 4) return default_surface_format(32);
    f.indexed = f.bits <= 8;
    f.rloss = rt.mem().read8(fmt + 6);
    f.gloss = rt.mem().read8(fmt + 7);
    f.bloss = rt.mem().read8(fmt + 8);
    f.aloss = rt.mem().read8(fmt + 9);
    f.rshift = rt.mem().read8(fmt + 10);
    f.gshift = rt.mem().read8(fmt + 11);
    f.bshift = rt.mem().read8(fmt + 12);
    f.ashift = rt.mem().read8(fmt + 13);
    f.rmask = rt.mem().read32(fmt + 16);
    f.gmask = rt.mem().read32(fmt + 20);
    f.bmask = rt.mem().read32(fmt + 24);
    f.amask = rt.mem().read32(fmt + 28);
    return f;
}

static uint32_t g_current_video_format = 0;

static uint32_t create_palette(Runtime &rt, int ncolors = 256) {
    ncolors = std::max(1, std::min(256, ncolors));
    uint32_t pal = rt.mem().alloc(8, 4, "SDL_Palette");
    uint32_t colors = rt.mem().alloc((size_t)ncolors * 4u, 4, "SDL_Color palette");
    rt.mem().write32(pal + 0, (uint32_t)ncolors);
    rt.mem().write32(pal + 4, colors);
    for (int i = 0; i < ncolors; ++i) {
        uint8_t v = (uint8_t)i;
        rt.mem().write8(colors + (uint32_t)i * 4u + 0, v);
        rt.mem().write8(colors + (uint32_t)i * 4u + 1, v);
        rt.mem().write8(colors + (uint32_t)i * 4u + 2, v);
        rt.mem().write8(colors + (uint32_t)i * 4u + 3, 0);
    }
    return pal;
}

static uint32_t make_surface_with_format(Runtime &rt, int w, int h, const SurfaceFormatSpec &fmt_spec, const uint8_t *rgba_pixels = nullptr) {
    w = std::max(1, w);
    h = std::max(1, h);
    SurfaceFormatSpec fs = fmt_spec;
    fs.bits = std::max(1, std::min(32, fs.bits));
    fs.bytes = std::max(1, std::min(4, fs.bytes));
    uint32_t fmt = rt.mem().alloc(64,4,"SDL_PixelFormat");
    std::memset(rt.mem().ptr(fmt, 64), 0, 64);
    if (fs.indexed) rt.mem().write32(fmt + 0, create_palette(rt, 256));
    rt.mem().write8(fmt + 4, (uint8_t)fs.bits);
    rt.mem().write8(fmt + 5, (uint8_t)fs.bytes);
    rt.mem().write8(fmt + 6, fs.rloss);
    rt.mem().write8(fmt + 7, fs.gloss);
    rt.mem().write8(fmt + 8, fs.bloss);
    rt.mem().write8(fmt + 9, fs.aloss);
    rt.mem().write8(fmt + 10, fs.rshift);
    rt.mem().write8(fmt + 11, fs.gshift);
    rt.mem().write8(fmt + 12, fs.bshift);
    rt.mem().write8(fmt + 13, fs.ashift);
    rt.mem().write32(fmt + 16, fs.rmask);
    rt.mem().write32(fmt + 20, fs.gmask);
    rt.mem().write32(fmt + 24, fs.bmask);
    rt.mem().write32(fmt + 28, fs.amask);
    rt.mem().write8(fmt + 36, 255);
    uint16_t pitch = (uint16_t)(w * fs.bytes);
    size_t pixel_bytes = (size_t)pitch * (size_t)h;
    uint32_t pixels = rt.mem().alloc(pixel_bytes, 4, "surface pixels");
    std::memset(rt.mem().ptr(pixels, (uint32_t)pixel_bytes), 0, pixel_bytes);
    uint32_t s = rt.mem().alloc(128,4,"SDL_Surface");
    std::memset(rt.mem().ptr(s, 128), 0, 128);
    rt.mem().write32(s + 0, 0);
    rt.mem().write32(s + 4, fmt);
    rt.mem().write32(s + 8, (uint32_t)w);
    rt.mem().write32(s + 12, (uint32_t)h);
    rt.mem().write16(s + 16, pitch);
    rt.mem().write32(s + 20, pixels);
    rt.mem().write16(s + 32, 0);
    rt.mem().write16(s + 34, 0);
    rt.mem().write16(s + 36, (uint16_t)w);
    rt.mem().write16(s + 38, (uint16_t)h);
    rt.mem().write32(s + 56, 1);
    if (rgba_pixels) {
        auto pack_component = [](uint8_t v, uint8_t loss, uint8_t shift, uint32_t mask) -> uint32_t {
            if (!mask) return 0;
            return (((uint32_t)v >> loss) << shift) & mask;
        };
        for (int y = 0; y < h; ++y) {
            uint8_t *row = rt.mem().ptr(pixels + (uint32_t)y * pitch, pitch);
            for (int x = 0; x < w; ++x) {
                const uint8_t *rgba = rgba_pixels + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                uint32_t px = 0;
                if (fs.indexed) {
                    // Palette surfaces are uncommon in these Caanoo titles, but
                    // store a luminance index if a caller asks for one.
                    px = (uint8_t)((77u * rgba[0] + 150u * rgba[1] + 29u * rgba[2]) >> 8);
                } else {
                    px = pack_component(rgba[0], fs.rloss, fs.rshift, fs.rmask) |
                         pack_component(rgba[1], fs.gloss, fs.gshift, fs.gmask) |
                         pack_component(rgba[2], fs.bloss, fs.bshift, fs.bmask) |
                         pack_component(rgba[3], fs.aloss, fs.ashift, fs.amask);
                }
                uint8_t *dst = row + (size_t)x * (size_t)fs.bytes;
                for (int b = 0; b < fs.bytes; ++b) dst[b] = (uint8_t)((px >> (8 * b)) & 0xffu);
            }
        }
    }
    return s;
}

static uint32_t make_surface(Runtime &rt, int w, int h, const uint8_t *rgba_pixels = nullptr) {
    return make_surface_with_format(rt, w, h, default_surface_format(32), rgba_pixels);
}

static uint32_t surface_format_clone(Runtime &rt, uint32_t srcfmt) {
    if (!srcfmt || !rt.mem().isMapped(srcfmt, 40)) return 0;
    uint32_t dst = rt.mem().alloc(64, 4, "SDL_PixelFormat clone");
    std::memset(rt.mem().ptr(dst, 64), 0, 64);
    std::vector<uint8_t> fmt(40);
    rt.mem().readBlock(srcfmt, fmt.data(), fmt.size());
    rt.mem().writeBlock(dst, fmt.data(), fmt.size());
    uint32_t pal = rt.mem().read32(srcfmt + 0);
    if (pal && rt.mem().isMapped(pal, 8)) {
        int n = std::max(1, std::min(256, (int32_t)rt.mem().read32(pal + 0)));
        uint32_t scolors = rt.mem().read32(pal + 4);
        uint32_t dpal = create_palette(rt, n);
        uint32_t dcolors = rt.mem().read32(dpal + 4);
        if (scolors && rt.mem().isMapped(scolors, (uint32_t)n * 4u)) {
            rt.mem().writeBlock(dcolors, rt.mem().ptr(scolors, (uint32_t)n * 4u), (size_t)n * 4u);
        }
        rt.mem().write32(dst + 0, dpal);
    }
    return dst;
}

static uint32_t read_raw_pixel(Runtime &rt, uint32_t pixels, uint32_t offset, int bytes) {
    uint32_t px = 0;
    if (!pixels || bytes <= 0 || bytes > 4 || !rt.mem().isMapped(pixels + offset, (uint32_t)bytes)) return 0;
    const uint8_t *p = rt.mem().ptr(pixels + offset, (uint32_t)bytes);
    for (int i = 0; i < bytes; ++i) px |= (uint32_t)p[i] << (8 * i);
    return px;
}

static void write_raw_pixel(Runtime &rt, uint32_t pixels, uint32_t offset, int bytes, uint32_t px) {
    if (!pixels || bytes <= 0 || bytes > 4 || !rt.mem().isMapped(pixels + offset, (uint32_t)bytes)) return;
    uint8_t *p = rt.mem().ptr(pixels + offset, (uint32_t)bytes);
    for (int i = 0; i < bytes; ++i) p[i] = (uint8_t)((px >> (8 * i)) & 0xffu);
}

static uint8_t expand_component(uint32_t px, uint32_t mask, uint8_t shift, uint8_t loss) {
    if (!mask) return 0;
    uint32_t raw = (px & mask) >> shift;
    int bits = std::max(1, 8 - (int)loss);
    uint32_t maxv = (bits >= 32) ? 0xffffffffu : ((1u << bits) - 1u);
    return (uint8_t)((raw * 255u + maxv / 2u) / maxv);
}

static uint32_t pack_rgba_to_format(const SurfaceFormatSpec &f, uint8_t r8, uint8_t g8, uint8_t b8, uint8_t a8) {
    if (f.indexed) return (uint8_t)((77u * r8 + 150u * g8 + 29u * b8) >> 8);
    auto pack = [](uint8_t v, uint8_t loss, uint8_t shift, uint32_t mask) -> uint32_t {
        if (!mask) return 0;
        return (((uint32_t)v >> loss) << shift) & mask;
    };
    return pack(r8, f.rloss, f.rshift, f.rmask) |
           pack(g8, f.gloss, f.gshift, f.gmask) |
           pack(b8, f.bloss, f.bshift, f.bmask) |
           pack(a8, f.aloss, f.ashift, f.amask);
}

static void unpack_pixel_to_rgba(Runtime &rt, uint32_t fmt_addr, const SurfaceFormatSpec &f, uint32_t px, uint8_t out[4]) {
    if (f.indexed) {
        uint8_t idx = (uint8_t)(px & 0xffu);
        uint32_t pal = fmt_addr && rt.mem().isMapped(fmt_addr, 8) ? rt.mem().read32(fmt_addr + 0) : 0;
        if (pal && rt.mem().isMapped(pal, 8)) {
            int n = (int32_t)rt.mem().read32(pal + 0);
            uint32_t colors = rt.mem().read32(pal + 4);
            if (idx < n && colors && rt.mem().isMapped(colors + (uint32_t)idx * 4u, 4)) {
                out[0] = rt.mem().read8(colors + (uint32_t)idx * 4u + 0);
                out[1] = rt.mem().read8(colors + (uint32_t)idx * 4u + 1);
                out[2] = rt.mem().read8(colors + (uint32_t)idx * 4u + 2);
                out[3] = 255;
                return;
            }
        }
        out[0] = out[1] = out[2] = idx; out[3] = 255;
        return;
    }
    out[0] = expand_component(px, f.rmask, f.rshift, f.rloss);
    out[1] = expand_component(px, f.gmask, f.gshift, f.gloss);
    out[2] = expand_component(px, f.bmask, f.bshift, f.bloss);
    out[3] = f.amask ? expand_component(px, f.amask, f.ashift, f.aloss) : 255;
}

static bool surface_to_rgba(Runtime &rt, uint32_t surface, std::vector<uint8_t> &rgba, int &w, int &h) {
    rgba.clear(); w = h = 0;
    if (!surface || !rt.mem().isMapped(surface, 24)) return false;
    w = (int32_t)rt.mem().read32(surface + 8);
    h = (int32_t)rt.mem().read32(surface + 12);
    uint16_t pitch = rt.mem().read16(surface + 16);
    uint32_t pixels = rt.mem().read32(surface + 20);
    uint32_t fmt_addr = rt.mem().read32(surface + 4);
    SurfaceFormatSpec f = read_surface_format(rt, surface);
    if (w <= 0 || h <= 0 || !pixels || f.bytes <= 0) return false;
    uint32_t need = (uint32_t)std::max(0, h - 1) * pitch + (uint32_t)w * (uint32_t)f.bytes;
    if (!rt.mem().isMapped(pixels, need)) return false;
    rgba.assign((size_t)w * (size_t)h * 4u, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint32_t off = (uint32_t)y * pitch + (uint32_t)x * (uint32_t)f.bytes;
            uint32_t px = read_raw_pixel(rt, pixels, off, f.bytes);
            unpack_pixel_to_rgba(rt, fmt_addr, f, px, rgba.data() + ((size_t)y * (size_t)w + (size_t)x) * 4u);
        }
    }
    return true;
}


static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool pngTotalSizeFromArmMemory(Runtime &rt, uint32_t addr, size_t &out_size) {
    out_size = 0;
    if (!addr || !rt.mem().isMapped(addr, 8)) return false;
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    if (std::memcmp(rt.mem().ptr(addr, 8), sig, 8) != 0) return false;
    uint32_t off = 8;
    constexpr uint32_t max_png = 32u * 1024u * 1024u;
    for (;;) {
        if (off > max_png || !rt.mem().isMapped(addr + off, 12)) return false;
        const uint8_t *chunk = rt.mem().ptr(addr + off, 12);
        uint32_t len = be32(chunk);
        if (len > max_png || off > max_png - (12u + len)) return false;
        char type[5] = {(char)chunk[4], (char)chunk[5], (char)chunk[6], (char)chunk[7], 0};
        uint32_t next = off + 12u + len;
        if (!rt.mem().isMapped(addr + off, 12u + len)) return false;
        if (std::strcmp(type, "IEND") == 0) {
            out_size = next;
            return true;
        }
        off = next;
    }
}

struct PngReadState {
    const uint8_t *data = nullptr;
    size_t size = 0;
    size_t pos = 0;
};

static void pngReadFromMemory(png_structp png_ptr, png_bytep out, png_size_t count) {
    auto *st = static_cast<PngReadState*>(png_get_io_ptr(png_ptr));
    if (!st || count > st->size || st->pos > st->size - count) png_error(png_ptr, "PNG read past end");
    std::memcpy(out, st->data + st->pos, count);
    st->pos += count;
}

static bool bytesStartWithPng(const uint8_t *data, size_t size) {
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    return data && size >= sizeof(sig) && std::memcmp(data, sig, sizeof(sig)) == 0;
}

static bool decodePngRgba(const uint8_t *data, size_t size, int &w, int &h, std::vector<uint8_t> &rgba) {
    w = h = 0;
    rgba.clear();
    if (!data || size < 8 || png_sig_cmp(const_cast<png_bytep>(data), 0, 8) != 0) return false;

    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png_ptr) return false;
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, nullptr, nullptr);
        return false;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
        w = h = 0;
        rgba.clear();
        return false;
    }

    PngReadState st{data, size, 0};
    png_set_read_fn(png_ptr, &st, pngReadFromMemory);
    png_read_info(png_ptr, info_ptr);

    png_uint_32 width = 0, height = 0;
    int bit_depth = 0, color_type = 0, interlace = 0;
    png_get_IHDR(png_ptr, info_ptr, &width, &height, &bit_depth, &color_type, &interlace, nullptr, nullptr);
    if (width == 0 || height == 0 || width > 4096 || height > 4096) png_error(png_ptr, "unsupported PNG dimensions");

    if (bit_depth == 16) png_set_strip_16(png_ptr);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png_ptr);
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png_ptr);
    if (!(color_type & PNG_COLOR_MASK_ALPHA)) png_set_filler(png_ptr, 0xff, PNG_FILLER_AFTER);

    png_read_update_info(png_ptr, info_ptr);
    png_size_t rowbytes = png_get_rowbytes(png_ptr, info_ptr);
    if (rowbytes < width * 4u) png_error(png_ptr, "unexpected PNG row size");
    if ((uint64_t)height * (uint64_t)width * 4ull > 64ull * 1024ull * 1024ull) png_error(png_ptr, "PNG too large");

    rgba.assign((size_t)width * (size_t)height * 4u, 0);
    std::vector<png_bytep> rows(height);
    for (png_uint_32 y = 0; y < height; ++y) rows[y] = rgba.data() + (size_t)y * (size_t)width * 4u;
    png_read_image(png_ptr, rows.data());
    png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);

    w = (int)width;
    h = (int)height;
    return true;
}

static uint32_t make_png_surface_from_bytes(Runtime &rt, const uint8_t *data, size_t size, const std::string &label) {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    if (!decodePngRgba(data, size, w, h, rgba)) {
        std::cerr << "image: PNG decode failed for " << label << " (" << size << " byte(s)); returning blank fallback\n";
        return make_surface(rt, 256, 256);
    }
    uint32_t s = make_surface(rt, w, h, rgba.data());
    std::cerr << "image: PNG decoded " << label << " size=" << w << "x" << h << " bytes=" << size << " -> SDL_Surface 0x" << std::hex << s << std::dec << "\n";
    return s;
}

static uint32_t load_png_surface_from_arm_memory(Runtime &rt, uint32_t addr, const std::string &label) {
    size_t total = 0;
    if (!pngTotalSizeFromArmMemory(rt, addr, total)) {
        std::cerr << "image: IMG_Load_RW source 0x" << std::hex << addr << std::dec << " is not a mapped PNG; returning blank fallback\n";
        return make_surface(rt, 256, 256);
    }
    return make_png_surface_from_bytes(rt, rt.mem().ptr(addr, (uint32_t)total), total, label);
}

struct PackedTextureEntry {
    int w = 0;
    int h = 0;
    uint32_t offset = 0;
    uint32_t size = 0;
};

struct PackedTextureCache {
    bool attempted = false;
    std::filesystem::path game_dir;
    std::unordered_map<std::string, PackedTextureEntry> entries;
    std::vector<uint8_t> pixels;
    std::unordered_map<std::string, std::shared_ptr<std::vector<uint8_t>>> rgba_cache;
    std::unordered_map<std::string, bool> logged_decode;
};

static PackedTextureCache g_texture_pack;

static std::string normalizeTexturePackKey(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    while (s.rfind("./", 0) == 0) s.erase(0, 2);
    auto pos = s.find("/resource/");
    if (pos != std::string::npos) s.erase(0, pos + 1);
    else if (s.rfind("resource/", 0) != 0) {
        pos = s.find("resource/");
        if (pos != std::string::npos) s.erase(0, pos);
    }
    return s;
}

static bool readFileBytesLocal(const std::filesystem::path &path, std::vector<uint8_t> &out) {
    out.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff len = f.tellg();
    if (len < 0 || len > (std::streamoff)(256ull * 1024ull * 1024ull)) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)len);
    if (!out.empty()) f.read(reinterpret_cast<char*>(out.data()), len);
    return f.good() || f.eof();
}

static uint16_t le16Local(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t le32Local(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool ensurePackedTextureCache(Runtime &rt) {
    std::filesystem::path gd = rt.options().game_dir;
    if (gd.empty()) return false;
    if (g_texture_pack.attempted && g_texture_pack.game_dir == gd) return !g_texture_pack.entries.empty() && !g_texture_pack.pixels.empty();

    g_texture_pack = PackedTextureCache{};
    g_texture_pack.attempted = true;
    g_texture_pack.game_dir = gd;

    std::vector<uint8_t> idx;
    const std::filesystem::path idx_path = gd / "textureindex.zip";
    const std::filesystem::path pix_path = gd / "pixels.zip";
    if (!readFileBytesLocal(idx_path, idx) || !readFileBytesLocal(pix_path, g_texture_pack.pixels)) return false;

    constexpr size_t stride = 0x114;
    for (size_t off = 0; off + stride <= idx.size(); off += stride) {
        const uint8_t *e = idx.data() + off;
        uint32_t id = le32Local(e + 0);
        uint16_t w = le16Local(e + 4);
        uint16_t h = le16Local(e + 6);
        uint32_t pix_off = le32Local(e + 8);
        uint32_t pix_size = le32Local(e + 12);
        const char *namep = reinterpret_cast<const char*>(e + 16);
        size_t nlen = strnlen(namep, stride - 16);
        if (!id || !w || !h || !nlen) continue;
        if ((uint64_t)w * (uint64_t)h * 2ull != pix_size) continue;
        if ((uint64_t)pix_off + (uint64_t)pix_size > g_texture_pack.pixels.size()) continue;
        PackedTextureEntry ent;
        ent.w = (int)w;
        ent.h = (int)h;
        ent.offset = pix_off;
        ent.size = pix_size;
        g_texture_pack.entries[normalizeTexturePackKey(std::string(namep, nlen))] = ent;
    }

    if (!g_texture_pack.entries.empty()) {
        std::cerr << "image: indexed " << g_texture_pack.entries.size() << " packed texture(s) from " << idx_path << " + " << pix_path << "\n";
    }
    return !g_texture_pack.entries.empty();
}

static uint32_t makePackedTextureSurface(Runtime &rt, const std::string &requested_path) {
    if (!ensurePackedTextureCache(rt)) return 0;
    std::string key = normalizeTexturePackKey(requested_path);
    auto it = g_texture_pack.entries.find(key);
    if (it == g_texture_pack.entries.end()) return 0;

    const PackedTextureEntry &ent = it->second;
    auto &cached = g_texture_pack.rgba_cache[key];
    if (!cached) {
        cached = std::make_shared<std::vector<uint8_t>>((size_t)ent.w * (size_t)ent.h * 4u);
        const uint8_t *src = g_texture_pack.pixels.data() + ent.offset;
        std::vector<uint8_t> &rgba = *cached;
        for (int i = 0, count = ent.w * ent.h; i < count; ++i) {
            uint16_t px = (uint16_t)src[(size_t)i * 2u] | ((uint16_t)src[(size_t)i * 2u + 1u] << 8);
            uint8_t r8 = (uint8_t)(((px >> 11) & 0x1f) * 255 / 31);
            uint8_t g8 = (uint8_t)(((px >> 5) & 0x3f) * 255 / 63);
            uint8_t b8 = (uint8_t)((px & 0x1f) * 255 / 31);
            rgba[(size_t)i * 4u + 0u] = r8;
            rgba[(size_t)i * 4u + 1u] = g8;
            rgba[(size_t)i * 4u + 2u] = b8;
            rgba[(size_t)i * 4u + 3u] = 255;
        }
        std::cerr << "image: packed texture cached " << key << " size=" << ent.w << "x" << ent.h
                  << " bytes=" << ent.size << "\n";
    }
    uint32_t s = make_surface(rt, ent.w, ent.h, cached->data());
    if (!g_texture_pack.logged_decode[key]) {
        g_texture_pack.logged_decode[key] = true;
        std::cerr << "image: packed texture decoded " << key << " size=" << ent.w << "x" << ent.h
                  << " bytes=" << ent.size << " -> SDL_Surface 0x" << std::hex << s << std::dec << "\n";
    }
    return s;
}

static void free_surface(Runtime &rt, uint32_t surface) {
    if (!surface || !rt.mem().isMapped(surface, 24)) return;
    uint32_t fmt = rt.mem().read32(surface + 4);
    uint32_t pixels = rt.mem().read32(surface + 20);
    if (pixels) rt.mem().freeBlock(pixels);
    if (fmt && rt.mem().isMapped(fmt, 8)) {
        uint32_t pal = rt.mem().read32(fmt + 0);
        if (pal && rt.mem().isMapped(pal, 8)) {
            uint32_t colors = rt.mem().read32(pal + 4);
            if (colors) rt.mem().freeBlock(colors);
            rt.mem().freeBlock(pal);
        }
        rt.mem().freeBlock(fmt);
    }
    rt.mem().freeBlock(surface);
}

static uint32_t clone_surface(Runtime &rt, uint32_t surface) {
    if (!surface || !rt.mem().isMapped(surface, 24)) return 0u;
    int w = (int32_t)rt.mem().read32(surface + 8);
    int h = (int32_t)rt.mem().read32(surface + 12);
    uint16_t pitch = rt.mem().read16(surface + 16);
    uint32_t pixels = rt.mem().read32(surface + 20);
    uint32_t srcfmt = rt.mem().read32(surface + 4);
    SurfaceFormatSpec f = read_surface_format(rt, surface);
    if (w <= 0 || h <= 0 || !pixels || f.bytes <= 0) return 0u;
    size_t bytes = (size_t)h * (size_t)pitch;
    if (!rt.mem().isMapped(pixels, (uint32_t)bytes)) return 0u;
    uint32_t out = make_surface_with_format(rt, w, h, f);
    uint32_t outfmt = rt.mem().read32(out + 4);
    uint32_t outpix = rt.mem().read32(out + 20);
    uint16_t outpitch = rt.mem().read16(out + 16);
    size_t out_bytes = (size_t)h * (size_t)outpitch;
    rt.mem().writeBlock(outpix, rt.mem().ptr(pixels, (uint32_t)std::min(bytes, out_bytes)), std::min(bytes, out_bytes));
    if (srcfmt && outfmt && rt.mem().isMapped(srcfmt, 40) && rt.mem().isMapped(outfmt, 40)) {
        std::vector<uint8_t> fmtbytes(40);
        rt.mem().readBlock(srcfmt, fmtbytes.data(), fmtbytes.size());
        uint32_t oldpal = rt.mem().read32(outfmt + 0);
        rt.mem().writeBlock(outfmt, fmtbytes.data(), fmtbytes.size());
        if (oldpal && rt.mem().isMapped(oldpal, 8)) {
            uint32_t oldcolors = rt.mem().read32(oldpal + 4);
            if (oldcolors) rt.mem().freeBlock(oldcolors);
            rt.mem().freeBlock(oldpal);
        }
        uint32_t srcpal = rt.mem().read32(srcfmt + 0);
        if (srcpal && rt.mem().isMapped(srcpal, 8)) {
            int n = std::max(1, std::min(256, (int32_t)rt.mem().read32(srcpal + 0)));
            uint32_t pal = create_palette(rt, n);
            uint32_t scolors = rt.mem().read32(srcpal + 4);
            uint32_t dcolors = rt.mem().read32(pal + 4);
            if (scolors && rt.mem().isMapped(scolors, (uint32_t)n * 4u))
                rt.mem().writeBlock(dcolors, rt.mem().ptr(scolors, (uint32_t)n * 4u), (size_t)n * 4u);
            rt.mem().write32(outfmt + 0, pal);
        } else {
            rt.mem().write32(outfmt + 0, 0);
        }
    }
    rt.mem().write32(out + 0, rt.mem().read32(surface + 0));
    return out;
}

static uint32_t convert_surface_to_format(Runtime &rt, uint32_t surface, const SurfaceFormatSpec &dstf) {
    if (!surface || !rt.mem().isMapped(surface, 24)) return 0u;
    int w = (int32_t)rt.mem().read32(surface + 8);
    int h = (int32_t)rt.mem().read32(surface + 12);
    uint16_t spitch = rt.mem().read16(surface + 16);
    uint32_t spix = rt.mem().read32(surface + 20);
    uint32_t sfmt = rt.mem().read32(surface + 4);
    SurfaceFormatSpec srcf = read_surface_format(rt, surface);
    if (w <= 0 || h <= 0 || !spix || srcf.bytes <= 0) return 0u;
    uint32_t need = (uint32_t)std::max(0, h - 1) * spitch + (uint32_t)w * (uint32_t)srcf.bytes;
    if (!rt.mem().isMapped(spix, need)) return 0u;
    uint32_t out = make_surface_with_format(rt, w, h, dstf);
    uint32_t dpix = rt.mem().read32(out + 20);
    uint16_t dpitch = rt.mem().read16(out + 16);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint32_t spx = read_raw_pixel(rt, spix, (uint32_t)y * spitch + (uint32_t)x * (uint32_t)srcf.bytes, srcf.bytes);
            uint8_t rgba[4];
            unpack_pixel_to_rgba(rt, sfmt, srcf, spx, rgba);
            uint32_t dpx = pack_rgba_to_format(dstf, rgba[0], rgba[1], rgba[2], rgba[3]);
            write_raw_pixel(rt, dpix, (uint32_t)y * dpitch + (uint32_t)x * (uint32_t)dstf.bytes, dstf.bytes, dpx);
        }
    }
    uint32_t flags = rt.mem().read32(surface + 0);
    rt.mem().write32(out + 0, flags);
    uint32_t ofmt = rt.mem().read32(out + 4);
    if (sfmt && ofmt && rt.mem().isMapped(sfmt, 40) && rt.mem().isMapped(ofmt, 40)) {
        uint32_t src_key = rt.mem().read32(sfmt + 32);
        uint8_t rgba[4];
        unpack_pixel_to_rgba(rt, sfmt, srcf, src_key, rgba);
        rt.mem().write32(ofmt + 32, pack_rgba_to_format(dstf, rgba[0], rgba[1], rgba[2], rgba[3]));
        rt.mem().write8(ofmt + 36, rt.mem().read8(sfmt + 36));
    }
    return out;
}

static uint32_t map_rgb(Runtime &rt, uint32_t fmt, uint8_t r8, uint8_t g8, uint8_t b8) {
    if (fmt && rt.mem().isMapped(fmt, 32)) {
        SurfaceFormatSpec f;
        f.bits = rt.mem().read8(fmt + 4);
        f.bytes = rt.mem().read8(fmt + 5);
        f.indexed = f.bits <= 8;
        f.rloss = rt.mem().read8(fmt + 6);
        f.gloss = rt.mem().read8(fmt + 7);
        f.bloss = rt.mem().read8(fmt + 8);
        f.aloss = rt.mem().read8(fmt + 9);
        f.rshift = rt.mem().read8(fmt + 10);
        f.gshift = rt.mem().read8(fmt + 11);
        f.bshift = rt.mem().read8(fmt + 12);
        f.ashift = rt.mem().read8(fmt + 13);
        f.rmask = rt.mem().read32(fmt + 16);
        f.gmask = rt.mem().read32(fmt + 20);
        f.bmask = rt.mem().read32(fmt + 24);
        f.amask = rt.mem().read32(fmt + 28);
        return pack_rgba_to_format(f, r8, g8, b8, 255);
    }
    return (uint32_t)r8 | ((uint32_t)g8 << 8) | ((uint32_t)b8 << 16);
}

static uint32_t upper_blit(Runtime &rt, uint32_t src, uint32_t srcrect, uint32_t dst, uint32_t dstrect) {
    if (!src || !dst || !rt.mem().isMapped(src, 24) || !rt.mem().isMapped(dst, 24)) return (uint32_t)-1;
    int sw = (int32_t)rt.mem().read32(src + 8), sh = (int32_t)rt.mem().read32(src + 12);
    int dw = (int32_t)rt.mem().read32(dst + 8), dh = (int32_t)rt.mem().read32(dst + 12);
    uint16_t spitch = rt.mem().read16(src + 16), dpitch = rt.mem().read16(dst + 16);
    uint32_t spix = rt.mem().read32(src + 20), dpix = rt.mem().read32(dst + 20);
    uint32_t sfmt_addr = rt.mem().read32(src + 4);
    uint32_t dfmt_addr = rt.mem().read32(dst + 4);
    SurfaceFormatSpec sf = read_surface_format(rt, src);
    SurfaceFormatSpec df = read_surface_format(rt, dst);
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || !spix || !dpix || sf.bytes <= 0 || df.bytes <= 0) return (uint32_t)-1;
    int sx = 0, sy = 0, bw = sw, bh = sh;
    if (srcrect && rt.mem().isMapped(srcrect, 8)) {
        sx = (int16_t)rt.mem().read16(srcrect + 0);
        sy = (int16_t)rt.mem().read16(srcrect + 2);
        bw = (uint16_t)rt.mem().read16(srcrect + 4);
        bh = (uint16_t)rt.mem().read16(srcrect + 6);
    }
    int dx = 0, dy = 0;
    if (dstrect && rt.mem().isMapped(dstrect, 8)) {
        dx = (int16_t)rt.mem().read16(dstrect + 0);
        dy = (int16_t)rt.mem().read16(dstrect + 2);
    }
    if (sx < 0) { dx -= sx; bw += sx; sx = 0; }
    if (sy < 0) { dy -= sy; bh += sy; sy = 0; }
    if (dx < 0) { sx -= dx; bw += dx; dx = 0; }
    if (dy < 0) { sy -= dy; bh += dy; dy = 0; }
    bw = std::min({bw, sw - sx, dw - dx});
    bh = std::min({bh, sh - sy, dh - dy});
    if (bw <= 0 || bh <= 0) return 0u;
    uint32_t flags = rt.mem().read32(src + 0);
    uint32_t key = (sfmt_addr && rt.mem().isMapped(sfmt_addr, 36)) ? rt.mem().read32(sfmt_addr + 32) : 0xffffffffu;
    bool use_key = (flags & 0x00001000u) != 0;
    bool use_alpha = (flags & 0x00010000u) != 0;
    uint8_t global_alpha = (sfmt_addr && rt.mem().isMapped(sfmt_addr + 36, 1)) ? rt.mem().read8(sfmt_addr + 36) : 255;
    if (!use_alpha) global_alpha = 255;

    bool same_format = sf.bytes == df.bytes && sf.rmask == df.rmask && sf.gmask == df.gmask && sf.bmask == df.bmask && sf.amask == df.amask && sf.indexed == df.indexed;
    if (!use_key && global_alpha == 255 && same_format) {
        for (int y = 0; y < bh; ++y) {
            uint32_t srow = spix + (uint32_t)(sy + y) * spitch + (uint32_t)sx * (uint32_t)sf.bytes;
            uint32_t drow = dpix + (uint32_t)(dy + y) * dpitch + (uint32_t)dx * (uint32_t)df.bytes;
            uint32_t bytes = (uint32_t)bw * (uint32_t)sf.bytes;
            if (!rt.mem().isMapped(srow, bytes) || !rt.mem().isMapped(drow, bytes)) return (uint32_t)-1;
            std::memcpy(rt.mem().ptr(drow, bytes), rt.mem().ptr(srow, bytes), bytes);
        }
    } else {
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                uint32_t so = (uint32_t)(sy + y) * spitch + (uint32_t)(sx + x) * (uint32_t)sf.bytes;
                uint32_t doff = (uint32_t)(dy + y) * dpitch + (uint32_t)(dx + x) * (uint32_t)df.bytes;
                uint32_t spx = read_raw_pixel(rt, spix, so, sf.bytes);
                if (use_key && spx == key) continue;
                uint8_t sr[4];
                unpack_pixel_to_rgba(rt, sfmt_addr, sf, spx, sr);
                if (global_alpha != 255) {
                    uint32_t dpx0 = read_raw_pixel(rt, dpix, doff, df.bytes);
                    uint8_t dr[4];
                    unpack_pixel_to_rgba(rt, dfmt_addr, df, dpx0, dr);
                    unsigned a = global_alpha;
                    sr[0] = (uint8_t)((sr[0] * a + dr[0] * (255u - a) + 127u) / 255u);
                    sr[1] = (uint8_t)((sr[1] * a + dr[1] * (255u - a) + 127u) / 255u);
                    sr[2] = (uint8_t)((sr[2] * a + dr[2] * (255u - a) + 127u) / 255u);
                    sr[3] = 255;
                }
                uint32_t dpx = pack_rgba_to_format(df, sr[0], sr[1], sr[2], sr[3]);
                write_raw_pixel(rt, dpix, doff, df.bytes, dpx);
            }
        }
    }
    if (dstrect && rt.mem().isMapped(dstrect, 8)) {
        rt.mem().write16(dstrect + 0, (uint16_t)dx);
        rt.mem().write16(dstrect + 2, (uint16_t)dy);
        rt.mem().write16(dstrect + 4, (uint16_t)bw);
        rt.mem().write16(dstrect + 6, (uint16_t)bh);
    }
    return 0u;
}

static uint32_t fill_surface(Runtime &rt, uint32_t surface, uint32_t rect, uint32_t color) {
    if (!surface || !rt.mem().isMapped(surface, 24)) return (uint32_t)-1;
    int w = (int32_t)rt.mem().read32(surface + 8);
    int h = (int32_t)rt.mem().read32(surface + 12);
    uint16_t pitch = rt.mem().read16(surface + 16);
    uint32_t pixels = rt.mem().read32(surface + 20);
    SurfaceFormatSpec f = read_surface_format(rt, surface);
    if (w <= 0 || h <= 0 || !pixels || f.bytes <= 0 || !rt.mem().isMapped(pixels, (uint32_t)std::max(0, h - 1) * pitch + (uint32_t)w * (uint32_t)f.bytes)) return (uint32_t)-1;
    int x0 = 0, y0 = 0, rw = w, rh = h;
    if (rect && rt.mem().isMapped(rect, 8)) {
        x0 = (int16_t)rt.mem().read16(rect + 0);
        y0 = (int16_t)rt.mem().read16(rect + 2);
        rw = (uint16_t)rt.mem().read16(rect + 4);
        rh = (uint16_t)rt.mem().read16(rect + 6);
    }
    int x1 = std::min(w, x0 + rw);
    int y1 = std::min(h, y0 + rh);
    x0 = std::max(0, x0);
    y0 = std::max(0, y0);
    if (x1 <= x0 || y1 <= y0) return 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            write_raw_pixel(rt, pixels, (uint32_t)y * pitch + (uint32_t)x * (uint32_t)f.bytes, f.bytes, color);
        }
    }
    return 0;
}

static uint32_t set_surface_palette(Runtime &rt, uint32_t surf, uint32_t colors, int first, int n) {
    if (!surf || !colors || !rt.mem().isMapped(surf, 8) || n <= 0) return 0u;
    uint32_t fmt = rt.mem().read32(surf + 4);
    if (!fmt || !rt.mem().isMapped(fmt, 8)) return 0u;
    uint32_t pal = rt.mem().read32(fmt + 0);
    if (!pal || !rt.mem().isMapped(pal, 8)) {
        pal = create_palette(rt, 256);
        rt.mem().write32(fmt + 0, pal);
    }
    int total = std::max(0, (int32_t)rt.mem().read32(pal + 0));
    uint32_t dst = rt.mem().read32(pal + 4);
    if (!dst || first < 0 || first >= total) return 0u;
    n = std::min(n, total - first);
    if (!rt.mem().isMapped(colors, (uint32_t)n * 4u) || !rt.mem().isMapped(dst + (uint32_t)first * 4u, (uint32_t)n * 4u)) return 0u;
    rt.mem().writeBlock(dst + (uint32_t)first * 4u, rt.mem().ptr(colors, (uint32_t)n * 4u), (size_t)n * 4u);
    return 1u;
}


#if defined(CAANOO_HAVE_SDL2_HEADERS)
class Sdl2SoftwareVideo {
public:
    bool open(Runtime &rt, int w, int h) {
        w = std::max(1, w);
        h = std::max(1, h);
        if (window_ && w == width_ && h == height_) return true;
        close();
        if (!load()) return false;
        if (SDL_InitSubSystem && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
            logError("SDL_InitSubSystem(video) failed");
            return false;
        }
        uint32_t flags = SDL_WINDOW_SHOWN;
        if (rt.options().window_resizable) flags |= SDL_WINDOW_RESIZABLE;
        if (rt.options().window_fullscreen) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        window_ = SDL_CreateWindow ? SDL_CreateWindow("Caanoo SDL software framebuffer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags) : nullptr;
        if (!window_) { logError("SDL_CreateWindow failed"); return false; }
        if (SDL_SetWindowMinimumSize) SDL_SetWindowMinimumSize(window_, w, h);
        renderer_ = SDL_CreateRenderer ? SDL_CreateRenderer(window_, -1, 0) : nullptr;
        if (!renderer_) { logError("SDL_CreateRenderer failed"); close(); return false; }
        texture_ = SDL_CreateTexture ? SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h) : nullptr;
        if (!texture_) { logError("SDL_CreateTexture failed"); close(); return false; }
        width_ = w;
        height_ = h;
        ready_ = true;
        std::cerr << "video: SDL2 software framebuffer window " << width_ << "x" << height_ << " ready\n";
        return true;
    }

    void setTitle(const std::string &title) {
        if (!title.empty()) pending_title_ = title;
        if (ready_ && SDL_SetWindowTitle && !pending_title_.empty()) SDL_SetWindowTitle(window_, pending_title_.c_str());
    }

    void close() {
        if (texture_ && SDL_DestroyTexture) SDL_DestroyTexture(texture_);
        if (renderer_ && SDL_DestroyRenderer) SDL_DestroyRenderer(renderer_);
        if (window_ && SDL_DestroyWindow) SDL_DestroyWindow(window_);
        texture_ = nullptr;
        renderer_ = nullptr;
        window_ = nullptr;
        ready_ = false;
        width_ = height_ = 0;
    }

    bool present(Runtime &rt, uint32_t surface) {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (!surface_to_rgba(rt, surface, rgba, w, h)) return false;
        if (!ready_ || w != width_ || h != height_) {
            if (!open(rt, w, h)) return false;
        }
        if (SDL_SetWindowTitle && !pending_title_.empty()) SDL_SetWindowTitle(window_, pending_title_.c_str());
        pump(rt);
        const int pitch = w * 4;
        if (SDL_UpdateTexture && SDL_UpdateTexture(texture_, nullptr, rgba.data(), pitch) != 0) {
            logError("SDL_UpdateTexture failed");
            return false;
        }
        if (SDL_RenderClear) SDL_RenderClear(renderer_);
        if (SDL_RenderCopy) SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
        if (SDL_RenderPresent) SDL_RenderPresent(renderer_);
        return true;
    }

    void pump(Runtime &rt) {
        if (!SDL_PollEvent) return;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                std::cerr << "input: SDL software quit requested runtime exit\n";
                requestRuntimeStop(0);
                continue;
            }
#if defined(CAANOO_HAVE_SDL2_HEADERS)
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                std::cerr << "input: SDL software window close requested runtime exit\n";
                requestRuntimeStop(0);
                continue;
            }
#endif
            if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                const bool down = ev.type == SDL_KEYDOWN;
                const int sym = ev.key.keysym.sym;
                const int mod = ev.key.keysym.mod;
                if (down && (sym == SDLK_F11 || (sym == SDLK_RETURN && (mod & KMOD_ALT)))) {
                    toggleFullscreen();
                    continue;
                }
                if (down && sym == SDLK_ESCAPE && fullscreen_) {
                    toggleFullscreen();
                    continue;
                }
                if (down && (sym == 'c' || sym == 'C') && (mod & KMOD_CTRL)) {
                    std::cerr << "input: Ctrl+C requested force exit\n";
                    requestRuntimeStop(130);
                    continue;
                }
                hostWindowKeyEvent(rt, sdlToCommonKey(sym), down);
            } else if (ev.type == SDL_MOUSEMOTION) {
                const uint8_t buttons = (uint8_t)(ev.motion.state & 0xff);
                /* Desktop hover is not a Caanoo touchscreen contact.  Ignore
                 * zero-button motion so moving the host cursor into the window
                 * cannot synthesize a guest touch/mouse event. */
                if (!buttons) continue;
                int gx = width_ > 0 ? (ev.motion.x * 320 / width_) : ev.motion.x;
                int gy = height_ > 0 ? (ev.motion.y * 240 / height_) : ev.motion.y;
                hostWindowMouseMotion(rt, gx, gy, buttons);
            } else if (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) {
                int gx = width_ > 0 ? (ev.button.x * 320 / width_) : ev.button.x;
                int gy = height_ > 0 ? (ev.button.y * 240 / height_) : ev.button.y;
                hostWindowMouseButton(rt, gx, gy, (uint8_t)ev.button.button, ev.type == SDL_MOUSEBUTTONDOWN);
            }
        }
    }

private:
    static unsigned long sdlToCommonKey(int key) {
        switch (key) {
            case SDLK_BACKSPACE: return 0xff08;
            case SDLK_TAB: return 0xff09;
            case SDLK_RETURN: return 0xff0d;
            case SDLK_ESCAPE: return 0xff1b;
            case SDLK_LEFT: return 0xff51;
            case SDLK_UP: return 0xff52;
            case SDLK_RIGHT: return 0xff53;
            case SDLK_DOWN: return 0xff54;
            case SDLK_KP_ENTER: return 0xff8d;
            default: return (key >= 0 && key < 128) ? (unsigned long)key : 0ul;
        }
    }

    bool load() {
        if (load_attempted_) return available_;
        load_attempted_ = true;
        std::vector<std::string> libs = {
            "libSDL2-2.0.so.0",
            "libSDL2.so",
            "SDL2.dll"
        };
        for (const auto &name : libs) {
            lib_ = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
            if (lib_) break;
        }
        if (!lib_) {
            std::cerr << "video: SDL2 software framebuffer unavailable: could not load libSDL2\n";
            return false;
        }
#define SWSDL_SYM(name) name = reinterpret_cast<decltype(name)>(dlsym(lib_, #name))
        SWSDL_SYM(SDL_InitSubSystem);
        SWSDL_SYM(SDL_CreateWindow);
        SWSDL_SYM(SDL_DestroyWindow);
        SWSDL_SYM(SDL_CreateRenderer);
        SWSDL_SYM(SDL_DestroyRenderer);
        SWSDL_SYM(SDL_CreateTexture);
        SWSDL_SYM(SDL_DestroyTexture);
        SWSDL_SYM(SDL_UpdateTexture);
        SWSDL_SYM(SDL_RenderClear);
        SWSDL_SYM(SDL_RenderCopy);
        SWSDL_SYM(SDL_RenderPresent);
        SWSDL_SYM(SDL_PollEvent);
        SWSDL_SYM(SDL_SetWindowTitle);
        SWSDL_SYM(SDL_SetWindowMinimumSize);
        SWSDL_SYM(SDL_SetWindowFullscreen);
        SWSDL_SYM(SDL_GetWindowFlags);
        SWSDL_SYM(SDL_GetError);
#undef SWSDL_SYM
        available_ = SDL_InitSubSystem && SDL_CreateWindow && SDL_CreateRenderer && SDL_CreateTexture &&
                     SDL_UpdateTexture && SDL_RenderCopy && SDL_RenderPresent && SDL_PollEvent;
        if (!available_) std::cerr << "video: SDL2 software framebuffer unavailable: missing required SDL2 symbols\n";
        return available_;
    }

    void toggleFullscreen() {
        if (!ready_ || !SDL_SetWindowFullscreen) return;
        fullscreen_ = !fullscreen_;
        SDL_SetWindowFullscreen(window_, fullscreen_ ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    }

    void logError(const char *what) const {
        const char *err = SDL_GetError ? SDL_GetError() : nullptr;
        std::cerr << "video: " << what << (err && *err ? ": " : "") << (err && *err ? err : "") << "\n";
    }

    void *lib_ = nullptr;
    bool load_attempted_ = false;
    bool available_ = false;
    bool ready_ = false;
    bool fullscreen_ = false;
    int width_ = 0;
    int height_ = 0;
    std::string pending_title_;
    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_Texture *texture_ = nullptr;

    int (*SDL_InitSubSystem)(uint32_t) = nullptr;
    SDL_Window *(*SDL_CreateWindow)(const char*, int, int, int, int, uint32_t) = nullptr;
    void (*SDL_DestroyWindow)(SDL_Window*) = nullptr;
    SDL_Renderer *(*SDL_CreateRenderer)(SDL_Window*, int, uint32_t) = nullptr;
    void (*SDL_DestroyRenderer)(SDL_Renderer*) = nullptr;
    SDL_Texture *(*SDL_CreateTexture)(SDL_Renderer*, uint32_t, int, int, int) = nullptr;
    void (*SDL_DestroyTexture)(SDL_Texture*) = nullptr;
    int (*SDL_UpdateTexture)(SDL_Texture*, const SDL_Rect*, const void*, int) = nullptr;
    int (*SDL_RenderClear)(SDL_Renderer*) = nullptr;
    int (*SDL_RenderCopy)(SDL_Renderer*, SDL_Texture*, const SDL_Rect*, const SDL_Rect*) = nullptr;
    void (*SDL_RenderPresent)(SDL_Renderer*) = nullptr;
    int (*SDL_PollEvent)(SDL_Event*) = nullptr;
    void (*SDL_SetWindowTitle)(SDL_Window*, const char*) = nullptr;
    void (*SDL_SetWindowMinimumSize)(SDL_Window*, int, int) = nullptr;
    int (*SDL_SetWindowFullscreen)(SDL_Window*, uint32_t) = nullptr;
    uint32_t (*SDL_GetWindowFlags)(SDL_Window*) = nullptr;
    const char *(*SDL_GetError)() = nullptr;
};
#else
class Sdl2SoftwareVideo {
public:
    bool open(Runtime&, int, int) { return false; }
    bool present(Runtime&, uint32_t) { return false; }
    void pump(Runtime&) {}
    void close() {}
    void setTitle(const std::string&) {}
};
#endif

static Sdl2SoftwareVideo g_sw_video;

template <class NextArg>
static std::string formatWith(Runtime &rt, uint32_t fmtp, NextArg nextArg) {
    std::string fmt = rt.mem().readCString(fmtp);
    std::string out;
    for (size_t i=0;i<fmt.size();++i) {
        if (fmt[i] != '%' || i+1 >= fmt.size()) { out.push_back(fmt[i]); continue; }
        if (fmt[i+1] == '%') { out.push_back('%'); ++i; continue; }
        size_t j = i + 1;
        bool longlong = false;
        while (j < fmt.size() && std::strchr("-+ #0*.0123456789hlLzjt", fmt[j])) {
            if (fmt[j] == 'l' && j + 1 < fmt.size() && fmt[j+1] == 'l') longlong = true;
            j++;
        }
        char conv = j < fmt.size() ? fmt[j] : 0;
        char buf[256] = {0};
        uint32_t a = nextArg();
        switch (conv) {
            case 's': { std::string s = a ? rt.mem().readCString(a, 1<<20) : std::string("(null)"); out += s; break; }
            case 'c': out.push_back((char)a); break;
            case 'd': case 'i': {
                if (longlong) { uint32_t hi = nextArg(); long long v = (long long)((uint64_t)a | ((uint64_t)hi << 32)); std::snprintf(buf,sizeof(buf),"%lld",v); }
                else std::snprintf(buf,sizeof(buf),"%d",(int32_t)a);
                out += buf; break;
            }
            case 'u': {
                if (longlong) { uint32_t hi = nextArg(); unsigned long long v = (uint64_t)a | ((uint64_t)hi << 32); std::snprintf(buf,sizeof(buf),"%llu",v); }
                else std::snprintf(buf,sizeof(buf),"%u",a);
                out += buf; break;
            }
            case 'x': std::snprintf(buf,sizeof(buf),"%x",a); out += buf; break;
            case 'X': std::snprintf(buf,sizeof(buf),"%X",a); out += buf; break;
            case 'p': std::snprintf(buf,sizeof(buf),"0x%x",a); out += buf; break;
            case 'f': { float f = rf(a); std::snprintf(buf,sizeof(buf),"%f",f); out += buf; break; }
            default: out.push_back('%'); if (conv) out.push_back(conv); break;
        }
        i = j;
    }
    return out;
}

static std::string simpleFormatFrom(Runtime &rt, uint32_t fmtp, unsigned first_vararg_reg, uint32_t first_stack_arg) {
    // ARM EABI passes the first four 32-bit argument words in r0-r3.  Earlier
    // versions only used register varargs for printf(fmt,...), and treated
    // sprintf(dst,fmt,...) / fprintf(file,fmt,...) as stack-only.  That was
    // wrong: their varargs begin in r2 and then continue on the stack.  Rhythmos
    // uses sprintf-style path construction for package indices; dropping r2/r3
    // can turn "package/foo/foo.index" into ".index" and later crash.
    unsigned regarg = first_vararg_reg;
    unsigned stackarg = 0;
    auto nextArg = [&]() -> uint32_t {
        if (regarg < 4) return rt.r(regarg++);
        return rt.mem().read32(first_stack_arg + 4 * stackarg++);
    };
    return formatWith(rt, fmtp, nextArg);
}

static std::string simpleFormat(Runtime &rt, uint32_t fmtp, uint32_t first_stack_arg, bool args_in_regs_after_fmt) {
    return simpleFormatFrom(rt, fmtp, args_in_regs_after_fmt ? 1u : 4u, first_stack_arg);
}

static std::string simpleFormatVa(Runtime &rt, uint32_t fmtp, uint32_t va_list_addr) {
    uint32_t cursor = va_list_addr;
    // On the Caanoo ARM EABI binaries seen so far, va_list points at the saved
    // vararg words.  Some toolchains wrap that pointer in a one-field struct;
    // if the first word looks like a stack address, follow it.
    if (rt.mem().isMapped(va_list_addr, 4)) {
        uint32_t possible = rt.mem().read32(va_list_addr);
        if (possible >= 0xbe000000u - 4u * 1024u * 1024u && rt.mem().isMapped(possible, 4)) cursor = possible;
    }
    auto nextArg = [&]() -> uint32_t {
        uint32_t v = rt.mem().read32(cursor);
        cursor += 4;
        return v;
    };
    return formatWith(rt, fmtp, nextArg);
}

static uint32_t host_sscanf(Runtime &r) {
    std::string input = r.r(0) ? r.mem().readCString(r.r(0), 1u << 20) : std::string();
    std::string fmt = r.r(1) ? r.mem().readCString(r.r(1), 1u << 16) : std::string();
    const char *s = input.c_str();
    const char *f = fmt.c_str();
    unsigned regarg = 2;
    unsigned stackarg = 0;
    auto nextPtr = [&]() -> uint32_t {
        if (regarg < 4) return r.r(regarg++);
        return r.mem().read32(r.sp() + 4 * stackarg++);
    };
    int assigned = 0;
    while (*f) {
        if (std::isspace((unsigned char)*f)) {
            while (std::isspace((unsigned char)*f)) ++f;
            while (std::isspace((unsigned char)*s)) ++s;
            continue;
        }
        if (*f != '%') {
            if (*s != *f) break;
            ++s; ++f;
            continue;
        }
        ++f;
        if (*f == '%') { if (*s != '%') break; ++s; ++f; continue; }
        bool suppress = false;
        if (*f == '*') { suppress = true; ++f; }
        int width = 0;
        while (std::isdigit((unsigned char)*f)) { width = width * 10 + (*f - '0'); ++f; }
        bool long_flag = false;
        if (*f == 'l' || *f == 'h') { long_flag = (*f == 'l'); ++f; if (*f == 'l' || *f == 'h') ++f; }
        char conv = *f++;
        if (conv != 'c' && conv != '[') while (std::isspace((unsigned char)*s)) ++s;
        if (!*s && conv != 'c') break;
        uint32_t dst = suppress ? 0 : nextPtr();
        const char *start = s;
        char *endp = nullptr;
        if (conv == 'd' || conv == 'i') {
            long v = std::strtol(s, &endp, conv == 'i' ? 0 : 10);
            if (endp == s) break;
            if (!suppress && dst) r.mem().write32(dst, (uint32_t)(int32_t)v);
            s = endp; if (!suppress) ++assigned;
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            int base = (conv == 'o') ? 8 : ((conv == 'u') ? 10 : 16);
            unsigned long v = std::strtoul(s, &endp, base);
            if (endp == s) break;
            if (!suppress && dst) r.mem().write32(dst, (uint32_t)v);
            s = endp; if (!suppress) ++assigned;
        } else if (conv == 'f' || conv == 'g' || conv == 'e' || conv == 'E') {
            double v = std::strtod(s, &endp);
            if (endp == s) break;
            if (!suppress && dst) {
                if (long_flag) {
                    uint64_t raw; std::memcpy(&raw, &v, 8);
                    r.mem().write32(dst, (uint32_t)raw);
                    r.mem().write32(dst + 4, (uint32_t)(raw >> 32));
                } else {
                    float fv = (float)v;
                    r.mem().write32(dst, wf(fv));
                }
            }
            s = endp; if (!suppress) ++assigned;
        } else if (conv == 's') {
            const char *p = s;
            int n = 0;
            while (*p && !std::isspace((unsigned char)*p) && (!width || n < width)) { ++p; ++n; }
            if (p == s) break;
            if (!suppress && dst) {
                r.mem().writeBlock(dst, s, (size_t)n);
                r.mem().write8(dst + (uint32_t)n, 0);
            }
            s = p; if (!suppress) ++assigned;
        } else if (conv == 'c') {
            int n = width ? width : 1;
            if ((int)std::strlen(s) < n) break;
            if (!suppress && dst) r.mem().writeBlock(dst, s, (size_t)n);
            s += n; if (!suppress) ++assigned;
        } else if (conv == '[') {
            bool negate = false;
            if (*f == '^') { negate = true; ++f; }
            bool table[256] = {};
            if (*f == ']') { table[(unsigned char)']'] = true; ++f; }
            while (*f && *f != ']') {
                if (f[1] == '-' && f[2] && f[2] != ']') {
                    unsigned char a = (unsigned char)f[0], b = (unsigned char)f[2];
                    if (a <= b) for (unsigned c=a; c<=b; ++c) table[c] = true;
                    f += 3;
                } else {
                    table[(unsigned char)*f++] = true;
                }
            }
            if (*f == ']') ++f;
            const char *p = s;
            int n = 0;
            while (*p && (!width || n < width)) {
                bool in = table[(unsigned char)*p];
                if (negate ? in : !in) break;
                ++p; ++n;
            }
            if (p == s) break;
            if (!suppress && dst) {
                r.mem().writeBlock(dst, s, (size_t)n);
                r.mem().write8(dst + (uint32_t)n, 0);
            }
            s = p; if (!suppress) ++assigned;
        } else if (conv == 'n') {
            if (!suppress && dst) r.mem().write32(dst, (uint32_t)(s - input.c_str()));
        } else {
            break;
        }
        (void)start;
    }
    return (uint32_t)assigned;
}

static uint32_t host_fgetc(Runtime &r) {
    FILE *f = (FILE*)r.handle(r.r(0), "FILE");
    int ch = f ? std::fgetc(f) : EOF;
    if (ch == EOF) {
        // Some Caanoo games include a brittle INI scanner that reads until '='
        // without checking EOF.  If the next ARM instruction is exactly
        // "cmp r0, #'='", synthesize '=' so the scanner can unwind and return
        // its documented default-missing-key result instead of walking off the
        // emulated stack.
        uint32_t next = r.lr() & ~3u;
        if (r.mem().isMapped(next, 4) && r.mem().read32(next) == 0xe350003du)
            return (uint32_t)'=';
        return (uint32_t)EOF;
    }
    return (uint32_t)(unsigned char)ch;
}



struct EmuSocket {
    int host_fd = -1;
    int domain = 0;
    int type = 0;
    int protocol = 0;
};

class NetworkBridge {
public:
    uint32_t create(Runtime &rt, int domain, int type, int protocol) {
        if (rt.options().network_mode == "offline") return fail_errno(rt, EAFNOSUPPORT);
        int fd = ::socket(domain, type, protocol);
        if (fd < 0) return set_errno_ret(rt, -1);
        int emu = allocEmuFd();
        if (emu < 0) { int saved = errno; ::close(fd); errno = saved ? saved : EMFILE; return set_errno_ret(rt, -1); }
        sockets_[emu] = {fd, domain, type, protocol};
        if (rt.options().network_trace) std::cerr << "net: socket domain=" << domain << " type=" << type << " proto=" << protocol << " -> emu_fd=" << emu << " host_fd=" << fd << "\n";
        return (uint32_t)emu;
    }

    bool exists(int emu_fd) const { return sockets_.find(emu_fd) != sockets_.end(); }
    int hostFd(int emu_fd) const { auto it=sockets_.find(emu_fd); return it==sockets_.end() ? -1 : it->second.host_fd; }

    uint32_t close(Runtime &rt, int emu_fd) {
        auto it = sockets_.find(emu_fd);
        if (it == sockets_.end()) return fail_errno(rt, EBADF);
        int h = it->second.host_fd;
        sockets_.erase(it);
        int rc = ::close(h);
        if (rt.options().network_trace) std::cerr << "net: close emu_fd=" << emu_fd << " host_fd=" << h << " rc=" << rc << " errno=" << errno << "\n";
        return set_errno_ret(rt, rc);
    }

    uint32_t connect(Runtime &rt, int emu_fd, uint32_t arm_addr, uint32_t arm_len) {
        auto it = sockets_.find(emu_fd);
        if (it == sockets_.end()) return fail_errno(rt, EBADF);
        sockaddr_storage ss{};
        socklen_t slen = copySockaddrFromArm(rt, arm_addr, arm_len, ss);
        if (slen == 0) return fail_errno(rt, EINVAL);
        applyRedirect(rt, ss, slen);
        int fd = it->second.host_fd;
        int flags = ::fcntl(fd, F_GETFL, 0);
        const bool already_nonblock = flags >= 0 && (flags & O_NONBLOCK);
        if (!already_nonblock && rt.options().network_connect_timeout_ms > 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&ss), slen);
        int saved_errno = errno;
        if (rc < 0 && saved_errno == EINPROGRESS && !already_nonblock && rt.options().network_connect_timeout_ms > 0) {
            pollfd pfd{}; pfd.fd = fd; pfd.events = POLLOUT;
            int prc = ::poll(&pfd, 1, (int)rt.options().network_connect_timeout_ms);
            if (prc > 0) {
                int soerr = 0; socklen_t olen = sizeof(soerr);
                if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &olen) == 0 && soerr == 0) { rc = 0; saved_errno = 0; }
                else { rc = -1; saved_errno = soerr ? soerr : errno; }
            } else if (prc == 0) { rc = -1; saved_errno = ETIMEDOUT; }
            else { rc = -1; saved_errno = errno; }
        }
        if (!already_nonblock && rt.options().network_connect_timeout_ms > 0 && flags >= 0) ::fcntl(fd, F_SETFL, flags);
        errno = saved_errno;
        if (rt.options().network_trace) std::cerr << "net: connect emu_fd=" << emu_fd << " " << describeSockaddr(ss, slen) << " rc=" << rc << " errno=" << saved_errno << "\n";
        return set_errno_ret(rt, rc);
    }

    uint32_t bind(Runtime &rt, int emu_fd, uint32_t arm_addr, uint32_t arm_len) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        sockaddr_storage ss{}; socklen_t slen=copySockaddrFromArm(rt, arm_addr, arm_len, ss); if(!slen) return fail_errno(rt, EINVAL);
        int rc=::bind(it->second.host_fd, reinterpret_cast<sockaddr*>(&ss), slen); if(rt.options().network_trace) std::cerr<<"net: bind emu_fd="<<emu_fd<<" rc="<<rc<<" errno="<<errno<<"\n"; return set_errno_ret(rt, rc);
    }

    uint32_t listen(Runtime &rt, int emu_fd, int backlog) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        int rc=::listen(it->second.host_fd, backlog); return set_errno_ret(rt, rc);
    }

    uint32_t accept(Runtime &rt, int emu_fd, uint32_t arm_addr, uint32_t arm_lenp) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        sockaddr_storage ss{}; socklen_t slen=sizeof(ss);
        int h=::accept(it->second.host_fd, reinterpret_cast<sockaddr*>(&ss), arm_addr ? &slen : nullptr);
        if(h<0) return set_errno_ret(rt, -1);
        int child=allocEmuFd(); if(child < 0) { int saved = errno; ::close(h); errno = saved ? saved : EMFILE; return set_errno_ret(rt, -1); } sockets_[child]={h,it->second.domain,it->second.type,it->second.protocol};
        if(arm_addr && arm_lenp) copySockaddrToArm(rt, arm_addr, arm_lenp, ss, slen);
        if(rt.options().network_trace) std::cerr<<"net: accept emu_fd="<<emu_fd<<" -> "<<child<<" host_fd="<<h<<"\n";
        return (uint32_t)child;
    }

    uint32_t send(Runtime &rt, int emu_fd, uint32_t buf, uint32_t len, int flags) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        ssize_t rc=::send(it->second.host_fd, rt.mem().ptr(buf, len), len, flags);
        return set_errno_ret(rt, rc < 0 ? -1 : (int)rc);
    }

    uint32_t recv(Runtime &rt, int emu_fd, uint32_t buf, uint32_t len, int flags) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        ssize_t rc=::recv(it->second.host_fd, rt.mem().ptr(buf, len), len, flags);
        return set_errno_ret(rt, rc < 0 ? -1 : (int)rc);
    }

    uint32_t sendto(Runtime &rt, int emu_fd, uint32_t buf, uint32_t len, int flags, uint32_t arm_addr, uint32_t arm_len) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        sockaddr_storage ss{}; socklen_t slen=0; sockaddr* sa=nullptr;
        if(arm_addr && arm_len) { slen=copySockaddrFromArm(rt, arm_addr, arm_len, ss); if(!slen) return fail_errno(rt, EINVAL); applyRedirect(rt, ss, slen); sa=reinterpret_cast<sockaddr*>(&ss); }
        ssize_t rc=::sendto(it->second.host_fd, rt.mem().ptr(buf, len), len, flags, sa, slen);
        return set_errno_ret(rt, rc < 0 ? -1 : (int)rc);
    }

    uint32_t recvfrom(Runtime &rt, int emu_fd, uint32_t buf, uint32_t len, int flags, uint32_t arm_addr, uint32_t arm_lenp) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        sockaddr_storage ss{}; socklen_t slen=sizeof(ss);
        ssize_t rc=::recvfrom(it->second.host_fd, rt.mem().ptr(buf, len), len, flags,
                              arm_addr ? reinterpret_cast<sockaddr*>(&ss) : nullptr,
                              arm_addr ? &slen : nullptr);
        if(rc>=0 && arm_addr && arm_lenp) copySockaddrToArm(rt, arm_addr, arm_lenp, ss, slen);
        return set_errno_ret(rt, rc < 0 ? -1 : (int)rc);
    }

    uint32_t setsockopt(Runtime &rt, int emu_fd, int level, int optname, uint32_t optval, uint32_t optlen) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        const void *p = optval ? rt.mem().ptr(optval, optlen) : nullptr;
        int rc=::setsockopt(it->second.host_fd, level, optname, p, (socklen_t)optlen);
        return set_errno_ret(rt, rc);
    }

    uint32_t getsockopt(Runtime &rt, int emu_fd, int level, int optname, uint32_t optval, uint32_t optlenp) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        socklen_t len = optlenp ? rt.mem().read32(optlenp) : 0;
        std::vector<uint8_t> tmp(len ? len : 256);
        int rc=::getsockopt(it->second.host_fd, level, optname, optval ? tmp.data() : nullptr, &len);
        if(rc==0 && optval && len) rt.mem().writeBlock(optval, tmp.data(), len);
        if(rc==0 && optlenp) rt.mem().write32(optlenp, len);
        return set_errno_ret(rt, rc);
    }

    uint32_t getSockName(Runtime &rt, int emu_fd, uint32_t arm_addr, uint32_t arm_lenp, bool peer) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        sockaddr_storage ss{}; socklen_t slen=sizeof(ss);
        int rc = peer ? ::getpeername(it->second.host_fd, reinterpret_cast<sockaddr*>(&ss), &slen)
                      : ::getsockname(it->second.host_fd, reinterpret_cast<sockaddr*>(&ss), &slen);
        if(rc==0 && arm_addr && arm_lenp) copySockaddrToArm(rt, arm_addr, arm_lenp, ss, slen);
        return set_errno_ret(rt, rc);
    }

    uint32_t fcntl(Runtime &rt, int emu_fd, int cmd, uint32_t arg) {
        auto it=sockets_.find(emu_fd); if(it==sockets_.end()) return fail_errno(rt, EBADF);
        int rc = ::fcntl(it->second.host_fd, cmd, (long)arg);
        return set_errno_ret(rt, rc);
    }

    uint32_t select(Runtime &rt, int nfds, uint32_t readp, uint32_t writep, uint32_t exceptp, uint32_t timeoutp) {
        if (rt.options().network_mode == "offline") return offlineSelect(rt, readp, writep, exceptp, timeoutp);
        fd_set hr, hw, he;
        FD_ZERO(&hr); FD_ZERO(&hw); FD_ZERO(&he);
        int host_max = -1;
        std::vector<std::pair<int,int>> read_map, write_map, except_map;
        auto ingest = [&](uint32_t arm_set, fd_set *host_set, std::vector<std::pair<int,int>> &map) {
            if (!arm_set) return;
            for (int emu=0; emu<nfds && emu<1024; ++emu) {
                if (!armFdIsSet(rt, arm_set, emu)) continue;
                int h = hostFd(emu);
                if (h >= 0 && h < FD_SETSIZE) { FD_SET(h, host_set); host_max = std::max(host_max, h); map.push_back({emu,h}); }
            }
        };
        ingest(readp, &hr, read_map); ingest(writep, &hw, write_map); ingest(exceptp, &he, except_map);
        timeval tv{}; timeval *tvp=nullptr;
        if(timeoutp){ tv.tv_sec=(long)rt.mem().read32(timeoutp); tv.tv_usec=(long)rt.mem().read32(timeoutp+4); tvp=&tv; }
        int rc;
        if (host_max < 0) {
            rc = 0;
            if (tvp && (tv.tv_sec || tv.tv_usec)) ::select(0, nullptr, nullptr, nullptr, tvp);
        } else {
            rc = ::select(host_max+1, readp?&hr:nullptr, writep?&hw:nullptr, exceptp?&he:nullptr, tvp);
        }
        int saved_errno = errno;
        if (rc >= 0) {
            auto emit = [&](uint32_t arm_set, fd_set *host_set, const std::vector<std::pair<int,int>> &map) {
                if (!arm_set) return;
                armFdZero(rt, arm_set);
                for (auto [emu,h] : map) if (FD_ISSET(h, host_set)) armFdSet(rt, arm_set, emu);
            };
            emit(readp, &hr, read_map); emit(writep, &hw, write_map); emit(exceptp, &he, except_map);
            if(timeoutp && tvp) { rt.mem().write32(timeoutp, (uint32_t)tv.tv_sec); rt.mem().write32(timeoutp+4, (uint32_t)tv.tv_usec); }
        }
        errno = saved_errno;
        return set_errno_ret(rt, rc);
    }

private:
    std::unordered_map<int, EmuSocket> sockets_;
    int next_fd_ = 32;

    int allocEmuFd() {
        for (int i=0; i<1024; ++i) {
            int fd = 32 + ((next_fd_ - 32 + i) % (1024 - 32));
            if (!sockets_.count(fd)) { next_fd_ = fd + 1; if(next_fd_ >= 1024) next_fd_ = 32; return fd; }
        }
        return -1;
    }

    static bool armFdIsSet(Runtime &rt, uint32_t set, int fd) {
        if (!set || fd < 0 || fd >= 1024 || !rt.mem().isMapped(set + (uint32_t)(fd/32)*4, 4)) return false;
        return (rt.mem().read32(set + (uint32_t)(fd/32)*4) & (1u << (fd % 32))) != 0;
    }
    static void armFdSet(Runtime &rt, uint32_t set, int fd) {
        if (!set || fd < 0 || fd >= 1024 || !rt.mem().isMapped(set + (uint32_t)(fd/32)*4, 4)) return;
        uint32_t p=set+(uint32_t)(fd/32)*4; rt.mem().write32(p, rt.mem().read32(p) | (1u << (fd % 32)));
    }
    static void armFdZero(Runtime &rt, uint32_t set) {
        if (set && rt.mem().isMapped(set, 128)) std::memset(rt.mem().ptr(set,128), 0, 128);
    }
    static uint32_t offlineSelect(Runtime &rt, uint32_t readp, uint32_t writep, uint32_t exceptp, uint32_t timeoutp) {
        if(readp) armFdZero(rt, readp); if(writep) armFdZero(rt, writep); if(exceptp) armFdZero(rt, exceptp);
        if (timeoutp) { timeval tv{}; tv.tv_sec=(long)rt.mem().read32(timeoutp); tv.tv_usec=(long)rt.mem().read32(timeoutp+4); if(tv.tv_sec||tv.tv_usec) ::select(0,nullptr,nullptr,nullptr,&tv); }
        errno = 0; rt.mem().write32(arm_errno_addr(rt), 0); return 0;
    }

    static socklen_t copySockaddrFromArm(Runtime &rt, uint32_t arm_addr, uint32_t arm_len, sockaddr_storage &ss) {
        if (!arm_addr || !arm_len || arm_len > sizeof(ss) || !rt.mem().isMapped(arm_addr, arm_len)) return 0;
        std::memset(&ss, 0, sizeof(ss));
        rt.mem().readBlock(arm_addr, &ss, arm_len);
        return (socklen_t)arm_len;
    }

    static void copySockaddrToArm(Runtime &rt, uint32_t arm_addr, uint32_t arm_lenp, const sockaddr_storage &ss, socklen_t slen) {
        uint32_t maxlen = arm_lenp && rt.mem().isMapped(arm_lenp,4) ? rt.mem().read32(arm_lenp) : slen;
        uint32_t n = std::min<uint32_t>(maxlen, slen);
        if (arm_addr && n && rt.mem().isMapped(arm_addr,n)) rt.mem().writeBlock(arm_addr, &ss, n);
        if (arm_lenp && rt.mem().isMapped(arm_lenp,4)) rt.mem().write32(arm_lenp, slen);
    }

    static std::string describeSockaddr(const sockaddr_storage &ss, socklen_t slen) {
        (void)slen;
        char host[NI_MAXHOST] = {0}, serv[NI_MAXSERV] = {0};
        if (getnameinfo(reinterpret_cast<const sockaddr*>(&ss), slen, host, sizeof(host), serv, sizeof(serv), NI_NUMERICHOST|NI_NUMERICSERV) == 0)
            return std::string(host) + ":" + serv;
        return std::string("family=") + std::to_string(reinterpret_cast<const sockaddr*>(&ss)->sa_family);
    }

    static bool parseHostPort(const std::string &s, std::string &host, int &port, bool require_port) {
        auto pos = s.rfind(':');
        if (pos == std::string::npos) { host = s; port = -1; return !require_port; }
        host = s.substr(0, pos);
        try { port = std::stoi(s.substr(pos+1)); } catch (...) { return false; }
        return !host.empty() && port >= 0 && port <= 65535;
    }

    static void applyRedirect(Runtime &rt, sockaddr_storage &ss, socklen_t &slen) {
        if (ss.ss_family != AF_INET || rt.options().network_redirects.empty()) return;
        auto *sin = reinterpret_cast<sockaddr_in*>(&ss);
        char ipbuf[INET_ADDRSTRLEN] = {0};
        inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof(ipbuf));
        int src_port = ntohs(sin->sin_port);
        for (const auto &rule : rt.options().network_redirects) {
            auto eq = rule.find('=');
            if (eq == std::string::npos) continue;
            std::string from = rule.substr(0, eq), to = rule.substr(eq+1);
            std::string from_host, to_host; int from_port=-1, to_port=-1;
            if (!parseHostPort(from, from_host, from_port, false) || !parseHostPort(to, to_host, to_port, false)) continue;
            if (from_host != ipbuf) continue;
            if (from_port >= 0 && from_port != src_port) continue;
            if (to_port < 0) to_port = src_port;
            addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
            addrinfo *res = nullptr;
            std::string svc = std::to_string(to_port);
            if (getaddrinfo(to_host.c_str(), svc.c_str(), &hints, &res) == 0 && res) {
                std::memcpy(&ss, res->ai_addr, std::min<size_t>(sizeof(ss), res->ai_addrlen));
                slen = (socklen_t)res->ai_addrlen;
                if (rt.options().network_trace) std::cerr << "net: redirect " << ipbuf << ":" << src_port << " -> " << to_host << ":" << to_port << "\n";
                freeaddrinfo(res);
                return;
            }
        }
    }
};

static NetworkBridge &networkBridge() { static NetworkBridge nb; return nb; }

struct CaanooStubDevice {
    std::string name;
};

struct EmuFdEntry {
    enum class Kind { HostFile, CaanooDevice } kind = Kind::HostFile;
    int host_fd = -1;
    std::string name;
};

class EmuFdBridge {
public:
    int allocHost(int host_fd, const std::string &name) {
        if (host_fd < 0) return -1;
        int efd = allocSlot();
        entries_[efd] = EmuFdEntry{EmuFdEntry::Kind::HostFile, host_fd, name};
        return efd;
    }

    int allocDevice(const std::string &name) {
        int efd = allocSlot();
        entries_[efd] = EmuFdEntry{EmuFdEntry::Kind::CaanooDevice, -1, name};
        return efd;
    }

    EmuFdEntry *get(int efd) {
        auto it = entries_.find(efd);
        return it == entries_.end() ? nullptr : &it->second;
    }

    bool exists(int efd) const { return entries_.count(efd) != 0; }
    bool isDevice(int efd) const {
        auto it = entries_.find(efd);
        return it != entries_.end() && it->second.kind == EmuFdEntry::Kind::CaanooDevice;
    }

    int hostFd(int efd) const {
        auto it = entries_.find(efd);
        return (it != entries_.end() && it->second.kind == EmuFdEntry::Kind::HostFile) ? it->second.host_fd : -1;
    }

    int close(int efd) {
        auto it = entries_.find(efd);
        if (it == entries_.end()) { errno = EBADF; return -1; }
        int rc = 0;
        if (it->second.kind == EmuFdEntry::Kind::HostFile && it->second.host_fd >= 0) rc = ::close(it->second.host_fd);
        entries_.erase(it);
        return rc;
    }

private:
    int allocSlot() {
        // Keep POSIX open() return values small and positive.  Earlier builds
        // returned high Runtime handles (0xf1000000...), which are negative
        // when game code treats them as signed int file descriptors.  The
        // MoviePlayer /dev/mem path checks fd < 0 and aborted despite our
        // device stub.  Reserve 32..1023 for the socket bridge/select path.
        for (int i = 0; i < 4096; ++i) {
            int fd = next_fd_ + i;
            if (fd >= 8192) fd = 1024 + (fd - 8192);
            if (fd < 1024) fd = 1024;
            if (!entries_.count(fd)) { next_fd_ = fd + 1; return fd; }
        }
        errno = EMFILE;
        return -1;
    }

    int next_fd_ = 1024;
    std::unordered_map<int, EmuFdEntry> entries_;
};

static EmuFdBridge &emuFdBridge() { static EmuFdBridge b; return b; }

struct SdlCompatMutex {
    uint32_t owner = 0;
    uint32_t depth = 0;
};

struct SdlCompatCond {
    uint32_t dummy = 0;
};

struct SdlCompatThread {
    uint32_t id = 0;
    uint32_t fn = 0;
    uint32_t data = 0;
    uint32_t name = 0;
};

static uint32_t sdlThreadIdMain() { return 1u; }
static uint32_t g_next_sdl_thread_id = 2u;


static bool shouldHidePathForOfflineNetwork(const Runtime &r, const std::string &p) {
    if (r.options().network_mode != "offline") return false;
    std::error_code ec;
    std::filesystem::path fp(p);
    std::string base = fp.filename().string();
    std::transform(base.begin(), base.end(), base.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    // Rhythmos Play enters an online/package-refresh popup path purely because
    // server.prf exists, even when all socket calls are disabled. In offline
    // compatibility mode, hide the server config so the game behaves like the
    // older no-network builds instead of forcing users to dismiss stale online
    // notices at title/menu. Host networking mode still exposes it normally.
    return base == "server.prf";
}

static bool isCaanooDevicePath(const std::string &p) {
    return p == "/dev/mem" || p == "/dev/dsp" || p == "/dev/mixer" ||
           p == "/dev/sequencer" || p == "/dev/fb0" || p == "/dev/uinput" ||
           p.rfind("/dev/snd/", 0) == 0;
}

static uint32_t openHostOrCaanooDevice(Runtime &r, const std::string &p, int flags, mode_t mode) {
    if (shouldHidePathForOfflineNetwork(r, p)) return fail_errno(r, ENOENT);
    r.noteHostPathAccessed(p);
    if (isCaanooDevicePath(p)) {
        int efd = emuFdBridge().allocDevice(p);
        if (efd < 0) return fail_errno(r, errno);
        if (r.options().trace_hostcalls) std::cerr << "device: stub open " << p << " -> fd " << efd << "\n";
        errno = 0;
        r.mem().write32(arm_errno_addr(r), 0);
        return (uint32_t)efd;
    }
    int fd = ::open(p.c_str(), flags, mode);
    if (fd < 0) return set_errno_ret(r, -1);
    int efd = emuFdBridge().allocHost(fd, p);
    if (efd < 0) { int saved = errno; ::close(fd); errno = saved; return fail_errno(r, saved); }
    return (uint32_t)efd;
}

static uint32_t makeHostent(Runtime &rt, const std::string &name, const in_addr &addr) {
    uint32_t h_name = rt.mem().allocString(name);
    uint32_t aliases = rt.mem().alloc(4,4,"hostent aliases"); rt.mem().write32(aliases, 0);
    uint32_t addr_bytes = rt.mem().alloc(4,4,"hostent addr"); rt.mem().writeBlock(addr_bytes, &addr, 4);
    uint32_t addr_list = rt.mem().alloc(8,4,"hostent addr_list"); rt.mem().write32(addr_list, addr_bytes); rt.mem().write32(addr_list+4, 0);
    uint32_t h = rt.mem().alloc(20,4,"hostent");
    rt.mem().write32(h+0, h_name);
    rt.mem().write32(h+4, aliases);
    rt.mem().write32(h+8, AF_INET);
    rt.mem().write32(h+12, 4);
    rt.mem().write32(h+16, addr_list);
    return h;
}

void registerLibcHostcalls(Runtime &rt) {
    rt.registerHostcall("__errno_location", [](Runtime&r){ return arm_errno_addr(r); });
    rt.registerHostcall("malloc", [](Runtime&r){
        uint32_t sz=r.r(0);
        if(sz > 128u*1024u*1024u) { errno=ENOMEM; return 0u; }
        try { return r.mem().alloc(sz ? sz : 1, 8, "malloc"); }
        catch (const std::exception&) { errno=ENOMEM; return 0u; }
    });
    rt.registerHostcall("calloc", [](Runtime&r){
        uint64_t n64=(uint64_t)r.r(0)*r.r(1);
        if(n64 > 128u*1024u*1024u) { errno=ENOMEM; return 0u; }
        uint32_t n=(uint32_t)n64;
        try { uint32_t p=r.mem().alloc(n?n:1,8,"calloc"); std::memset(r.mem().ptr(p,n?n:1),0,n?n:1); return p; }
        catch (const std::exception&) { errno=ENOMEM; return 0u; }
    });
    rt.registerHostcall("realloc", [](Runtime&r){
        uint32_t old=r.r(0), sz=r.r(1);
        if(sz > 128u*1024u*1024u) { errno=ENOMEM; return 0u; }
        try { return r.mem().reallocBlock(old, sz?sz:1, 8, "realloc"); }
        catch (const std::exception&) { errno=ENOMEM; return 0u; }
    });
    rt.registerHostcall("free", [](Runtime&r){ r.mem().freeBlock(r.r(0)); return 0u; });
    rt.registerHostcall("memcpy", [](Runtime&r){ if(!r.r(0)||!r.r(1)||!r.r(2)) return r.r(0); std::memcpy(r.mem().ptr(r.r(0), r.r(2)), r.mem().ptr(r.r(1), r.r(2)), r.r(2)); return r.r(0); });
    rt.registerHostcall("memmove", [](Runtime&r){ if(!r.r(0)||!r.r(1)||!r.r(2)) return r.r(0); std::memmove(r.mem().ptr(r.r(0), r.r(2)), r.mem().ptr(r.r(1), r.r(2)), r.r(2)); return r.r(0); });
    rt.registerHostcall("memset", [](Runtime&r){ if(!r.r(0)||!r.r(2)) return r.r(0); std::memset(r.mem().ptr(r.r(0), r.r(2)), (int)r.r(1), r.r(2)); return r.r(0); });
    rt.registerHostcall("memcmp", [](Runtime&r){ return (uint32_t)std::memcmp(r.mem().ptr(r.r(0),r.r(2)), r.mem().ptr(r.r(1),r.r(2)), r.r(2)); });
    rt.registerHostcall("memchr", [](Runtime&r){ const void *p=std::memchr(r.mem().ptr(r.r(0),r.r(2)),(int)r.r(1),r.r(2)); return p? r.r(0)+(uint32_t)((const uint8_t*)p-r.mem().ptr(r.r(0),r.r(2))):0; });
    rt.registerHostcall("strlen", [](Runtime&r){ return (uint32_t)r.mem().readCString(r.r(0)).size(); });
    rt.registerHostcall("strcmp", [](Runtime&r){ return (uint32_t)std::strcmp(r.mem().readCString(r.r(0)).c_str(), r.mem().readCString(r.r(1)).c_str()); });
    rt.registerHostcall("strncmp", [](Runtime&r){ auto a=r.mem().readCString(r.r(0)); auto b=r.mem().readCString(r.r(1)); return (uint32_t)std::strncmp(a.c_str(),b.c_str(),r.r(2)); });
    rt.registerHostcall("strcasecmp", [](Runtime&r){ auto a=r.mem().readCString(r.r(0)); auto b=r.mem().readCString(r.r(1)); return (uint32_t)strcasecmp(a.c_str(),b.c_str()); });
    rt.registerHostcall("strncasecmp", [](Runtime&r){ auto a=r.mem().readCString(r.r(0)); auto b=r.mem().readCString(r.r(1)); return (uint32_t)strncasecmp(a.c_str(),b.c_str(),r.r(2)); });
    rt.registerHostcall("strcpy", [](Runtime&r){ auto s=r.mem().readCString(r.r(1)); r.mem().writeBlock(r.r(0),s.c_str(),s.size()+1); return r.r(0); });
    rt.registerHostcall("strncpy", [](Runtime&r){ auto s=r.mem().readCString(r.r(1)); size_t n=r.r(2); auto *d=r.mem().ptr(r.r(0),n); std::memset(d,0,n); std::memcpy(d,s.data(),std::min(n,s.size())); return r.r(0); });
    rt.registerHostcall("strcat", [](Runtime&r){ auto a=r.mem().readCString(r.r(0)); auto b=r.mem().readCString(r.r(1)); a+=b; r.mem().writeBlock(r.r(0),a.c_str(),a.size()+1); return r.r(0); });
    rt.registerHostcall("strchr", [](Runtime&r){ auto s=r.mem().readCString(r.r(0)); auto pos=s.find((char)r.r(1)); return pos==std::string::npos?0:r.r(0)+(uint32_t)pos; });
    rt.registerHostcall("strrchr", [](Runtime&r){ auto s=r.mem().readCString(r.r(0)); auto pos=s.rfind((char)r.r(1)); return pos==std::string::npos?0:r.r(0)+(uint32_t)pos; });
    rt.registerHostcall("strstr", [](Runtime&r){ auto s=r.mem().readCString(r.r(0)); auto n=r.mem().readCString(r.r(1)); auto pos=s.find(n); return pos==std::string::npos?0:r.r(0)+(uint32_t)pos; });
    rt.registerHostcall("strpbrk", [](Runtime&r){ auto s=r.mem().readCString(r.r(0)); auto a=r.mem().readCString(r.r(1)); auto pos=s.find_first_of(a); return pos==std::string::npos?0:r.r(0)+(uint32_t)pos; });
    rt.registerHostcall("tolower", [](Runtime&r){ return (uint32_t)std::tolower((int)r.r(0)); });
    rt.registerHostcall("atoi", [](Runtime&r){ return (uint32_t)std::atoi(r.mem().readCString(r.r(0)).c_str()); });
    rt.registerHostcall("atol", [](Runtime&r){ return (uint32_t)std::atol(r.mem().readCString(r.r(0)).c_str()); });
    rt.registerHostcall("atof", [](Runtime&r){
        // atof() returns double.  Returning only a float in r0 corrupts BMS
        // timing/BPM parsing and can leave gameplay with no active notes.
        double v = std::atof(r.mem().readCString(r.r(0)).c_str());
        return wd(r, v);
    });
    rt.registerHostcall("strtod", [](Runtime&r){
        auto s=r.mem().readCString(r.r(0));
        char *end=nullptr;
        double v=std::strtod(s.c_str(), &end);
        if(r.r(1)) r.mem().write32(r.r(1), r.r(0)+(uint32_t)(end-s.c_str()));
        return wd(r, v);
    });
    rt.registerHostcall("strtol", [](Runtime&r){ char *end=nullptr; auto s=r.mem().readCString(r.r(0)); long v=std::strtol(s.c_str(),&end,(int)r.r(2)); if(r.r(1)) r.mem().write32(r.r(1), r.r(0)+(uint32_t)(end-s.c_str())); return (uint32_t)v; });
    rt.registerHostcall("rand", [](Runtime&){ return (uint32_t)std::rand(); });
    rt.registerHostcall("srand", [](Runtime&r){ std::srand(r.r(0)); return 0u; });
    rt.registerHostcall("printf", [](Runtime&r){ std::string s=simpleFormat(r,r.r(0),r.sp(),true); guestLogString(r, s, false); return (uint32_t)s.size(); });
    rt.registerHostcall("fprintf", [](Runtime&r){
        std::string s=simpleFormatFrom(r,r.r(1),2,r.sp());
        if (FILE *f=(FILE*)r.handle(r.r(0),"FILE")) {
            return (uint32_t)std::fwrite(s.data(),1,s.size(),f);
        }
        guestLogString(r, s, true);
        return (uint32_t)s.size();
    });
    rt.registerHostcall("vfprintf", [](Runtime&r){
        std::string s = simpleFormatVa(r, r.r(1), r.r(2));
        if (FILE *f=(FILE*)r.handle(r.r(0),"FILE")) {
            return (uint32_t)std::fwrite(s.data(),1,s.size(),f);
        }
        guestLogString(r, s, true);
        return (uint32_t)s.size();
    });
    rt.registerHostcall("fflush", [](Runtime&r){
        if (FILE *f=(FILE*)r.handle(r.r(0),"FILE")) return (uint32_t)std::fflush(f);
        return 0u;
    });
    rt.registerHostcall("sprintf", [](Runtime&r){ std::string s=simpleFormatFrom(r,r.r(1),2,r.sp()); r.mem().writeBlock(r.r(0),s.c_str(),s.size()+1); return (uint32_t)s.size(); });
    rt.registerHostcall("vsprintf", [](Runtime&r){ std::string s=simpleFormatVa(r,r.r(1),r.r(2)); r.mem().writeBlock(r.r(0),s.c_str(),s.size()+1); return (uint32_t)s.size(); });
    rt.registerHostcall("sscanf", [](Runtime&r){ return host_sscanf(r); });
    rt.registerHostcall("puts", [](Runtime&r){ auto s=r.mem().readCString(r.r(0)); s.push_back('\n'); guestLogString(r, s, false); return (uint32_t)s.size(); });
    rt.registerHostcall("perror", [](Runtime&r){ auto s=r.r(0)?r.mem().readCString(r.r(0)):std::string(); std::perror(s.c_str()); return 0u; });
    rt.registerHostcall("abort", [](Runtime&r){ r.stop(134); return 0u; });
    rt.registerHostcall("exit", [](Runtime&r){ r.stop((int)r.r(0)); return r.r(0); });
    rt.registerHostcall("__assert_fail", [](Runtime&r){ std::cerr << "assertion failed: " << r.mem().readCString(r.r(0)) << "\n"; r.stop(134); return 0u; });

    rt.registerHostcall("fopen", [](Runtime&r){ std::string p=r.hostPathFromArm(r.r(0)), m=r.mem().readCString(r.r(1)); if (shouldHidePathForOfflineNetwork(r,p)) { errno=ENOENT; if (r.options().trace_hostcalls) std::cerr << "fopen offline-hidden: " << p << " mode=" << m << "\n"; return 0u; } r.noteHostPathAccessed(p); FILE*f=std::fopen(p.c_str(),m.c_str()); if (r.options().trace_hostcalls) std::cerr << "fopen path=" << p << " mode=" << m << " -> " << (f ? "ok" : "null") << " errno=" << (f ? 0 : errno) << "\n"; return f? r.allocHandle(f,"FILE"):0; });
    rt.registerHostcall("fclose", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); int rc=f?std::fclose(f):-1; r.releaseHandle(r.r(0)); return set_errno_ret(r,rc); });
    rt.registerHostcall("fputc", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(1),"FILE"); return f ? (uint32_t)std::fputc((int)r.r(0), f) : (uint32_t)EOF; });
    rt.registerHostcall("fputs", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(1),"FILE"); if(!f || !r.r(0)) return (uint32_t)EOF; std::string s=r.mem().readCString(r.r(0)); return (uint32_t)std::fputs(s.c_str(), f); });
    rt.registerHostcall("sync", [](Runtime&){ ::sync(); return 0u; });
    rt.registerHostcall("fread", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(3),"FILE"); size_t n=(size_t)r.r(1)*r.r(2); if(!f)return 0u; std::vector<uint8_t>b(n); size_t got=std::fread(b.data(),r.r(1),r.r(2),f); r.mem().writeBlock(r.r(0),b.data(),got*r.r(1)); return (uint32_t)got; });
    rt.registerHostcall("fwrite", [](Runtime&r){
        FILE*f=(FILE*)r.handle(r.r(3),"FILE");
        size_t n=(size_t)r.r(1)*r.r(2);
        if(!f)return 0u;
        if(!n) return 0u;
        if(!r.mem().isMapped(r.r(0), n)) return 0u;
        return (uint32_t)std::fwrite(r.mem().ptr(r.r(0),n),r.r(1),r.r(2),f);
    });
    rt.registerHostcall("fseek", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); return f? set_errno_ret(r,std::fseek(f,(long)(int32_t)r.r(1),(int)r.r(2))) : (uint32_t)-1; });
    rt.registerHostcall("ftell", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); return f? (uint32_t)std::ftell(f):(uint32_t)-1; });
    rt.registerHostcall("feof", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); return f? std::feof(f):1; });
    rt.registerHostcall("fgetc", [](Runtime&r){ return host_fgetc(r); });
    rt.registerHostcall("fgets", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(2),"FILE"); if(!f)return 0u; std::vector<char>b(r.r(1)); char*res=std::fgets(b.data(),(int)r.r(1),f); if(!res)return 0u; r.mem().writeBlock(r.r(0),b.data(),std::strlen(b.data())+1); return r.r(0); });
    rt.registerHostcall("fileno", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); return f? (uint32_t)::fileno(f):(uint32_t)-1; });
    rt.registerHostcall("open", [](Runtime&r){ std::string p=r.hostPathFromArm(r.r(0)); return openHostOrCaanooDevice(r, p, (int)r.r(1), (mode_t)r.r(2)); });
    rt.registerHostcall("close", [](Runtime&r){
        uint32_t hnd = r.r(0);
        if (networkBridge().exists((int)hnd)) return networkBridge().close(r, (int)hnd);
        if (emuFdBridge().exists((int)hnd)) return set_errno_ret(r, emuFdBridge().close((int)hnd));
        void*h=r.handle(hnd,"FD"); if(!h)return fail_errno(r, EBADF); int fd=(int)(intptr_t)h-1; int rc=::close(fd); r.releaseHandle(hnd); return set_errno_ret(r,rc);
    });
    rt.registerHostcall("mmap", [](Runtime&r){
        uint32_t len = r.r(1) ? r.r(1) : 4096;
        uint32_t addr = r.mem().alloc(len, 4096, "mmap");
        if (addr && len) std::memset(r.mem().ptr(addr, len), 0, len);
        return addr;
    });
    rt.registerHostcall("munmap", [](Runtime&){ return 0u; });
    rt.registerHostcall("opendir", [](Runtime&r){ std::string p=r.hostPathFromArm(r.r(0)); DIR*d=::opendir(p.c_str()); return d?r.allocHandle(d,"DIR"):0; });
    rt.registerHostcall("closedir", [](Runtime&r){ DIR*d=(DIR*)r.handle(r.r(0),"DIR"); int rc=d?::closedir(d):-1; r.releaseHandle(r.r(0)); return set_errno_ret(r,rc); });
    rt.registerHostcall("readdir", [](Runtime&r){
        DIR*d=(DIR*)r.handle(r.r(0),"DIR");
        if(!d)return 0u;
        struct dirent*de=nullptr;
        // Caanoo games usually scanned FAT/SD directories.  Exposing Linux's
        // synthetic "."/".." entries breaks Rhythmos Play because it treats
        // every returned package entry as a song directory and constructs
        // package/<entry>/<entry>.index.  Hide dot entries at the host boundary.
        do {
            de=::readdir(d);
            if(!de)return 0u;
        } while (std::strcmp(de->d_name, ".") == 0 || std::strcmp(de->d_name, "..") == 0);
        static uint32_t arm_de=0;
        if(!arm_de) arm_de=r.mem().alloc(280,4,"dirent");
        std::memset(r.mem().ptr(arm_de,280),0,280);
        r.mem().writeBlock(arm_de+11,de->d_name,std::min<size_t>(std::strlen(de->d_name)+1,256));
        return arm_de;
    });
    rt.registerHostcall("chdir", [](Runtime&r){ std::string p=r.hostPathFromArm(r.r(0)); return set_errno_ret(r,::chdir(p.c_str())); });
    rt.registerHostcall("gettimeofday", [](Runtime&r){ timeval tv{}; int rc=::gettimeofday(&tv,nullptr); if(r.r(0)){ r.mem().write32(r.r(0),(uint32_t)tv.tv_sec); r.mem().write32(r.r(0)+4,(uint32_t)tv.tv_usec);} return (uint32_t)rc; });
    rt.registerHostcall("usleep", [](Runtime&r){ ::usleep(r.r(0)); return 0u; });
    rt.registerHostcall("system", [](Runtime&r){ std::string cmd = r.r(0)?r.mem().readCString(r.r(0)):std::string(); guestLogString(r, std::string("system() suppressed: ")+cmd+"\n", true); return 0u; });
    rt.registerHostcall("ioctl", [](Runtime&r){
        int efd = (int)r.r(0);
        if (networkBridge().exists(efd)) { errno = ENOTTY; return fail_errno(r, ENOTTY); }
        if (emuFdBridge().isDevice(efd)) { errno = 0; r.mem().write32(arm_errno_addr(r), 0); return 0u; }
        int fd = emuFdBridge().hostFd(efd);
        if (fd >= 0) { int rc = ::ioctl(fd, (unsigned long)r.r(1), (void*)(uintptr_t)r.r(2)); return set_errno_ret(r, rc); }
        errno = 0; r.mem().write32(arm_errno_addr(r), 0); return 0u;
    });
    rt.registerHostcall("pthread_cancel", [](Runtime&){ return 0u; });
    rt.registerHostcall("fcntl", [](Runtime&r){
        int efd = (int)r.r(0);
        if (networkBridge().exists(efd)) return networkBridge().fcntl(r, efd, (int)r.r(1), r.r(2));
        if (emuFdBridge().isDevice(efd)) { errno = 0; r.mem().write32(arm_errno_addr(r), 0); return 0u; }
        int fd = emuFdBridge().hostFd(efd);
        if (fd >= 0) { int rc=::fcntl(fd, (int)r.r(1), (long)r.r(2)); return set_errno_ret(r, rc); }
        void*h=r.handle(r.r(0));
        if(!h) { errno = EBADF; return 0xffffffffu; }
        fd=(int)(intptr_t)h-1; int rc=::fcntl(fd, (int)r.r(1), (long)r.r(2)); return set_errno_ret(r, rc);
    });
    rt.registerHostcall("tcgetattr", [](Runtime&){ return 0u; });
    rt.registerHostcall("tcsetattr", [](Runtime&){ return 0u; });
    rt.registerHostcall("__lxstat", [](Runtime&){ return (uint32_t)-1; });
    rt.registerHostcall("execlp", [](Runtime&r){ std::string path = r.r(0)?r.mem().readCString(r.r(0),512):std::string(); std::cerr << "exec: execlp suppressed path=" << path << "\n"; return (uint32_t)-1; });

    rt.registerHostcall("socket", [](Runtime&r){ return networkBridge().create(r, (int)r.r(0), (int)r.r(1), (int)r.r(2)); });
    rt.registerHostcall("connect", [](Runtime&r){ return networkBridge().connect(r, (int)r.r(0), r.r(1), r.r(2)); });
    rt.registerHostcall("bind", [](Runtime&r){ return networkBridge().bind(r, (int)r.r(0), r.r(1), r.r(2)); });
    rt.registerHostcall("listen", [](Runtime&r){ return networkBridge().listen(r, (int)r.r(0), (int)r.r(1)); });
    rt.registerHostcall("accept", [](Runtime&r){ return networkBridge().accept(r, (int)r.r(0), r.r(1), r.r(2)); });
    rt.registerHostcall("send", [](Runtime&r){ return networkBridge().send(r, (int)r.r(0), r.r(1), r.r(2), (int)r.r(3)); });
    rt.registerHostcall("sendto", [](Runtime&r){ return networkBridge().sendto(r, (int)r.r(0), r.r(1), r.r(2), (int)r.r(3), r.stackArg(0), r.stackArg(1)); });
    rt.registerHostcall("recv", [](Runtime&r){ return networkBridge().recv(r, (int)r.r(0), r.r(1), r.r(2), (int)r.r(3)); });
    rt.registerHostcall("recvfrom", [](Runtime&r){ return networkBridge().recvfrom(r, (int)r.r(0), r.r(1), r.r(2), (int)r.r(3), r.stackArg(0), r.stackArg(1)); });
    rt.registerHostcall("setsockopt", [](Runtime&r){ return networkBridge().setsockopt(r, (int)r.r(0), (int)r.r(1), (int)r.r(2), r.r(3), r.stackArg(0)); });
    rt.registerHostcall("getsockopt", [](Runtime&r){ return networkBridge().getsockopt(r, (int)r.r(0), (int)r.r(1), (int)r.r(2), r.r(3), r.stackArg(0)); });
    rt.registerHostcall("getsockname", [](Runtime&r){ return networkBridge().getSockName(r, (int)r.r(0), r.r(1), r.r(2), false); });
    rt.registerHostcall("getpeername", [](Runtime&r){ return networkBridge().getSockName(r, (int)r.r(0), r.r(1), r.r(2), true); });
    rt.registerHostcall("select", [](Runtime&r){ return networkBridge().select(r, (int)r.r(0), r.r(1), r.r(2), r.r(3), r.stackArg(0)); });
    rt.registerHostcall("read", [](Runtime&r){
        uint32_t hnd = r.r(0);
        if (networkBridge().exists((int)hnd)) return networkBridge().recv(r, (int)hnd, r.r(1), r.r(2), 0);
        if (emuFdBridge().isDevice((int)hnd)) { errno = EAGAIN; r.mem().write32(arm_errno_addr(r), EAGAIN); return 0u; }
        int efd = emuFdBridge().hostFd((int)hnd);
        if (efd >= 0) { ssize_t rc=::read(efd, r.mem().ptr(r.r(1), r.r(2)), r.r(2)); return set_errno_ret(r, rc<0?-1:(int)rc); }
        void*h=r.handle(hnd,"FD"); if(!h) return fail_errno(r, EBADF); int fd=(int)(intptr_t)h-1; ssize_t rc=::read(fd, r.mem().ptr(r.r(1), r.r(2)), r.r(2)); return set_errno_ret(r, rc<0?-1:(int)rc);
    });
    rt.registerHostcall("write", [](Runtime&r){
        uint32_t hnd = r.r(0);
        if ((hnd == 1 || hnd == 2) && r.r(2) > 0) {
            guestLogWrite(r, (const char*)r.mem().ptr(r.r(1), r.r(2)), r.r(2), hnd == 2);
            return r.r(2);
        }
        if (networkBridge().exists((int)hnd)) return networkBridge().send(r, (int)hnd, r.r(1), r.r(2), 0);
        if (emuFdBridge().isDevice((int)hnd)) { errno = 0; r.mem().write32(arm_errno_addr(r), 0); return r.r(2); }
        int efd = emuFdBridge().hostFd((int)hnd);
        if (efd >= 0) { ssize_t rc=::write(efd, r.mem().ptr(r.r(1), r.r(2)), r.r(2)); return set_errno_ret(r, rc<0?-1:(int)rc); }
        void*h=r.handle(hnd,"FD"); if(!h) return fail_errno(r, EBADF); int fd=(int)(intptr_t)h-1; ssize_t rc=::write(fd, r.mem().ptr(r.r(1), r.r(2)), r.r(2)); return set_errno_ret(r, rc<0?-1:(int)rc);
    });
    rt.registerHostcall("shutdown", [](Runtime&r){ int fd=networkBridge().hostFd((int)r.r(0)); if(fd<0) return fail_errno(r, EBADF); int rc=::shutdown(fd, (int)r.r(1)); return set_errno_ret(r, rc); });
    rt.registerHostcall("inet_addr", [](Runtime&r){ auto s=r.mem().readCString(r.r(0)); return ::inet_addr(s.c_str()); });
    rt.registerHostcall("inet_ntoa", [](Runtime&r){ in_addr a{r.r(0)}; return r.mem().allocString(::inet_ntoa(a)); });
    rt.registerHostcall("htons", [](Runtime&r){ return (uint32_t)::htons((uint16_t)r.r(0)); });
    rt.registerHostcall("ntohs", [](Runtime&r){ return (uint32_t)::ntohs((uint16_t)r.r(0)); });
    rt.registerHostcall("htonl", [](Runtime&r){ return (uint32_t)::htonl(r.r(0)); });
    rt.registerHostcall("ntohl", [](Runtime&r){ return (uint32_t)::ntohl(r.r(0)); });
    rt.registerHostcall("gethostbyname", [](Runtime&r){
        if (r.options().network_mode == "offline") { errno = HOST_NOT_FOUND; return 0u; }
        std::string name = r.r(0) ? r.mem().readCString(r.r(0)) : std::string();
        addrinfo hints{}; hints.ai_family=AF_INET; hints.ai_socktype=SOCK_STREAM; addrinfo *res=nullptr;
        int rc=getaddrinfo(name.c_str(), nullptr, &hints, &res);
        if(rc!=0 || !res) { errno=HOST_NOT_FOUND; return 0u; }
        in_addr addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
        uint32_t h = makeHostent(r, name, addr); freeaddrinfo(res); return h;
    });
    rt.registerHostcall("sinf", [](Runtime&r){ return wf(std::sinf(rf(r.r(0)))); });
    rt.registerHostcall("cosf", [](Runtime&r){ return wf(std::cosf(rf(r.r(0)))); });
    rt.registerHostcall("tanf", [](Runtime&r){ return wf(std::tanf(rf(r.r(0)))); });
    rt.registerHostcall("sqrtf", [](Runtime&r){ return wf(std::sqrtf(rf(r.r(0)))); });
    rt.registerHostcall("log10f", [](Runtime&r){ return wf(std::log10f(rf(r.r(0)))); });
    rt.registerHostcall("atan2", [](Runtime&r){ return wd(r, std::atan2(rd(r,0), rd(r,2))); });
    rt.registerHostcall("tan", [](Runtime&r){ return wd(r, std::tan(rd(r,0))); });
    rt.registerHostcall("iconv_open", [](Runtime&r){
        std::string tocode = r.r(0) ? r.mem().readCString(r.r(0), 256) : std::string();
        std::string fromcode = r.r(1) ? r.mem().readCString(r.r(1), 256) : std::string();
        iconv_t cd = ::iconv_open(tocode.c_str(), fromcode.c_str());
        if (cd == (iconv_t)-1) {
            if (r.options().trace_hostcalls) {
                std::cerr << "iconv_open failed: " << fromcode << " -> " << tocode << " errno=" << errno << "\n";
            }
            return set_errno_ret(r, -1);
        }
        if (r.options().trace_hostcalls) std::cerr << "iconv_open: " << fromcode << " -> " << tocode << "\n";
        return r.allocHandle(reinterpret_cast<void*>(cd), "iconv");
    });
    rt.registerHostcall("iconv", [](Runtime&r){
        iconv_t cd = reinterpret_cast<iconv_t>(r.handle(r.r(0), "iconv"));
        if (!cd) return fail_errno(r, EBADF);
        uint32_t inbufp = r.r(1);
        uint32_t inleftp = r.r(2);
        uint32_t outbufp = r.r(3);
        uint32_t outleftp = r.stackArg(0);
        if (!inbufp || !r.mem().isMapped(inbufp, 4) || r.mem().read32(inbufp) == 0) {
            size_t rc = ::iconv(cd, nullptr, nullptr, nullptr, nullptr);
            return rc == (size_t)-1 ? set_errno_ret(r, -1) : (uint32_t)rc;
        }
        if (!inleftp || !outbufp || !outleftp ||
            !r.mem().isMapped(inleftp, 4) || !r.mem().isMapped(outbufp, 4) || !r.mem().isMapped(outleftp, 4)) {
            return fail_errno(r, EFAULT);
        }
        uint32_t in_guest = r.mem().read32(inbufp);
        uint32_t out_guest = r.mem().read32(outbufp);
        uint32_t in_left_guest = r.mem().read32(inleftp);
        uint32_t out_left_guest = r.mem().read32(outleftp);
        if ((!in_guest && in_left_guest) || (!out_guest && out_left_guest) ||
            (in_left_guest && !r.mem().isMapped(in_guest, in_left_guest)) ||
            (out_left_guest && !r.mem().isMapped(out_guest, out_left_guest))) {
            return fail_errno(r, EFAULT);
        }

        std::vector<char> inbuf(in_left_guest ? in_left_guest : 1u);
        std::vector<char> outbuf(out_left_guest ? out_left_guest : 1u);
        if (in_left_guest) std::memcpy(inbuf.data(), r.mem().ptr(in_guest, in_left_guest), in_left_guest);
        char *pin = in_left_guest ? inbuf.data() : nullptr;
        char *pout = out_left_guest ? outbuf.data() : nullptr;
        size_t in_left = in_left_guest;
        size_t out_left = out_left_guest;
        size_t rc = ::iconv(cd, pin ? &pin : nullptr, &in_left, pout ? &pout : nullptr, &out_left);
        size_t consumed = (size_t)in_left_guest - in_left;
        size_t produced = (size_t)out_left_guest - out_left;
        if (produced) r.mem().writeBlock(out_guest, outbuf.data(), produced);
        r.mem().write32(inbufp, in_guest + (uint32_t)consumed);
        r.mem().write32(inleftp, (uint32_t)in_left);
        r.mem().write32(outbufp, out_guest + (uint32_t)produced);
        r.mem().write32(outleftp, (uint32_t)out_left);
        if (rc == (size_t)-1) return set_errno_ret(r, -1);
        r.mem().write32(arm_errno_addr(r), 0);
        return (uint32_t)rc;
    });
    rt.registerHostcall("iconv_close", [](Runtime&r){
        iconv_t cd = reinterpret_cast<iconv_t>(r.handle(r.r(0), "iconv"));
        if (!cd) return fail_errno(r, EBADF);
        int rc = ::iconv_close(cd);
        r.releaseHandle(r.r(0));
        return set_errno_ret(r, rc);
    });
    rt.registerHostcall("inflateInit2_", [](Runtime&){ return 0u; });
    rt.registerHostcall("inflate", [](Runtime&){ return 1u; });
    rt.registerHostcall("inflateEnd", [](Runtime&){ return 0u; });
    rt.registerHostcall("uncompress", [](Runtime&){ return (uint32_t)-1; });
    rt.registerHostcall("__ctype_toupper_loc", [](Runtime&r){ static uint32_t pp=0,tp=0; if(!pp){ tp=r.mem().alloc(384*4,4,"ctype_toupper"); for(int i=0;i<384;i++) r.mem().write32(tp+i*4,(uint32_t)std::toupper(i-128)); pp=r.mem().alloc(4,4,"ctype_toupper_ptr"); r.mem().write32(pp,tp+128*4);} return pp; });
}

void registerAbiHostcalls(Runtime &rt) {
    rt.registerHostcall("__gmon_start__", [](Runtime&){ return 0u; });
    rt.registerHostcall("__libc_start_main", [](Runtime&r){
        uint32_t mainp=r.r(0), argc=r.r(1), argv=r.r(2), init=r.r(3);
        uint32_t envp = argv + (argc + 1) * 4;
        if(init) r.callArm(init, argc, argv, envp, 0);
        int rc=r.callArm(mainp, argc, argv, envp, 0);
        r.stopFromArmMainReturn((int)r.r(0));
        return (uint32_t)rc;
    });
    rt.registerHostcall("_Znwj", [](Runtime&r){
        try { return r.mem().alloc(r.r(0)?r.r(0):1,8,"operator new"); }
        catch (const std::exception&) { std::cerr << "operator new failed for " << r.r(0) << " byte(s)\n"; return 0u; }
    });
    rt.registerHostcall("_Znaj", [](Runtime&r){
        try { return r.mem().alloc(r.r(0)?r.r(0):1,8,"operator new[]"); }
        catch (const std::exception&) { std::cerr << "operator new[] failed for " << r.r(0) << " byte(s)\n"; return 0u; }
    });
    rt.registerHostcall("_ZdlPv", [](Runtime&r){ r.mem().freeBlock(r.r(0)); return 0u; });
    rt.registerHostcall("_ZdaPv", [](Runtime&r){ r.mem().freeBlock(r.r(0)); return 0u; });
    rt.registerHostcall("_ZdlPvj", [](Runtime&r){ r.mem().freeBlock(r.r(0)); return 0u; });
    rt.registerHostcall("_ZdaPvj", [](Runtime&r){ r.mem().freeBlock(r.r(0)); return 0u; });
    rt.registerHostcall("__cxa_begin_catch", [](Runtime&r){ return r.r(0); });
    rt.registerHostcall("__cxa_end_catch", [](Runtime&){ return 0u; });
    rt.registerHostcall("__cxa_atexit", [](Runtime&){ return 0u; });
    rt.registerHostcall("__cxa_guard_acquire", [](Runtime&r){ uint32_t g=r.r(0); return (g && r.mem().isMapped(g,1) && r.mem().read8(g)) ? 0u : 1u; });
    rt.registerHostcall("__cxa_guard_release", [](Runtime&r){ uint32_t g=r.r(0); if (g && r.mem().isMapped(g,1)) r.mem().write8(g,1); return 0u; });
    rt.registerHostcall("__cxa_guard_abort", [](Runtime&){ return 0u; });
    rt.registerHostcall("__gxx_personality_sj0", [](Runtime&){ return 0u; });
    rt.registerHostcall("__cxa_rethrow", [](Runtime&r){ r.stop(127); return 0u; });
    rt.registerHostcall("__cxa_end_cleanup", [](Runtime&r){ r.stop(127); return 0u; });
    rt.registerHostcall("__cxa_pure_virtual", [](Runtime&r){ std::cerr<<"pure virtual call\n"; r.stop(127); return 0u; });
    rt.registerHostcall("__gxx_personality_v0", [](Runtime&){ return 0u; });
    rt.registerHostcall("_ZSt17__throw_bad_allocv", [](Runtime&r){ std::cerr<<"bad_alloc\n"; r.stop(127); return 0u; });
    rt.registerHostcall("_ZSt20__throw_length_errorPKc", [](Runtime&r){ std::cerr<<"length_error: "<<(r.r(0)?r.mem().readCString(r.r(0)):std::string())<<"\n"; r.stop(127); return 0u; });
    rt.registerHostcall("_ZSt20__throw_out_of_rangePKc", [](Runtime&r){ std::cerr<<"out_of_range: "<<(r.r(0)?r.mem().readCString(r.r(0)):std::string())<<"\n"; r.stop(127); return 0u; });
    registerCxxAbiHostcalls(rt);
}


struct HostAudioClip {
    std::string name;
    uint32_t rate = 22050;
    uint16_t channels = 2;
    std::vector<int16_t> samples; // interleaved, signed 16-bit PCM
};

struct HostAudioEvent {
    bool music = false;
    bool loop = false;
    int channel = -1;
    uint64_t frame = 0;
    int volume = 128;
    HostAudioClip clip;
};

struct HostLiveVoice {
    HostAudioClip clip;
    double pos = 0.0;
    int volume = 128;
    int loops_left = 0; // -1 is infinite, otherwise remaining restart count
    bool active = false;
    bool paused = false;
    int channel = -1;
    int64_t frames_left = -1; // output frames until timed stop; -1 means unlimited
};

struct Sdl12AudioDyn {
    using Uint8 = unsigned char;
    using Uint16 = unsigned short;
    using Uint32 = unsigned int;
    using Callback = void (*)(void*, Uint8*, int);
    struct AudioSpec {
        int freq;
        Uint16 format;
        Uint8 channels;
        Uint8 silence;
        Uint16 samples;
        Uint32 size;
        Callback callback;
        void *userdata;
    };
    void *lib = nullptr;
    int (*SDL_InitSubSystem)(Uint32) = nullptr;
    void (*SDL_QuitSubSystem)(Uint32) = nullptr;
    int (*SDL_OpenAudio)(AudioSpec*, AudioSpec*) = nullptr;
    void (*SDL_CloseAudio)() = nullptr;
    void (*SDL_PauseAudio)(int) = nullptr;
    void (*SDL_LockAudio)() = nullptr;
    void (*SDL_UnlockAudio)() = nullptr;
    const char *(*SDL_GetError)() = nullptr;
    bool attempted = false;
    bool opened = false;
};

struct HostAudioState {
    int rate = 22050;
    int channels = 2;
    int music_volume = 128;
    int chunk_volume = 128;
    bool capture_written = false;
    std::vector<int16_t> capture; // synthesized interleaved stereo at rate
    std::vector<HostAudioEvent> events;

    std::string output_mode = "auto";
    bool output_required = false;
    bool output_warned = false;
    std::mutex live_mutex;
    Sdl12AudioDyn sdl;
    int live_rate = 22050;
    int live_channels = 2;
    HostLiveVoice music;
    bool music_active = false;
    bool music_paused = false;
    // SDL_mixer Mix_HookMusicFinished() support.  Engines such as Propis'
    // DGE_Sound rely on the finished callback to chain/loop music: a track is
    // played once and re-armed from MusicFinished().  The host audio thread
    // detects the active->finished transition and sets music_finished_pending;
    // the runtime thread dispatches the guest callback from a pump point so the
    // host audio callback never re-enters the ARM runtime.
    uint32_t music_finished_cb = 0;
    bool music_finished_pending = false;
    HostLiveVoice movie;
    bool movie_active = false;
    bool movie_paused = false;
    std::array<HostLiveVoice, 64> channel_voices{};

    // SDL_OpenAudio guest-callback path used by software SDL 1.2 titles.
    bool guest_audio_opened = false;
    bool guest_audio_paused = true;
    uint32_t guest_audio_callback = 0;
    uint32_t guest_audio_userdata = 0;
    uint32_t guest_audio_buffer = 0;
    uint32_t guest_audio_buffer_bytes = 0;
    uint16_t guest_audio_format = 0x8010;
    uint8_t guest_audio_channels = 2;
    uint16_t guest_audio_samples = 512;
    std::vector<int16_t> guest_stream_queue;
    size_t guest_stream_pos = 0;
};

static HostAudioState g_audio;

static std::string lowerAudioMode(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return s;
}


static void mixVoiceFrames(int16_t *out, int out_frames, int out_rate, HostLiveVoice &v) {
    if (!v.active || v.paused || v.clip.samples.empty() || out_frames <= 0) return;
    const int src_ch = std::max<unsigned>(1, v.clip.channels);
    const size_t src_frames = v.clip.samples.size() / (size_t)src_ch;
    if (!src_frames) { v.active = false; return; }
    const double step = (double)std::max<uint32_t>(1, v.clip.rate) / (double)std::max(1, out_rate);
    const double scale = std::max(0, std::min(128, v.volume)) / 128.0;
    for (int of = 0; of < out_frames && v.active; ++of) {
        if (v.frames_left == 0) { v.active = false; break; }
        size_t si = (size_t)v.pos;
        while (si >= src_frames) {
            if (v.loops_left == 0) { v.active = false; break; }
            if (v.loops_left > 0) --v.loops_left;
            v.pos -= (double)src_frames;
            si = (size_t)v.pos;
        }
        if (!v.active) break;
        int16_t l = 0, rr = 0;
        if (src_ch == 1) {
            l = rr = v.clip.samples[si];
        } else {
            l = v.clip.samples[si * 2 + 0];
            rr = v.clip.samples[si * 2 + 1];
        }
        int li = (int)out[of * 2 + 0] + (int)std::lrint((double)l * scale);
        int ri = (int)out[of * 2 + 1] + (int)std::lrint((double)rr * scale);
        out[of * 2 + 0] = (int16_t)std::max(-32768, std::min(32767, li));
        out[of * 2 + 1] = (int16_t)std::max(-32768, std::min(32767, ri));
        v.pos += step;
        if (v.frames_left > 0) --v.frames_left;
    }
}

static void sdl12AudioCallback(void*, unsigned char *stream, int len) {
    std::memset(stream, 0, (size_t)std::max(0, len));
    if (len <= 0) return;
    std::lock_guard<std::mutex> lock(g_audio.live_mutex);
    const int frames = len / (int)(sizeof(int16_t) * 2);
    auto *out = reinterpret_cast<int16_t*>(stream);
    if (g_audio.movie_active && !g_audio.movie_paused) {
        mixVoiceFrames(out, frames, g_audio.live_rate, g_audio.movie);
        if (!g_audio.movie.active) g_audio.movie_active = false;
    }
    if (g_audio.music_active && !g_audio.music_paused) {
        mixVoiceFrames(out, frames, g_audio.live_rate, g_audio.music);
        if (!g_audio.music.active) {
            // Music reached end-of-stream on its own (loops exhausted).  Flag the
            // finished transition so the runtime thread can dispatch the guest's
            // Mix_HookMusicFinished() callback; do not call into ARM from here.
            g_audio.music_active = false;
            if (g_audio.music_finished_cb) g_audio.music_finished_pending = true;
        }
    }
    for (auto &v : g_audio.channel_voices) {
        if (!v.active || v.paused) continue;
        mixVoiceFrames(out, frames, g_audio.live_rate, v);
    }
    // Software SDL titles can provide their own SDL_OpenAudio callback.  The
    // emulated callback is pumped from the guest thread and queued here as
    // normalized stereo S16 samples so the host audio thread never re-enters
    // the ARM runtime.
    size_t avail = g_audio.guest_stream_queue.size() > g_audio.guest_stream_pos
                 ? g_audio.guest_stream_queue.size() - g_audio.guest_stream_pos
                 : 0;
    size_t want = (size_t)frames * 2u;
    size_t n = std::min(avail, want);
    for (size_t i = 0; i < n; ++i) {
        int mixed = (int)out[i] + (int)g_audio.guest_stream_queue[g_audio.guest_stream_pos + i];
        out[i] = (int16_t)std::max(-32768, std::min(32767, mixed));
    }
    g_audio.guest_stream_pos += n;
    if (g_audio.guest_stream_pos > 8192 && g_audio.guest_stream_pos * 2 > g_audio.guest_stream_queue.size()) {
        g_audio.guest_stream_queue.erase(g_audio.guest_stream_queue.begin(), g_audio.guest_stream_queue.begin() + (ptrdiff_t)g_audio.guest_stream_pos);
        g_audio.guest_stream_pos = 0;
    }
}


static std::string hostExeDir() {
#if defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = 0;
        char *slash = std::strrchr(buf, '/');
        if (slash) { *slash = 0; return std::string(buf); }
    }
#endif
    return ".";
}

static void *dlopenAudioLibrary() {
    const char *env = std::getenv("CAANOO_SDL12_LIBRARY");
    if (env && *env) {
        if (void *h = dlopen(env, RTLD_NOW | RTLD_LOCAL)) return h;
    }
    std::string dir = hostExeDir();
    std::vector<std::string> candidates = {
        dir + "/../third_party/build/lib/libSDL-1.2.so.0",
        dir + "/../third_party/build/lib/libSDL-1.2.so",
        dir + "/third_party/build/lib/libSDL-1.2.so.0",
        dir + "/third_party/build/lib/libSDL-1.2.so",
        "./third_party/build/lib/libSDL-1.2.so.0",
        "./third_party/build/lib/libSDL-1.2.so",
        "third_party/build/lib/libSDL-1.2.so.0",
        "third_party/build/lib/libSDL-1.2.so",
        "libSDL-1.2.so.0",
        "libSDL-1.2.so",
        "libSDL.so"
    };
    for (const auto &c : candidates) {
        if (void *h = dlopen(c.c_str(), RTLD_NOW | RTLD_LOCAL)) return h;
    }
    return nullptr;
}

static bool initSdl12Audio(Runtime &r, int freq, int channels, int chunk) {
    std::string mode = lowerAudioMode(r.options().audio_output);
    if (mode.empty()) mode = "auto";
    g_audio.output_mode = mode;
    g_audio.output_required = (mode == "sdl" || mode == "sdl1.2" || mode == "sdl12");
    if (mode == "none" || mode == "off" || mode == "0") return false;
    if (mode != "auto" && mode != "sdl" && mode != "sdl1.2" && mode != "sdl12") {
        if (!g_audio.output_warned) std::cerr << "audio: unknown --audio-output '" << r.options().audio_output << "'; using auto.\n";
        g_audio.output_warned = true;
    }
    auto &d = g_audio.sdl;
    if (d.opened) return true;
    if (!d.attempted) {
        d.attempted = true;
        d.lib = dlopenAudioLibrary();
        if (d.lib) {
            d.SDL_InitSubSystem = reinterpret_cast<decltype(d.SDL_InitSubSystem)>(dlsym(d.lib, "SDL_InitSubSystem"));
            d.SDL_QuitSubSystem = reinterpret_cast<decltype(d.SDL_QuitSubSystem)>(dlsym(d.lib, "SDL_QuitSubSystem"));
            d.SDL_OpenAudio = reinterpret_cast<decltype(d.SDL_OpenAudio)>(dlsym(d.lib, "SDL_OpenAudio"));
            d.SDL_CloseAudio = reinterpret_cast<decltype(d.SDL_CloseAudio)>(dlsym(d.lib, "SDL_CloseAudio"));
            d.SDL_PauseAudio = reinterpret_cast<decltype(d.SDL_PauseAudio)>(dlsym(d.lib, "SDL_PauseAudio"));
            d.SDL_LockAudio = reinterpret_cast<decltype(d.SDL_LockAudio)>(dlsym(d.lib, "SDL_LockAudio"));
            d.SDL_UnlockAudio = reinterpret_cast<decltype(d.SDL_UnlockAudio)>(dlsym(d.lib, "SDL_UnlockAudio"));
            d.SDL_GetError = reinterpret_cast<decltype(d.SDL_GetError)>(dlsym(d.lib, "SDL_GetError"));
        }
    }
    if (!d.lib || !d.SDL_OpenAudio || !d.SDL_PauseAudio) {
        if (g_audio.output_required) std::cerr << "audio: SDL 1.2 output requested but libSDL-1.2 could not be loaded. Install SDL 1.2 runtime or use --audio-output none.\n";
        else if (!g_audio.output_warned) std::cerr << "audio: SDL 1.2 runtime unavailable; live audio output disabled. WAV capture still works.\n";
        g_audio.output_warned = true;
        return false;
    }
    constexpr uint32_t SDL_INIT_AUDIO_FLAG = 0x00000010u;
    if (d.SDL_InitSubSystem) d.SDL_InitSubSystem(SDL_INIT_AUDIO_FLAG);
    Sdl12AudioDyn::AudioSpec want{};
    Sdl12AudioDyn::AudioSpec got{};
    want.freq = freq > 0 ? freq : 22050;
    want.format = 0x8010; // AUDIO_S16SYS on little-endian Linux hosts
    want.channels = 2;
    want.samples = (uint16_t)std::max(128, std::min(8192, chunk > 0 ? chunk : 512));
    want.callback = sdl12AudioCallback;
    want.userdata = nullptr;
    if (d.SDL_OpenAudio(&want, &got) != 0) {
        const char *err = d.SDL_GetError ? d.SDL_GetError() : "unknown error";
        if (g_audio.output_required || !g_audio.output_warned) std::cerr << "audio: SDL_OpenAudio failed: " << (err ? err : "unknown") << "\n";
        g_audio.output_warned = true;
        return false;
    }
    g_audio.live_rate = got.freq ? got.freq : want.freq;
    g_audio.live_channels = 2; // callback currently mixes stereo S16
    d.SDL_PauseAudio(0);
    d.opened = true;
    std::cerr << "audio: SDL 1.2 live output enabled freq=" << g_audio.live_rate << " channels=2 samples=" << want.samples << "\n";
    return true;
}

static void stopSdl12Audio() {
    auto &d = g_audio.sdl;
    if (!d.opened) return;
    if (d.SDL_PauseAudio) d.SDL_PauseAudio(1);
    if (d.SDL_LockAudio) d.SDL_LockAudio();
    {
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        g_audio.music_active = false;
        g_audio.music_paused = false;
        g_audio.movie_active = false;
        g_audio.movie_paused = false;
        g_audio.guest_audio_opened = false;
        g_audio.guest_audio_paused = true;
        g_audio.guest_stream_queue.clear();
        g_audio.guest_stream_pos = 0;
        for (auto &v : g_audio.channel_voices) v = HostLiveVoice{};
    }
    if (d.SDL_UnlockAudio) d.SDL_UnlockAudio();
    if (d.SDL_CloseAudio) d.SDL_CloseAudio();
    if (d.SDL_QuitSubSystem) d.SDL_QuitSubSystem(0x00000010u);
    d.opened = false;
}

static unsigned bytesPerGuestAudioSample(uint16_t fmt) {
    switch (fmt & 0xffu) {
        case 8: return 1;
        case 16: return 2;
        default: return 2;
    }
}

static void appendGuestAudioBuffer(Runtime &r, uint32_t buf, uint32_t len) {
    if (!buf || !len || !r.mem().isMapped(buf, len)) return;
    const uint8_t *p = r.mem().ptr(buf, len);
    const uint16_t fmt = g_audio.guest_audio_format;
    const unsigned ch = std::max<unsigned>(1, g_audio.guest_audio_channels);
    const unsigned bps = bytesPerGuestAudioSample(fmt);
    if (bps == 0) return;
    size_t frames = len / (bps * ch);
    if (!frames) return;
    std::vector<int16_t> tmp;
    tmp.reserve(frames * 2u);
    for (size_t f = 0; f < frames; ++f) {
        int vals[2] = {0, 0};
        for (unsigned c = 0; c < std::min<unsigned>(ch, 2); ++c) {
            const uint8_t *q = p + (f * ch + c) * bps;
            int sample = 0;
            if (bps == 1) {
                if (fmt & 0x8000u) sample = (int8_t)q[0] << 8;
                else sample = ((int)q[0] - 128) << 8;
            } else {
                uint16_t raw = (uint16_t)q[0] | ((uint16_t)q[1] << 8);
                if (fmt & 0x8000u) sample = (int16_t)raw;
                else sample = (int)raw - 32768;
            }
            vals[c] = sample;
        }
        if (ch == 1) vals[1] = vals[0];
        tmp.push_back((int16_t)std::max(-32768, std::min(32767, vals[0])));
        tmp.push_back((int16_t)std::max(-32768, std::min(32767, vals[1])));
    }
    std::lock_guard<std::mutex> lock(g_audio.live_mutex);
    if (g_audio.guest_stream_queue.size() > (size_t)std::max(1, g_audio.rate) * 2u) {
        g_audio.guest_stream_queue.clear();
        g_audio.guest_stream_pos = 0;
    }
    g_audio.guest_stream_queue.insert(g_audio.guest_stream_queue.end(), tmp.begin(), tmp.end());
}

// Dispatch the guest Mix_HookMusicFinished() callback on the runtime thread when
// the host mixer has flagged a natural end-of-music transition.  This must run
// where re-entering the ARM runtime is safe (event/present pump points), never
// from the host audio callback.
static void pumpMusicFinished(Runtime &r) {
    uint32_t cb = 0;
    {
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        if (!g_audio.music_finished_pending) return;
        g_audio.music_finished_pending = false;
        cb = g_audio.music_finished_cb;
    }
    if (cb) r.callArm(cb);
}

static void pumpGuestAudioCallback(Runtime &r) {
    if (!g_audio.guest_audio_opened || g_audio.guest_audio_paused || !g_audio.guest_audio_callback || !g_audio.guest_audio_buffer || !g_audio.guest_audio_buffer_bytes) return;
    if (!g_audio.sdl.opened && !initSdl12Audio(r, g_audio.rate, g_audio.channels, g_audio.guest_audio_samples)) return;
    size_t queued_frames = 0;
    {
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        size_t queued_samples = g_audio.guest_stream_queue.size() > g_audio.guest_stream_pos ? g_audio.guest_stream_queue.size() - g_audio.guest_stream_pos : 0;
        queued_frames = queued_samples / 2u;
    }
    size_t target_frames = (size_t)std::max(1, g_audio.rate) / 5u; // ~200 ms queued.
    unsigned bps = bytesPerGuestAudioSample(g_audio.guest_audio_format);
    unsigned ch = std::max<unsigned>(1, g_audio.guest_audio_channels);
    size_t buffer_frames = std::max<size_t>(1, g_audio.guest_audio_buffer_bytes / (bps * ch));
    int guard = 0;
    while (queued_frames < target_frames && guard++ < 8) {
        std::memset(r.mem().ptr(g_audio.guest_audio_buffer, g_audio.guest_audio_buffer_bytes), 0, g_audio.guest_audio_buffer_bytes);
        r.callArm(g_audio.guest_audio_callback, g_audio.guest_audio_userdata, g_audio.guest_audio_buffer, g_audio.guest_audio_buffer_bytes, 0);
        appendGuestAudioBuffer(r, g_audio.guest_audio_buffer, g_audio.guest_audio_buffer_bytes);
        queued_frames += buffer_frames;
    }
}

static void playLiveMusic(Runtime &r, const HostAudioClip &clip, int volume, int loops) {
    if (!g_audio.sdl.opened && !initSdl12Audio(r, g_audio.rate, g_audio.channels, 512)) return;
    if (g_audio.sdl.SDL_LockAudio) g_audio.sdl.SDL_LockAudio();
    {
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        g_audio.music = HostLiveVoice{};
        g_audio.music.clip = clip;
        g_audio.music.volume = volume;
        g_audio.music.loops_left = loops;
        g_audio.music.active = true;
        g_audio.music.paused = false;
        g_audio.music.channel = -1;
        g_audio.music.frames_left = -1;
        g_audio.music_active = true;
        g_audio.music_paused = false;
    }
    if (g_audio.sdl.SDL_UnlockAudio) g_audio.sdl.SDL_UnlockAudio();
}

static int firstFreeLiveChannelLocked() {
    for (size_t i = 0; i < g_audio.channel_voices.size(); ++i) {
        if (!g_audio.channel_voices[i].active) return (int)i;
    }
    return 0;
}

static int playLiveChunk(Runtime &r, const HostAudioClip &clip, int volume, int loops, int requested_channel, int ticks_ms) {
    if (!g_audio.sdl.opened && !initSdl12Audio(r, g_audio.rate, g_audio.channels, 512)) return -1;
    int played_channel = -1;
    if (g_audio.sdl.SDL_LockAudio) g_audio.sdl.SDL_LockAudio();
    {
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        int ch = requested_channel;
        if (ch < 0) ch = firstFreeLiveChannelLocked();
        if (ch < 0 || ch >= (int)g_audio.channel_voices.size()) ch = 0;
        HostLiveVoice v;
        v.clip = clip;
        v.volume = volume;
        v.loops_left = loops < 0 ? -1 : loops;
        v.active = true;
        v.paused = false;
        v.channel = ch;
        v.frames_left = ticks_ms > 0 ? (int64_t)std::max<int64_t>(1, (int64_t)((double)ticks_ms * (double)std::max(1, g_audio.live_rate) / 1000.0)) : -1;
        g_audio.channel_voices[(size_t)ch] = std::move(v);
        played_channel = ch;
    }
    if (g_audio.sdl.SDL_UnlockAudio) g_audio.sdl.SDL_UnlockAudio();
    return played_channel;
}

static void pauseLiveChannel(int channel) {
    std::lock_guard<std::mutex> lock(g_audio.live_mutex);
    if (channel < 0) {
        for (auto &v : g_audio.channel_voices) {
            v.active = false;
            v.paused = true;
        }
        return;
    }
    if (channel < (int)g_audio.channel_voices.size()) {
        g_audio.channel_voices[(size_t)channel].active = false;
        g_audio.channel_voices[(size_t)channel].paused = true;
    }
}

static void queueAudioEvent(Runtime &r, const HostAudioClip &clip, int volume, bool music, int channel, bool loop);

static void playLiveMovie(Runtime &r, const HostAudioClip &clip, int volume) {
    if (!g_audio.sdl.opened && !initSdl12Audio(r, g_audio.rate, g_audio.channels, 512)) return;
    if (g_audio.sdl.SDL_LockAudio) g_audio.sdl.SDL_LockAudio();
    {
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        g_audio.movie = HostLiveVoice{};
        g_audio.movie.clip = clip;
        g_audio.movie.volume = volume;
        g_audio.movie.loops_left = 0;
        g_audio.movie.active = true;
        g_audio.movie.paused = false;
        g_audio.movie.channel = -2;
        g_audio.movie.frames_left = -1;
        g_audio.movie_active = true;
        g_audio.movie_paused = false;
    }
    if (g_audio.sdl.SDL_UnlockAudio) g_audio.sdl.SDL_UnlockAudio();
}

void hostAudioPlayMovie(Runtime &rt, const std::string &name, uint32_t rate, uint16_t channels, const std::vector<int16_t> &samples, int volume) {
    if (samples.empty()) return;
    HostAudioClip clip;
    clip.name = name;
    clip.rate = rate ? rate : 22050;
    clip.channels = channels ? channels : 2;
    clip.samples = samples;
    queueAudioEvent(rt, clip, volume, true, -1, false);
    playLiveMovie(rt, clip, volume);
    std::cerr << "audio: movie stream " << name << " rate=" << clip.rate
              << " channels=" << clip.channels
              << " frames=" << (clip.samples.size() / std::max<unsigned>(1, clip.channels))
              << " -> live mixer\n";
}

void hostAudioStopMovie() {
    std::lock_guard<std::mutex> lock(g_audio.live_mutex);
    g_audio.movie_active = false;
    g_audio.movie_paused = false;
    g_audio.movie.clip.samples.clear();
}

void hostAudioPauseMovie(bool paused) {
    std::lock_guard<std::mutex> lock(g_audio.live_mutex);
    if (g_audio.movie_active) g_audio.movie_paused = paused;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static void wr16(std::ostream &os, uint16_t v) { char b[2]={(char)(v&255),(char)(v>>8)}; os.write(b,2); }
static void wr32(std::ostream &os, uint32_t v) { char b[4]={(char)(v&255),(char)((v>>8)&255),(char)((v>>16)&255),(char)((v>>24)&255)}; os.write(b,4); }

static bool decodePcmWave(const uint8_t *data, size_t size, const std::string &name, HostAudioClip &out) {
    if (!data || size < 44 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) return false;
    size_t pos = 12;
    uint16_t fmt = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t *pcm = nullptr;
    size_t pcm_size = 0;
    while (pos + 8 <= size) {
        const uint8_t *ck = data + pos;
        uint32_t n = rd32(ck + 4);
        pos += 8;
        if (pos + n > size) break;
        if (std::memcmp(ck, "fmt ", 4) == 0 && n >= 16) {
            fmt = rd16(data + pos + 0);
            channels = rd16(data + pos + 2);
            rate = rd32(data + pos + 4);
            bits = rd16(data + pos + 14);
        } else if (std::memcmp(ck, "data", 4) == 0) {
            pcm = data + pos;
            pcm_size = n;
        }
        pos += n + (n & 1u);
    }
    if (fmt != 1 || !pcm || !pcm_size || !channels || channels > 2 || !rate || (bits != 8 && bits != 16)) return false;
    out.name = name;
    out.rate = rate;
    out.channels = channels;
    out.samples.clear();
    size_t frames = pcm_size / ((bits / 8) * channels);
    out.samples.reserve(frames * channels);
    for (size_t i = 0; i < frames * channels; ++i) {
        if (bits == 8) {
            int v = (int)pcm[i] - 128;
            out.samples.push_back((int16_t)(v << 8));
        } else {
            size_t j = i * 2;
            out.samples.push_back((int16_t)(pcm[j] | (pcm[j + 1] << 8)));
        }
    }
    return true;
}

static bool readWholeFile(const std::string &path, std::vector<uint8_t> &out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n <= 0 || n > (std::streamoff)(128ull * 1024ull * 1024ull)) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)n);
    f.read((char*)out.data(), n);
    return (bool)f;
}

static bool decodeWaveFromArmMemory(Runtime &r, uint32_t addr, const std::string &name, HostAudioClip &out) {
    if (!addr || !r.mem().isMapped(addr, 12)) return false;
    const uint8_t *hdr = r.mem().ptr(addr, 12);
    if (std::memcmp(hdr, "RIFF", 4) != 0) return false;
    uint32_t total = rd32(hdr + 4) + 8u;
    if (total < 44 || total > 64u * 1024u * 1024u || !r.mem().isMapped(addr, total)) return false;
    return decodePcmWave(r.mem().ptr(addr, total), total, name, out);
}

static bool readRwopsBytes(Runtime &r, uint32_t src, std::vector<uint8_t> &bytes, size_t max_bytes = 64u * 1024u * 1024u) {
    bytes.clear();
    if (!src) return false;

    if (FILE *f = (FILE*)r.handle(src, "FILE")) {
        long pos = std::ftell(f);
        if (std::fseek(f, 0, SEEK_END) != 0) return false;
        long end = std::ftell(f);
        if (end < 0 || (uint64_t)end > (uint64_t)max_bytes) {
            if (pos >= 0) std::fseek(f, pos, SEEK_SET);
            return false;
        }
        std::fseek(f, 0, SEEK_SET);
        bytes.resize((size_t)end);
        size_t got = bytes.empty() ? 0 : std::fread(bytes.data(), 1, bytes.size(), f);
        bytes.resize(got);
        if (pos >= 0) std::fseek(f, pos, SEEK_SET);
        return !bytes.empty();
    }

    // SDL_RWFromMem() returns a guest SDL_RWops struct.  For compatibility with
    // older permissive code paths, also accept a raw guest pointer to a RIFF/WAVE
    // block when the caller bypassed SDL_RWFromMem().
    if (r.mem().isMapped(src, 32)) {
        uint32_t base = r.mem().read32(src + 20);
        uint32_t stop = r.mem().read32(src + 28);
        if (stop > base && (uint64_t)(stop - base) <= (uint64_t)max_bytes && r.mem().isMapped(base, stop - base)) {
            bytes.resize(stop - base);
            r.mem().readBlock(base, bytes.data(), bytes.size());
            return !bytes.empty();
        }
    }

    if (r.mem().isMapped(src, 12)) {
        const uint8_t *hdr = r.mem().ptr(src, 12);
        if (std::memcmp(hdr, "RIFF", 4) == 0) {
            uint32_t total = rd32(hdr + 4) + 8u;
            if (total >= 12 && (uint64_t)total <= (uint64_t)max_bytes && r.mem().isMapped(src, total)) {
                bytes.resize(total);
                r.mem().readBlock(src, bytes.data(), bytes.size());
                return !bytes.empty();
            }
        }
    }
    return false;
}

static bool decodeWaveFromRwops(Runtime &r, uint32_t src, const std::string &name, HostAudioClip &out) {
    std::vector<uint8_t> bytes;
    if (!readRwopsBytes(r, src, bytes)) return false;
    return decodePcmWave(bytes.data(), bytes.size(), name, out);
}

static void queueAudioEvent(Runtime &r, const HostAudioClip &clip, int volume, bool music, int channel, bool loop) {
    if (r.options().audio_capture_path.empty() || clip.samples.empty()) return;
    HostAudioEvent ev;
    ev.music = music;
    ev.loop = loop;
    ev.channel = channel;
    ev.frame = r.framesPresented();
    ev.volume = std::max(0, std::min(128, volume));
    ev.clip = clip;
    g_audio.events.push_back(std::move(ev));
    if (r.options().input_trace) {
        std::cerr << "audio-capture: event " << (music ? "music" : "chunk")
                  << " from " << clip.name << " at frame=" << r.framesPresented()
                  << " volume=" << volume << "\n";
    }
}

static size_t audioFrameToSampleFrame(uint64_t frame, int out_rate) {
    // The GLES stub has no real display clock.  Rhythmos presents near a 60 Hz
    // cadence on device, so use 60 fps as the deterministic capture timeline.
    long double v = ((long double)frame * (long double)out_rate) / 60.0L;
    if (v < 0) return 0;
    if (v > (long double)std::numeric_limits<size_t>::max()) return std::numeric_limits<size_t>::max();
    return (size_t)v;
}

static void mixClipInto(std::vector<int32_t> &mix, size_t start_frame, size_t end_frame,
                        const HostAudioClip &clip, int volume, bool loop) {
    const int out_ch = 2;
    const int out_rate = std::max(8000, g_audio.rate);
    size_t total_frames = mix.size() / out_ch;
    if (start_frame >= total_frames || start_frame >= end_frame || clip.samples.empty()) return;
    end_frame = std::min(end_frame, total_frames);
    size_t src_ch = std::max<unsigned>(1, clip.channels);
    size_t src_frames = clip.samples.size() / src_ch;
    if (!src_frames) return;
    double step = (double)clip.rate / (double)out_rate;
    double pos = 0.0;
    double scale = std::max(0, std::min(128, volume)) / 128.0;
    for (size_t of = start_frame; of < end_frame; ++of) {
        size_t si = (size_t)pos;
        if (si >= src_frames) {
            if (!loop) break;
            si %= src_frames;
            pos = (double)si;
        }
        int16_t l, rr;
        if (src_ch == 1) {
            l = rr = clip.samples[si];
        } else {
            l = clip.samples[si * 2 + 0];
            rr = clip.samples[si * 2 + 1];
        }
        mix[of * 2 + 0] += (int32_t)std::lrint((double)l * scale);
        mix[of * 2 + 1] += (int32_t)std::lrint((double)rr * scale);
        pos += step;
    }
}

static void synthesizeAudioCapture(Runtime &r) {
    if (!g_audio.capture.empty() || g_audio.events.empty()) return;
    const int out_ch = 2;
    const int out_rate = std::max(8000, g_audio.rate);
    g_audio.channels = out_ch;
    size_t total_frames = (size_t)std::max(1.0, r.options().audio_capture_seconds) * (size_t)out_rate;
    std::vector<int32_t> mix(total_frames * out_ch, 0);

    std::stable_sort(g_audio.events.begin(), g_audio.events.end(), [](const HostAudioEvent &a, const HostAudioEvent &b) {
        if (a.frame != b.frame) return a.frame < b.frame;
        return a.music && !b.music;
    });

    std::vector<size_t> music_indices;
    for (size_t i = 0; i < g_audio.events.size(); ++i)
        if (g_audio.events[i].music) music_indices.push_back(i);

    for (size_t mi = 0; mi < music_indices.size(); ++mi) {
        const HostAudioEvent &ev = g_audio.events[music_indices[mi]];
        size_t start = audioFrameToSampleFrame(ev.frame, out_rate);
        size_t end = total_frames;
        if (mi + 1 < music_indices.size())
            end = std::min(end, audioFrameToSampleFrame(g_audio.events[music_indices[mi + 1]].frame, out_rate));
        mixClipInto(mix, start, end, ev.clip, ev.volume, ev.loop);
    }

    for (const HostAudioEvent &ev : g_audio.events) {
        if (ev.music) continue;
        size_t start = audioFrameToSampleFrame(ev.frame, out_rate);
        size_t src_frames = ev.clip.samples.size() / std::max<unsigned>(1, ev.clip.channels);
        size_t approx_len = (size_t)((long double)src_frames * (long double)out_rate / std::max<uint32_t>(1, ev.clip.rate)) + 1;
        mixClipInto(mix, start, std::min(total_frames, start + approx_len), ev.clip, ev.volume, false);
    }

    g_audio.capture.resize(total_frames * out_ch);
    for (size_t i = 0; i < mix.size(); ++i) {
        int32_t v = std::max<int32_t>(-32768, std::min<int32_t>(32767, mix[i]));
        g_audio.capture[i] = (int16_t)v;
    }
    std::cerr << "audio-capture: synthesized " << g_audio.events.size()
              << " event(s) into " << total_frames << " frame(s)\n";
}

static void appendClipToCapture(Runtime &r, const HostAudioClip &clip, double seconds, int volume) {
    if (r.options().audio_capture_path.empty() || clip.samples.empty()) return;
    const int out_ch = 2;
    const int out_rate = std::max(8000, g_audio.rate);
    g_audio.channels = out_ch;
    size_t old_target = (size_t)std::max(1.0, seconds) * (size_t)out_rate;
    std::vector<int32_t> mix(old_target * out_ch, 0);
    mixClipInto(mix, 0, old_target, clip, volume, true);
    g_audio.capture.resize(old_target * out_ch);
    for (size_t i = 0; i < mix.size(); ++i) {
        int32_t v = std::max<int32_t>(-32768, std::min<int32_t>(32767, mix[i]));
        g_audio.capture[i] = (int16_t)v;
    }
    std::cerr << "audio-capture: queued fallback " << old_target << " frame(s) from " << clip.name << "\n";
}

static void writeCaptureWav(const std::string &path) {
    if (path.empty() || g_audio.capture_written) return;
    g_audio.capture_written = true;
    std::ofstream os(path, std::ios::binary);
    if (!os) { std::cerr << "audio-capture: failed to open " << path << "\n"; return; }
    uint16_t channels = 2;
    uint32_t rate = (uint32_t)std::max(8000, g_audio.rate);
    uint16_t bits = 16;
    uint32_t data_bytes = (uint32_t)std::min<size_t>(g_audio.capture.size() * sizeof(int16_t), std::numeric_limits<uint32_t>::max() - 44u);
    os.write("RIFF",4); wr32(os, 36u + data_bytes); os.write("WAVE",4);
    os.write("fmt ",4); wr32(os, 16); wr16(os, 1); wr16(os, channels); wr32(os, rate);
    wr32(os, rate * channels * (bits / 8)); wr16(os, channels * (bits / 8)); wr16(os, bits);
    os.write("data",4); wr32(os, data_bytes);
    if (data_bytes) os.write((const char*)g_audio.capture.data(), data_bytes);
    std::cerr << "audio-capture: wrote " << path << " (" << data_bytes << " PCM byte(s))\n";
}

void flushAudioCapture(Runtime &rt) {
    if (rt.options().audio_capture_path.empty()) return;
    synthesizeAudioCapture(rt);
    if (g_audio.capture.empty()) {
        // Rhythmos Play should normally reach Mix_PlayMusic.  This fallback keeps
        // validation useful if a future title loads its menu BGM but misses the
        // PlayMusic path due to an unrelated runtime bug.
        std::string fallback = rt.options().game_dir.empty() ? std::string() : (std::filesystem::path(rt.options().game_dir) / "ui_bgm.wav").string();
        std::vector<uint8_t> bytes;
        HostAudioClip clip;
        if (!fallback.empty() && readWholeFile(fallback, bytes) && decodePcmWave(bytes.data(), bytes.size(), fallback, clip)) {
            std::cerr << "audio-capture: no played stream captured; using packaged UI BGM fallback " << fallback << "\n";
            appendClipToCapture(rt, clip, rt.options().audio_capture_seconds, 128);
        }
    }
    writeCaptureWav(rt.options().audio_capture_path);
}

static uint32_t allocAudioHandle(Runtime &r, HostAudioClip clip, const char *kind) {
    auto *owned = new HostAudioClip(std::move(clip));
    return r.allocHandle(owned, kind);
}

struct ScriptedButtonPress {
    uint64_t first_frame = 0;
    uint64_t hold_frames = 8;
    uint64_t actual_first_frame = 0;
    bool by_poll = false;
    int button = 0;
    bool started = false;
};

struct ScriptedAxisMove {
    uint64_t first_frame = 0;
    uint64_t hold_frames = 8;
    uint64_t actual_first_frame = 0;
    bool by_poll = false;
    int axis = 0;
    int16_t value = 0;
    bool started = false;
};

struct ScriptedTouchPress {
    uint64_t first_frame = 0;
    uint64_t hold_frames = 8;
    uint64_t actual_first_frame = 0;
    bool by_poll = false;
    int x = 0;
    int y = 0;
    bool down_sent = false;
    bool up_sent = false;
};

enum class KeyboardTargetKind { Button, Axis };

struct KeyboardBinding {
    unsigned long keysym = 0;
    KeyboardTargetKind kind = KeyboardTargetKind::Button;
    int index = 0;
    int direction = 0;
    std::string label;
};

struct HostInputState {
    bool initialized = false;
    bool warned_js = false;
    std::array<bool, 32> buttons{};
    std::array<uint64_t, 32> keyboard_button_until{};
    std::array<int16_t, 8> axes{};
    std::array<int16_t, 8> keyboard_axes{};
    std::array<uint64_t, 8> keyboard_axis_until{};
    std::array<bool, 32> window_buttons{};
    bool window_left = false;
    bool window_right = false;
    bool window_up = false;
    bool window_down = false;
    int mouse_x = 0;
    int mouse_y = 0;
    uint8_t mouse_buttons = 0;
    bool mouse_seen = false;
    std::vector<KeyboardBinding> keyboard_bindings;
    std::array<int, 128> gamepad_map{};
    std::vector<int> js_fds;
    std::vector<ScriptedButtonPress> script_buttons;
    std::vector<ScriptedAxisMove> script_axes;
    std::vector<ScriptedTouchPress> script_touches;
    termios saved_termios{};
    bool raw_tty = false;
    int saved_stdin_flags = -1;
    int esc_state = 0;
    uint64_t poll_counter = 0;
};

static HostInputState g_input;

static std::string trimCopy(const std::string &s) {
    size_t first = 0;
    while (first < s.size() && std::isspace((unsigned char)s[first])) ++first;
    size_t last = s.size();
    while (last > first && std::isspace((unsigned char)s[last - 1])) --last;
    return s.substr(first, last - first);
}

static std::string lowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return s;
}

static int caanooButtonFromName(std::string name) {
    name = lowerCopy(trimCopy(name));
    if (name.rfind("button", 0) == 0) name = name.substr(6);
    else if (name.rfind("btn", 0) == 0) name = name.substr(3);
    if (name == "a" || name == "south") return 0;
    if (name == "b" || name == "east") return 1;
    if (name == "x" || name == "west") return 2;
    if (name == "y" || name == "north") return 3;
    if (name == "l" || name == "lb" || name == "shoulder_l") return 4;
    if (name == "r" || name == "rb" || name == "shoulder_r") return 5;
    if (name == "vol_down" || name == "voldown" || name == "volume_down") return 6;
    if (name == "vol_up" || name == "volup" || name == "volume_up") return 7;
    if (name == "home" || name == "select" || name == "ok") return 8;
    if (name == "hold" || name == "menu" || name == "back") return 9;
    if (name == "start") return 10;
    char *end = nullptr;
    long v = std::strtol(name.c_str(), &end, 0);
    if (end && *end == 0 && v >= 0 && v < 32) return (int)v;
    return -1;
}


static constexpr unsigned long CKEY_BACKSPACE = 0xff08;
static constexpr unsigned long CKEY_TAB       = 0xff09;
static constexpr unsigned long CKEY_RETURN    = 0xff0d;
static constexpr unsigned long CKEY_ESCAPE    = 0xff1b;
static constexpr unsigned long CKEY_LEFT      = 0xff51;
static constexpr unsigned long CKEY_UP        = 0xff52;
static constexpr unsigned long CKEY_RIGHT     = 0xff53;
static constexpr unsigned long CKEY_DOWN      = 0xff54;
static constexpr unsigned long CKEY_KP_ENTER  = 0xff8d;

static char asciiLowerFromKeysym(unsigned long keysym) {
    if (keysym >= 'A' && keysym <= 'Z') return (char)(keysym - 'A' + 'a');
    if (keysym >= 'a' && keysym <= 'z') return (char)keysym;
    if (keysym >= '0' && keysym <= '9') return (char)keysym;
    if (keysym >= 1 && keysym < 128) return (char)keysym;
    return 0;
}

static bool parseKeyToken(const std::string &token, unsigned long &keysym) {
    std::string t = lowerCopy(trimCopy(token));
    if (t.empty()) return false;
    if (t == "space") { keysym = ' '; return true; }
    if (t == "return" || t == "enter") { keysym = CKEY_RETURN; return true; }
    if (t == "kp_enter" || t == "keypad_enter") { keysym = CKEY_KP_ENTER; return true; }
    if (t == "tab") { keysym = CKEY_TAB; return true; }
    if (t == "backspace" || t == "bksp") { keysym = CKEY_BACKSPACE; return true; }
    if (t == "escape" || t == "esc") { keysym = CKEY_ESCAPE; return true; }
    if (t == "left") { keysym = CKEY_LEFT; return true; }
    if (t == "right") { keysym = CKEY_RIGHT; return true; }
    if (t == "up") { keysym = CKEY_UP; return true; }
    if (t == "down") { keysym = CKEY_DOWN; return true; }
    if (t.size() == 1) { keysym = (unsigned long)(unsigned char)t[0]; return true; }

    char *end = nullptr;
    unsigned long v = std::strtoul(t.c_str(), &end, 0);
    if (end && *end == 0) { keysym = v; return true; }
    return false;
}

static bool parseKeyboardTarget(const std::string &token, KeyboardBinding &binding) {
    std::string t = lowerCopy(trimCopy(token));
    if (t == "left" || t == "dpad_left" || t == "axis0-" || t == "x-") {
        binding.kind = KeyboardTargetKind::Axis; binding.index = 0; binding.direction = -1; return true;
    }
    if (t == "right" || t == "dpad_right" || t == "axis0+" || t == "x+") {
        binding.kind = KeyboardTargetKind::Axis; binding.index = 0; binding.direction = 1; return true;
    }
    if (t == "up" || t == "dpad_up" || t == "axis1-" || t == "y-") {
        binding.kind = KeyboardTargetKind::Axis; binding.index = 1; binding.direction = -1; return true;
    }
    if (t == "down" || t == "dpad_down" || t == "axis1+" || t == "y+") {
        binding.kind = KeyboardTargetKind::Axis; binding.index = 1; binding.direction = 1; return true;
    }
    int button = caanooButtonFromName(t);
    if (button >= 0 && button < 32) {
        binding.kind = KeyboardTargetKind::Button; binding.index = button; binding.direction = 0; return true;
    }
    return false;
}

static void addKeyboardBinding(const char *key, const char *target) {
    unsigned long keysym = 0;
    KeyboardBinding b;
    if (!parseKeyToken(key, keysym) || !parseKeyboardTarget(target, b)) return;
    b.keysym = keysym;
    b.label = std::string(key) + "/" + target;
    g_input.keyboard_bindings.push_back(std::move(b));
}

static void addDefaultKeyboardBindings() {
    addKeyboardBinding("Left",  "left");
    addKeyboardBinding("Right", "right");
    addKeyboardBinding("Up",    "up");
    addKeyboardBinding("Down",  "down");
    addKeyboardBinding("A", "left");
    addKeyboardBinding("D", "right");
    addKeyboardBinding("W", "up");
    addKeyboardBinding("S", "down");
    addKeyboardBinding("Return", "start");
    addKeyboardBinding("kp_enter", "start");
    addKeyboardBinding("Space", "start");
    addKeyboardBinding("P", "start");
    addKeyboardBinding("Tab", "home");
    addKeyboardBinding("Backspace", "menu");
    addKeyboardBinding("Escape", "home");
    addKeyboardBinding("Escape", "menu");
    addKeyboardBinding("Z", "home");
    addKeyboardBinding("J", "home");
    addKeyboardBinding("X", "menu");
    addKeyboardBinding("K", "menu");
    addKeyboardBinding("C", "0");
    addKeyboardBinding("V", "1");
    addKeyboardBinding("U", "2");
    addKeyboardBinding("I", "3");
    addKeyboardBinding("Q", "4");
    addKeyboardBinding("E", "5");
    addKeyboardBinding("1", "6");
    addKeyboardBinding("2", "7");
}

static std::vector<std::string> splitComma(const std::string &s);

static void parseKeyboardMap(const std::string &spec, Runtime &rt) {
    g_input.keyboard_bindings.clear();
    std::string map = trimCopy(spec);
    if (map.empty()) {
        addDefaultKeyboardBindings();
        return;
    }

    if (map.rfind("exact:", 0) == 0) {
        map = map.substr(6);
    } else if (map[0] == '+') {
        addDefaultKeyboardBindings();
        map = map.substr(1);
    }

    for (const std::string &raw : splitComma(map)) {
        std::string item = trimCopy(raw);
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq == std::string::npos) {
            std::cerr << "input: ignoring malformed keyboard map item '" << item << "' (expected KEY=TARGET)\n";
            continue;
        }
        std::string key = trimCopy(item.substr(0, eq));
        std::string target = trimCopy(item.substr(eq + 1));
        unsigned long keysym = 0;
        KeyboardBinding b;
        if (!parseKeyToken(key, keysym)) {
            std::cerr << "input: ignoring keyboard map item '" << item << "' with unknown key token\n";
            continue;
        }
        if (!parseKeyboardTarget(target, b)) {
            std::cerr << "input: ignoring keyboard map item '" << item << "' with unknown target\n";
            continue;
        }
        b.keysym = keysym;
        b.label = key + "/" + target;
        g_input.keyboard_bindings.push_back(std::move(b));
    }

    if (g_input.keyboard_bindings.empty()) {
        std::cerr << "input: custom keyboard map produced no usable bindings; using defaults\n";
        addDefaultKeyboardBindings();
    }
    if (rt.options().input_trace) {
        std::cerr << "input: keyboard bindings=" << g_input.keyboard_bindings.size() << "\n";
    }
}

static void parseGamepadMap(const std::string &spec, Runtime &rt) {
    for (int i = 0; i < (int)g_input.gamepad_map.size(); ++i) g_input.gamepad_map[i] = i < 32 ? i : -1;
    std::string gamepadMap = trimCopy(spec);
    if (gamepadMap.rfind("exact:", 0) == 0) {
        for (int &v : g_input.gamepad_map) v = -1;
        gamepadMap = gamepadMap.substr(6);
    } else if (!gamepadMap.empty() && gamepadMap[0] == '+') {
        gamepadMap = gamepadMap.substr(1);
    }
    for (const std::string &raw : splitComma(gamepadMap)) {
        std::string item = trimCopy(raw);
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq == std::string::npos) {
            std::cerr << "input: ignoring malformed gamepad map item '" << item << "' (expected HOST=CAANOO)\n";
            continue;
        }
        char *end = nullptr;
        std::string hostToken = trimCopy(item.substr(0, eq));
        long host = std::strtol(hostToken.c_str(), &end, 0);
        int caanoo = caanooButtonFromName(item.substr(eq + 1));
        if (end && *end == 0 && host >= 0 && host < (long)g_input.gamepad_map.size() && caanoo >= 0 && caanoo < 32) {
            g_input.gamepad_map[(size_t)host] = caanoo;
        } else {
            std::cerr << "input: ignoring invalid gamepad map item '" << item << "'\n";
        }
    }
    if (rt.options().input_trace) {
        std::cerr << "input: gamepad button map entries=" << g_input.gamepad_map.size() << "\n";
    }
}

static void setWindowButton(Runtime &rt, int button, bool pressed, const char *reason) {
    if (button < 0 || button >= (int)g_input.window_buttons.size()) return;
    if (g_input.window_buttons[button] == pressed) return;
    g_input.window_buttons[button] = pressed;
    if (rt.options().input_trace) {
        std::cerr << "input: window " << reason << " -> Caanoo button " << button
                  << " = " << (pressed ? 1 : 0) << " at frame " << rt.framesPresented() << "\n";
    }
}

static void setWindowAxisFlag(Runtime &rt, bool &slot, bool pressed, const char *name) {
    if (slot == pressed) return;
    slot = pressed;
    if (rt.options().input_trace) {
        std::cerr << "input: window " << name << " = " << (pressed ? 1 : 0)
                  << " at frame " << rt.framesPresented() << "\n";
    }
}

static std::vector<std::string> splitComma(const std::string &s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(',', start);
        std::string item = s.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
        if (!item.empty()) out.push_back(item);
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return out;
}

static void inputRestoreTerminal() {
    if (g_input.raw_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_input.saved_termios);
        g_input.raw_tty = false;
    }
    if (g_input.saved_stdin_flags >= 0) {
        fcntl(STDIN_FILENO, F_SETFL, g_input.saved_stdin_flags);
        g_input.saved_stdin_flags = -1;
    }
}

void resetHostInputState() {
    inputRestoreTerminal();
    for (int fd : g_input.js_fds) {
        if (fd >= 0) close(fd);
    }
    g_input = HostInputState{};
}

void reloadHostInputMappings(Runtime &rt) {
    parseKeyboardMap(rt.options().keyboard_map, rt);
    parseGamepadMap(rt.options().gamepad_map, rt);

    /* A live remap can change the target of a key or gamepad button that is
     * currently held.  Clear transient host input latches so the next physical
     * press/release is evaluated against the new table instead of leaving a
     * stale Caanoo button or axis stuck down.  Terminal/joystick fds and script
     * schedules are intentionally left intact; this is not a full input-device
     * reinitialization. */
    g_input.buttons.fill(false);
    g_input.axes.fill(0);
    g_input.keyboard_button_until.fill(0);
    g_input.keyboard_axes.fill(0);
    g_input.keyboard_axis_until.fill(0);
    g_input.window_buttons.fill(false);
    g_input.window_left = false;
    g_input.window_right = false;
    g_input.window_up = false;
    g_input.window_down = false;
    g_input.esc_state = 0;

    std::cerr << "input: live control mapping updated (keyboard="
              << g_input.keyboard_bindings.size() << ", gamepad="
              << g_input.gamepad_map.size() << ")\n";
}

static bool parseScriptClockToken(const std::string &tok, uint64_t &value, bool &by_poll) {
    by_poll = false;
    std::string n = tok;
    if (n.rfind("poll", 0) == 0) {
        by_poll = true;
        n = n.substr(4);
    } else if (!n.empty() && (n[0] == 'p' || n[0] == 'P')) {
        by_poll = true;
        n = n.substr(1);
    } else if (!n.empty() && (n[0] == 'f' || n[0] == 'F')) {
        n = n.substr(1);
    }
    if (n.empty()) return false;
    char *end = nullptr;
    value = std::strtoull(n.c_str(), &end, 0);
    return end && *end == 0;
}

static void parseScriptButton(const std::string &spec, Runtime &rt) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= spec.size()) {
        size_t pos = spec.find(':', start);
        parts.push_back(spec.substr(start, pos == std::string::npos ? std::string::npos : pos - start));
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    if (parts.size() < 2 || parts.size() > 3) {
        std::cerr << "input: ignoring malformed --script-button '" << spec << "' (expected frame:button[:hold])\n";
        return;
    }
    ScriptedButtonPress ev;
    if (!parseScriptClockToken(parts[0], ev.first_frame, ev.by_poll)) {
        std::cerr << "input: ignoring --script-button '" << spec << "' with invalid clock" << "\n";
        return;
    }
    ev.button = caanooButtonFromName(parts[1]);
    if (parts.size() == 3) ev.hold_frames = std::max<uint64_t>(1, std::strtoull(parts[2].c_str(), nullptr, 0));
    if (ev.button < 0 || ev.button >= 32) {
        std::cerr << "input: ignoring --script-button '" << spec << "' with unknown Caanoo button\n";
        return;
    }
    g_input.script_buttons.push_back(ev);
    if (rt.options().input_trace)
        std::cerr << "input: scripted Caanoo button " << ev.button << " from " << (ev.by_poll ? "poll " : "frame ") << ev.first_frame << " for " << ev.hold_frames << (ev.by_poll ? " poll(s)" : " frame(s)") << "\n";
}


static void parseScriptAxis(const std::string &spec, Runtime &rt) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= spec.size()) {
        size_t pos = spec.find(':', start);
        parts.push_back(spec.substr(start, pos == std::string::npos ? std::string::npos : pos - start));
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    if (parts.size() < 3 || parts.size() > 4) {
        std::cerr << "input: ignoring malformed --script-axis '" << spec << "' (expected frame:axis:value[:hold])\n";
        return;
    }
    ScriptedAxisMove ev;
    if (!parseScriptClockToken(parts[0], ev.first_frame, ev.by_poll)) {
        std::cerr << "input: ignoring --script-axis '" << spec << "' with invalid clock" << "\n";
        return;
    }
    ev.axis = std::atoi(parts[1].c_str());
    long v = std::strtol(parts[2].c_str(), nullptr, 0);
    if (v >= -1 && v <= 1) v *= 32767;
    ev.value = (int16_t)std::max<long>(-32767, std::min<long>(32767, v));
    if (parts.size() == 4) ev.hold_frames = std::max<uint64_t>(1, std::strtoull(parts[3].c_str(), nullptr, 0));
    if (ev.axis < 0 || ev.axis >= 8) {
        std::cerr << "input: ignoring --script-axis '" << spec << "' with invalid axis\n";
        return;
    }
    g_input.script_axes.push_back(ev);
    if (rt.options().input_trace)
        std::cerr << "input: scripted Caanoo axis " << ev.axis << " = " << ev.value
                  << " from " << (ev.by_poll ? "poll " : "frame ") << ev.first_frame << " for " << ev.hold_frames << (ev.by_poll ? " poll(s)" : " frame(s)") << "\n";
}


static void parseScriptTouch(const std::string &spec, Runtime &rt) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= spec.size()) {
        size_t pos = spec.find(':', start);
        parts.push_back(spec.substr(start, pos == std::string::npos ? std::string::npos : pos - start));
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    if (parts.size() < 3 || parts.size() > 4) {
        std::cerr << "input: ignoring malformed --script-touch '" << spec << "' (expected frame:x:y[:hold])\n";
        return;
    }
    ScriptedTouchPress ev;
    if (!parseScriptClockToken(parts[0], ev.first_frame, ev.by_poll)) {
        std::cerr << "input: ignoring --script-touch '" << spec << "' with invalid clock" << "\n";
        return;
    }
    ev.x = std::max(0, std::min(319, std::atoi(parts[1].c_str())));
    ev.y = std::max(0, std::min(239, std::atoi(parts[2].c_str())));
    if (parts.size() == 4) ev.hold_frames = std::max<uint64_t>(1, std::strtoull(parts[3].c_str(), nullptr, 0));
    g_input.script_touches.push_back(ev);
    if (rt.options().input_trace)
        std::cerr << "input: scripted touchscreen press at " << ev.x << "," << ev.y
                  << " from " << (ev.by_poll ? "poll " : "frame ") << ev.first_frame
                  << " for " << ev.hold_frames << (ev.by_poll ? " poll(s)" : " frame(s)") << "\n";
}

static void inputInit(Runtime &rt) {
    if (g_input.initialized) return;
    g_input.initialized = true;
    parseKeyboardMap(rt.options().keyboard_map, rt);
    parseGamepadMap(rt.options().gamepad_map, rt);
    for (const std::string &spec : rt.options().script_buttons) parseScriptButton(spec, rt);
    for (const std::string &spec : rt.options().script_axes) parseScriptAxis(spec, rt);
    for (const std::string &spec : rt.options().script_touches) parseScriptTouch(spec, rt);

    if (!rt.options().host_input) return;

    if (isatty(STDIN_FILENO)) {
        if (tcgetattr(STDIN_FILENO, &g_input.saved_termios) == 0) {
            termios raw = g_input.saved_termios;
            raw.c_lflag &= ~(ICANON | ECHO);
            raw.c_cc[VMIN] = 0;
            raw.c_cc[VTIME] = 0;
            if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
                g_input.raw_tty = true;
                std::atexit(inputRestoreTerminal);
            }
        }
    }
    g_input.saved_stdin_flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (g_input.saved_stdin_flags >= 0) fcntl(STDIN_FILENO, F_SETFL, g_input.saved_stdin_flags | O_NONBLOCK);

#if defined(__linux__)
    for (int i = 0; i < 8; ++i) {
        std::string path = "/dev/input/js" + std::to_string(i);
        int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd >= 0) {
            g_input.js_fds.push_back(fd);
            if (rt.options().input_trace) std::cerr << "input: opened " << path << "\n";
        }
    }
#endif
}


static void applyWindowKeyboardTarget(Runtime &rt, const KeyboardBinding &binding, bool pressed) {
    if (binding.kind == KeyboardTargetKind::Button) {
        setWindowButton(rt, binding.index, pressed, binding.label.c_str());
        return;
    }
    if (binding.index == 0) {
        if (binding.direction < 0) setWindowAxisFlag(rt, g_input.window_left, pressed, binding.label.c_str());
        else if (binding.direction > 0) setWindowAxisFlag(rt, g_input.window_right, pressed, binding.label.c_str());
    } else if (binding.index == 1) {
        if (binding.direction < 0) setWindowAxisFlag(rt, g_input.window_up, pressed, binding.label.c_str());
        else if (binding.direction > 0) setWindowAxisFlag(rt, g_input.window_down, pressed, binding.label.c_str());
    }
}

static bool keysymMatchesBinding(unsigned long keysym, const KeyboardBinding &binding) {
    if (keysym == binding.keysym) return true;
    char ch = asciiLowerFromKeysym(keysym);
    return ch && binding.keysym == (unsigned long)(unsigned char)ch;
}

static bool applyWindowKeyboardBindings(Runtime &rt, unsigned long keysym, bool pressed) {
    bool handled = false;
    for (const KeyboardBinding &binding : g_input.keyboard_bindings) {
        if (!keysymMatchesBinding(keysym, binding)) continue;
        applyWindowKeyboardTarget(rt, binding, pressed);
        handled = true;
    }
    return handled;
}

void hostWindowKeyEvent(Runtime &rt, unsigned long keysym, bool pressed) {
    inputInit(rt);
    if (!rt.options().host_input) return;

    // X11/Mesa and SDL2 visible-window input use real key press/release events.
    // The binding table is shared with the terminal keyboard path, but window
    // input can hold exact pressed/released state instead of frame-limited taps.
    if (applyWindowKeyboardBindings(rt, keysym, pressed)) return;
}

void hostWindowMouseMotion(Runtime &rt, int x, int y, uint8_t button_mask) {
    inputInit(rt);
    if (!rt.options().host_input) return;
    g_input.mouse_x = std::max(0, std::min(319, x));
    g_input.mouse_y = std::max(0, std::min(239, y));
    g_input.mouse_buttons = button_mask;
    g_input.mouse_seen = true;
    if (rt.options().input_trace) {
        std::cerr << "input: host touchscreen motion x=" << g_input.mouse_x
                  << " y=" << g_input.mouse_y
                  << " buttons=0x" << std::hex << (unsigned)g_input.mouse_buttons << std::dec << "\n";
    }
}

void hostWindowMouseButton(Runtime &rt, int x, int y, uint8_t button, bool pressed) {
    inputInit(rt);
    if (!rt.options().host_input) return;
    g_input.mouse_x = std::max(0, std::min(319, x));
    g_input.mouse_y = std::max(0, std::min(239, y));
    uint8_t bit = 0;
    if (button >= 1 && button <= 8) bit = (uint8_t)(1u << (button - 1));
    if (!bit) bit = 1;
    if (pressed) g_input.mouse_buttons |= bit;
    else g_input.mouse_buttons &= (uint8_t)~bit;
    g_input.mouse_seen = true;
    if (rt.options().input_trace) {
        std::cerr << "input: host touchscreen button " << (unsigned)(button ? button : 1)
                  << (pressed ? " down" : " up")
                  << " x=" << g_input.mouse_x << " y=" << g_input.mouse_y
                  << " buttons=0x" << std::hex << (unsigned)g_input.mouse_buttons << std::dec << "\n";
    }
}

uint8_t hostWindowMouseState(Runtime &rt, int *x, int *y) {
    inputInit(rt);
    hostPumpWindowInput(rt);
    if (x) *x = g_input.mouse_x;
    if (y) *y = g_input.mouse_y;
    return g_input.mouse_buttons;
}


static void keyboardHoldButton(Runtime &rt, int button) {
    if (button < 0 || button >= (int)g_input.keyboard_button_until.size()) return;
    g_input.keyboard_button_until[button] = rt.framesPresented() + std::max<uint64_t>(1, rt.options().keyboard_hold_frames);
    if (rt.options().input_trace) std::cerr << "input: keyboard -> Caanoo button " << button << " at frame " << rt.framesPresented() << "\n";
}

static void keyboardHoldAxis(Runtime &rt, int axis, int16_t value) {
    if (axis < 0 || axis >= (int)g_input.keyboard_axes.size()) return;
    g_input.keyboard_axes[axis] = value;
    g_input.keyboard_axis_until[axis] = rt.framesPresented() + std::max<uint64_t>(1, rt.options().keyboard_hold_frames);
    if (rt.options().input_trace) std::cerr << "input: keyboard -> Caanoo axis " << axis << " = " << value << " at frame " << rt.framesPresented() << "\n";
}

static void applyKeyboardHoldTarget(Runtime &rt, const KeyboardBinding &binding) {
    if (binding.kind == KeyboardTargetKind::Button) {
        keyboardHoldButton(rt, binding.index);
    } else {
        keyboardHoldAxis(rt, binding.index, binding.direction < 0 ? (int16_t)-32767 : (int16_t)32767);
    }
}

static bool applyKeyboardHoldBindings(Runtime &rt, unsigned long keysym) {
    bool handled = false;
    for (const KeyboardBinding &binding : g_input.keyboard_bindings) {
        if (!keysymMatchesBinding(keysym, binding)) continue;
        applyKeyboardHoldTarget(rt, binding);
        handled = true;
    }
    return handled;
}

static void handleKeyboardByte(Runtime &rt, unsigned char ch) {
    if (g_input.esc_state == 1) {
        if (ch == '[') { g_input.esc_state = 2; return; }
        applyKeyboardHoldBindings(rt, CKEY_ESCAPE);
        g_input.esc_state = 0;
    } else if (g_input.esc_state == 2) {
        if (ch == 'A') applyKeyboardHoldBindings(rt, CKEY_UP);
        else if (ch == 'B') applyKeyboardHoldBindings(rt, CKEY_DOWN);
        else if (ch == 'C') applyKeyboardHoldBindings(rt, CKEY_RIGHT);
        else if (ch == 'D') applyKeyboardHoldBindings(rt, CKEY_LEFT);
        g_input.esc_state = 0;
        return;
    }

    switch (ch) {
        case 27: g_input.esc_state = 1; return;
        case '\t': applyKeyboardHoldBindings(rt, CKEY_TAB); return;
        case '\b': case 127: applyKeyboardHoldBindings(rt, CKEY_BACKSPACE); return;
        case '\n': case '\r': applyKeyboardHoldBindings(rt, CKEY_RETURN); return;
        default: break;
    }

    unsigned long keysym = (unsigned long)(unsigned char)ch;
    if (ch >= 'A' && ch <= 'Z') keysym = (unsigned long)(unsigned char)(ch - 'A' + 'a');
    applyKeyboardHoldBindings(rt, keysym);
}


static void inputPump(Runtime &rt) {
    inputInit(rt);
    hostPumpWindowInput(rt);
    // Per-frame pump for GLES/event-driven titles (e.g. Propis) that drive their
    // loop through SDL_PollEvent: re-arm music here when a track has finished.
    pumpMusicFinished(rt);
    ++g_input.poll_counter;
    uint64_t frame = rt.framesPresented();
    for (size_t i = 0; i < g_input.keyboard_button_until.size(); ++i)
        if (g_input.keyboard_button_until[i] <= frame) g_input.keyboard_button_until[i] = 0;
    for (size_t i = 0; i < g_input.keyboard_axis_until.size(); ++i) {
        if (g_input.keyboard_axis_until[i] <= frame) {
            g_input.keyboard_axis_until[i] = 0;
            g_input.keyboard_axes[i] = 0;
        }
    }
    if (!rt.options().host_input) return;
    unsigned char buf[64];
    for (;;) {
        ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; ++i) handleKeyboardByte(rt, buf[i]);
    }
#if defined(__linux__)
    for (int fd : g_input.js_fds) {
        js_event ev{};
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            ev.type &= ~JS_EVENT_INIT;
            if (ev.type == JS_EVENT_BUTTON) {
                int host = ev.number;
                int dst = (host >= 0 && host < (int)g_input.gamepad_map.size()) ? g_input.gamepad_map[host] : -1;
                if (dst >= 0 && dst < 32) {
                    g_input.buttons[dst] = ev.value != 0;
                    if (rt.options().input_trace) std::cerr << "input: js button " << host << " -> Caanoo " << dst << " = " << (ev.value ? 1 : 0) << " at frame " << frame << "\n";
                }
            } else if (ev.type == JS_EVENT_AXIS) {
                if (ev.number < g_input.axes.size()) {
                    int v = ev.value;
                    if (v > -6000 && v < 6000) v = 0;
                    g_input.axes[ev.number] = (int16_t)v;
                }
            }
        }
    }
#endif
}

static bool scriptButtonActive(Runtime &rt, int button) {
    uint64_t frame = rt.framesPresented();
    bool active = false;
    bool active_by_poll = false;
    uint64_t active_tick = frame;
    for (auto &ev : g_input.script_buttons) {
        if (ev.button != button) continue;
        uint64_t tick = ev.by_poll ? g_input.poll_counter : frame;
        if (!ev.started && tick >= ev.first_frame) {
            ev.started = true;
            ev.actual_first_frame = tick;
            if (rt.options().input_trace)
                std::cerr << "input: script starts Caanoo button " << button << " at "
                          << (ev.by_poll ? "poll " : "frame ") << tick
                          << " frame=" << frame << "\n";
        }
        if (ev.started && tick < ev.actual_first_frame + ev.hold_frames) {
            active = true;
            active_by_poll = ev.by_poll;
            active_tick = tick;
            break;
        }
    }
    static std::array<uint64_t,32> last_logged_frame{};
    static std::array<uint64_t,32> last_logged_poll{};
    if (active && rt.options().input_trace && button >= 0 && button < 32) {
        uint64_t &slot = active_by_poll ? last_logged_poll[button] : last_logged_frame[button];
        if (slot != active_tick) {
            std::cerr << "input: script holds Caanoo button " << button << " at "
                      << (active_by_poll ? "poll " : "frame ") << active_tick
                      << " frame=" << frame << "\n";
            slot = active_tick;
        }
    }
    return active;
}

static bool caanooButtonDown(Runtime &rt, int button) {
    inputPump(rt);
    if (button < 0 || button >= 32) return false;
    if (rt.syntheticExitInputActive() && (button == 8 || button == 9)) return true;
    if (scriptButtonActive(rt, button)) return true;
    if (g_input.buttons[button]) return true;
    if (g_input.window_buttons[button]) return true;
    if (g_input.keyboard_button_until[button] > rt.framesPresented()) return true;
    return false;
}

static int16_t scriptedAxisValue(Runtime &rt, int axis) {
    uint64_t frame = rt.framesPresented();
    int32_t value = 0;
    bool active = false;
    bool active_by_poll = false;
    uint64_t active_tick = frame;
    for (auto &ev : g_input.script_axes) {
        if (ev.axis != axis) continue;
        uint64_t tick = ev.by_poll ? g_input.poll_counter : frame;
        if (!ev.started && tick >= ev.first_frame) {
            ev.started = true;
            ev.actual_first_frame = tick;
            if (rt.options().input_trace)
                std::cerr << "input: script starts Caanoo axis " << axis << " = " << ev.value
                          << " at " << (ev.by_poll ? "poll " : "frame ") << tick
                          << " frame=" << frame << "\n";
        }
        if (ev.started && tick < ev.actual_first_frame + ev.hold_frames) {
            value += ev.value;
            active = true;
            active_by_poll = ev.by_poll;
            active_tick = tick;
        }
    }
    if (!active) return 0;
    value = std::max<int32_t>(-32767, std::min<int32_t>(32767, value));
    static std::array<uint64_t,8> last_logged_frame{};
    static std::array<uint64_t,8> last_logged_poll{};
    if (rt.options().input_trace && axis >= 0 && axis < 8) {
        uint64_t &slot = active_by_poll ? last_logged_poll[axis] : last_logged_frame[axis];
        if (slot != active_tick) {
            std::cerr << "input: script holds Caanoo axis " << axis << " = " << value << " at "
                      << (active_by_poll ? "poll " : "frame ") << active_tick
                      << " frame=" << frame << "\n";
            slot = active_tick;
        }
    }
    return (int16_t)value;
}

static int16_t caanooAxisValue(Runtime &rt, int axis) {
    inputPump(rt);
    if (axis < 0 || axis >= (int)g_input.axes.size()) return 0;
    int16_t scripted = scriptedAxisValue(rt, axis);
    if (scripted) return scripted;
    int32_t v = 0;
    if (axis == 0) {
        if (g_input.window_left) v -= 32767;
        if (g_input.window_right) v += 32767;
    } else if (axis == 1) {
        if (g_input.window_up) v -= 32767;
        if (g_input.window_down) v += 32767;
    }
    if (v) return (int16_t)std::max<int32_t>(-32767, std::min<int32_t>(32767, v));
    if (g_input.keyboard_axis_until[axis] > rt.framesPresented()) return g_input.keyboard_axes[axis];
    return g_input.axes[axis];
}

static void writeGuestMouseButtonEvent(Runtime &rt, uint32_t event_addr, uint8_t type, uint8_t button, bool down, int x, int y) {
    if (!event_addr || !rt.mem().isMapped(event_addr, 64)) return;
    uint8_t ev[64]{};
    // SDL 1.2 mouse/touch events report coordinates in the active video
    // surface coordinate system for both press and release.  Some lower-level
    // firmware touchscreen APIs used raw 640x480 coordinates, but propagating
    // that convention through SDL_MOUSEBUTTONUP makes normal clicks look like
    // drags/release-outside gestures to menu code.
    uint16_t sx = (uint16_t)std::max(0, std::min(319, x));
    uint16_t sy = (uint16_t)std::max(0, std::min(239, y));
    ev[0] = type;           // SDL_MOUSEBUTTONDOWN/UP
    ev[1] = 0;              // which
    ev[2] = button ? button : 1;
    ev[3] = down ? 1 : 0;   // SDL_PRESSED/RELEASED
    std::memcpy(ev + 4, &sx, sizeof(sx));
    std::memcpy(ev + 6, &sy, sizeof(sy));
    std::memcpy(rt.mem().ptr(event_addr, 64), ev, sizeof(ev));
}

static bool scriptedTouchEvent(Runtime &rt, uint32_t event_addr) {
    if (!event_addr || !rt.mem().isMapped(event_addr, 64)) return false;
    uint64_t frame = rt.framesPresented();
    uint64_t poll = g_input.poll_counter;
    for (auto &ev : g_input.script_touches) {
        uint64_t tick = ev.by_poll ? poll : frame;
        if (!ev.down_sent && tick >= ev.first_frame) {
            ev.down_sent = true;
            ev.actual_first_frame = tick;
            hostWindowMouseButton(rt, ev.x, ev.y, 1, true);
            writeGuestMouseButtonEvent(rt, event_addr, 5, 1, true, ev.x, ev.y);
            if (rt.options().input_trace)
                std::cerr << "input: script touchscreen down at " << ev.x << "," << ev.y
                          << " on " << (ev.by_poll ? "poll " : "frame ") << tick << "\n";
            return true;
        }
        if (ev.down_sent && !ev.up_sent && tick >= ev.actual_first_frame + ev.hold_frames) {
            ev.up_sent = true;
            hostWindowMouseButton(rt, ev.x, ev.y, 1, false);
            writeGuestMouseButtonEvent(rt, event_addr, 6, 1, false, ev.x, ev.y);
            if (rt.options().input_trace)
                std::cerr << "input: script touchscreen up at " << ev.x << "," << ev.y
                          << " on " << (ev.by_poll ? "poll " : "frame ") << tick << "\n";
            return true;
        }
    }
    return false;
}


void registerMediaHostcalls(Runtime &rt) {
    for (auto name: {"SDL_Init","SDL_Quit","SDL_ShowCursor","SDL_Flip","SDL_Delay","SDL_PollEvent","SDL_JoystickUpdate","SDL_JoystickOpen","SDL_JoystickGetButton","SDL_JoystickGetAxis","SDL_OpenAudio","SDL_CloseAudio","SDL_PauseAudio","SDL_GetAudioStatus","SDL_CreateMutex","SDL_DestroyMutex","SDL_mutexP","SDL_mutexV","SDL_CreateCond","SDL_DestroyCond","SDL_CondSignal","SDL_CondBroadcast","SDL_CondWait","SDL_CondWaitTimeout","SDL_CreateThread","SDL_WaitThread","SDL_ThreadID","SDL_GetError","SDL_FreeRW","SDL_FBVideoStart","SDL_FBVideoStop","SDL_FBVideoUpdate","SDL_FBVideoMemoryUpdate","SDL_FBVideoPriority","SDL_FBDeviceEnable","SDL_FBLayerAlphaBLD","SDL_FBLayerTPColor","SDL_FBRGBControl"}) rt.registerHostcall(name, [](Runtime&){ return 0u; });
    rt.registerHostcall("SDL_Quit", [](Runtime&){ stopSdl12Audio(); g_sw_video.close(); g_current_video_format = 0; return 0u; });
    rt.registerHostcall("SDL_WM_SetCaption", [](Runtime&r){
        std::string title = r.r(0) ? r.mem().readCString(r.r(0), 4096) : std::string();
        g_sw_video.setTitle(title);
        return 0u;
    });
    rt.registerHostcall("SDL_GetMouseState", [](Runtime&r){
        int x = 0, y = 0;
        uint8_t buttons = hostWindowMouseState(r, &x, &y);
        if (r.r(0) && r.mem().isMapped(r.r(0), 4)) r.mem().write32(r.r(0), (uint32_t)x);
        if (r.r(1) && r.mem().isMapped(r.r(1), 4)) r.mem().write32(r.r(1), (uint32_t)y);
        return (uint32_t)buttons;
    });
    rt.registerHostcall("SDL_NumJoysticks", [](Runtime&r){ (void)r; inputPump(r); return 1u; });
    rt.registerHostcall("SDL_JoystickOpen", [](Runtime&r){ uint32_t p=r.mem().alloc(128,4,"SDL_Joystick"); std::memset(r.mem().ptr(p,128),0,128); return p; });
    rt.registerHostcall("SDL_JoystickClose", [](Runtime&r){ (void)r; return 0u; });
    rt.registerHostcall("SDL_GetKeyState", [](Runtime&r){
        static uint32_t key_state = 0;
        constexpr uint32_t key_count = 512;
        if (!key_state) key_state = r.mem().alloc(key_count, 4, "SDL_GetKeyState");
        std::memset(r.mem().ptr(key_state, key_count), 0, key_count);
        inputPump(r);
        auto set_key = [&](uint32_t key, bool down) { if (down && key < key_count) r.mem().write8(key_state + key, 1); };
        set_key(273, caanooAxisValue(r, 1) < -6000); // SDLK_UP
        set_key(274, caanooAxisValue(r, 1) >  6000); // SDLK_DOWN
        set_key(275, caanooAxisValue(r, 0) >  6000); // SDLK_RIGHT
        set_key(276, caanooAxisValue(r, 0) < -6000); // SDLK_LEFT
        set_key(13,  caanooButtonDown(r, 10));        // SDLK_RETURN / START
        set_key(32,  caanooButtonDown(r, 10));        // SDLK_SPACE / START
        set_key(27,  caanooButtonDown(r, 8) && caanooButtonDown(r, 9));
        set_key((uint32_t)'z', caanooButtonDown(r, 8));
        set_key((uint32_t)'x', caanooButtonDown(r, 9));
        set_key((uint32_t)'c', caanooButtonDown(r, 0));
        set_key((uint32_t)'v', caanooButtonDown(r, 1));
        if (r.r(0) && r.mem().isMapped(r.r(0), 4)) r.mem().write32(r.r(0), key_count);
        return key_state;
    });
    rt.registerHostcall("SDL_JoystickGetButton", [](Runtime&r){
        int b = (int)r.r(1);
        uint32_t v = caanooButtonDown(r, b) ? 1u : 0u;
        if (r.options().input_trace) std::cerr << "input: SDL_JoystickGetButton " << b << " -> " << v << " frame=" << r.framesPresented() << " poll=" << g_input.poll_counter << "\n";
        return v;
    });
    rt.registerHostcall("SDL_JoystickGetAxis", [](Runtime&r){
        return (uint32_t)(int32_t)caanooAxisValue(r, (int)r.r(1));
    });
    rt.registerHostcall("SDL_JoystickUpdate", [](Runtime&r){ inputPump(r); return 0u; });
    rt.registerHostcall("SDL_ThreadID", [](Runtime&){ return sdlThreadIdMain(); });
    rt.registerHostcall("SDL_CreateMutex", [](Runtime&r){ return r.allocHandle(new SdlCompatMutex{}, "SDL_mutex"); });
    rt.registerHostcall("SDL_DestroyMutex", [](Runtime&r){ if (auto *m=(SdlCompatMutex*)r.handle(r.r(0),"SDL_mutex")) delete m; r.releaseHandle(r.r(0)); return 0u; });
    rt.registerHostcall("SDL_mutexP", [](Runtime&r){ if (auto *m=(SdlCompatMutex*)r.handle(r.r(0),"SDL_mutex")) { uint32_t tid=sdlThreadIdMain(); if (m->owner==tid) ++m->depth; else { m->owner=tid; m->depth=1; } } return 0u; });
    rt.registerHostcall("SDL_mutexV", [](Runtime&r){ if (auto *m=(SdlCompatMutex*)r.handle(r.r(0),"SDL_mutex")) { if (m->depth && --m->depth==0) m->owner=0; } return 0u; });
    rt.registerHostcall("SDL_CreateCond", [](Runtime&r){ return r.allocHandle(new SdlCompatCond{}, "SDL_cond"); });
    rt.registerHostcall("SDL_DestroyCond", [](Runtime&r){ if (auto *c=(SdlCompatCond*)r.handle(r.r(0),"SDL_cond")) delete c; r.releaseHandle(r.r(0)); return 0u; });
    rt.registerHostcall("SDL_CondSignal", [](Runtime&){ return 0u; });
    rt.registerHostcall("SDL_CondBroadcast", [](Runtime&){ return 0u; });
    rt.registerHostcall("SDL_CondWait", [](Runtime&r){ r.delayMilliseconds(1); return 0u; });
    rt.registerHostcall("SDL_CondWaitTimeout", [](Runtime&r){ uint32_t ms=r.r(2); r.delayMilliseconds(ms ? std::min<uint32_t>(ms, 10) : 1); return 1u; });
    rt.registerHostcall("SDL_CreateThread", [](Runtime&r){ auto *t=new SdlCompatThread{}; t->id=g_next_sdl_thread_id++; t->fn=r.r(0); t->data=r.r(1); t->name=0; uint32_t h=r.allocHandle(t,"SDL_thread"); if (r.options().trace_hostcalls) std::cerr << "sdl-thread: stub create fn=0x" << std::hex << t->fn << " data=0x" << t->data << " -> id=" << std::dec << t->id << " handle=0x" << std::hex << h << std::dec << "\n"; return h; });
    rt.registerHostcall("SDL_WaitThread", [](Runtime&r){ if (r.r(1) && r.mem().isMapped(r.r(1),4)) r.mem().write32(r.r(1), 0); if (auto *t=(SdlCompatThread*)r.handle(r.r(0),"SDL_thread")) delete t; r.releaseHandle(r.r(0)); return 0u; });
    rt.registerHostcall("SDL_OpenAudio", [](Runtime&r){
        uint32_t wantp = r.r(0);
        uint32_t gotp = r.r(1);
        if (!wantp || !r.mem().isMapped(wantp, 24)) return (uint32_t)-1;
        int freq = (int32_t)r.mem().read32(wantp + 0);
        uint16_t fmt = r.mem().read16(wantp + 4);
        uint8_t channels = r.mem().read8(wantp + 6);
        uint16_t samples = r.mem().read16(wantp + 8);
        uint32_t callback = r.mem().read32(wantp + 16);
        uint32_t userdata = r.mem().read32(wantp + 20);
        if (freq <= 0) freq = 22050;
        if (!channels) channels = 2;
        if (!samples) samples = 512;
        if (!fmt) fmt = 0x8010;
        g_audio.rate = freq;
        g_audio.channels = channels;
        g_audio.guest_audio_format = fmt;
        g_audio.guest_audio_channels = channels;
        g_audio.guest_audio_samples = samples;
        g_audio.guest_audio_callback = callback;
        g_audio.guest_audio_userdata = userdata;
        g_audio.guest_audio_buffer_bytes = (uint32_t)samples * (uint32_t)std::max<unsigned>(1, channels) * bytesPerGuestAudioSample(fmt);
        if (!g_audio.guest_audio_buffer_bytes) g_audio.guest_audio_buffer_bytes = 4096;
        if (g_audio.guest_audio_buffer) r.mem().freeBlock(g_audio.guest_audio_buffer);
        g_audio.guest_audio_buffer = r.mem().alloc(g_audio.guest_audio_buffer_bytes, 4, "SDL_OpenAudio callback buffer");
        {
            std::lock_guard<std::mutex> lock(g_audio.live_mutex);
            g_audio.guest_stream_queue.clear();
            g_audio.guest_stream_pos = 0;
        }
        g_audio.guest_audio_opened = callback != 0;
        g_audio.guest_audio_paused = true;
        initSdl12Audio(r, freq, channels, samples);
        if (gotp && r.mem().isMapped(gotp, 24)) {
            r.mem().write32(gotp + 0, (uint32_t)freq);
            r.mem().write16(gotp + 4, fmt);
            r.mem().write8(gotp + 6, channels);
            r.mem().write8(gotp + 7, 0);
            r.mem().write16(gotp + 8, samples);
            r.mem().write16(gotp + 10, 0);
            r.mem().write32(gotp + 12, g_audio.guest_audio_buffer_bytes);
            r.mem().write32(gotp + 16, callback);
            r.mem().write32(gotp + 20, userdata);
        }
        std::cerr << "audio: SDL_OpenAudio freq=" << freq << " format=0x" << std::hex << fmt << std::dec
                  << " channels=" << (int)channels << " samples=" << samples
                  << " callback=0x" << std::hex << callback << std::dec << "\n";
        return 0u;
    });
    rt.registerHostcall("SDL_CloseAudio", [](Runtime&){ stopSdl12Audio(); return 0u; });
    rt.registerHostcall("SDL_PauseAudio", [](Runtime&r){
        g_audio.guest_audio_paused = r.r(0) != 0;
        if (g_audio.sdl.opened && g_audio.sdl.SDL_PauseAudio) g_audio.sdl.SDL_PauseAudio((int)r.r(0));
        return 0u;
    });
    rt.registerHostcall("SDL_GetAudioStatus", [](Runtime&){ return (g_audio.sdl.opened || g_audio.guest_audio_opened) ? 1u : 0u; });
    rt.registerHostcall("SDL_MixAudio", [](Runtime&r){
        uint32_t dst = r.r(0), src = r.r(1), len = r.r(2);
        int volume = std::max(0, std::min(128, (int)r.r(3)));
        if (!dst || !src || !len || !r.mem().isMapped(dst, len) || !r.mem().isMapped(src, len)) return 0u;
        uint8_t *dp = r.mem().ptr(dst, len);
        const uint8_t *sp = r.mem().ptr(src, len);
        if (bytesPerGuestAudioSample(g_audio.guest_audio_format) == 2) {
            size_t n = len / 2u;
            for (size_t i = 0; i < n; ++i) {
                int16_t d = (int16_t)(dp[i*2] | (dp[i*2+1] << 8));
                int16_t sv = (int16_t)(sp[i*2] | (sp[i*2+1] << 8));
                int mixed = (int)d + (int)std::lrint((double)sv * ((double)volume / 128.0));
                int16_t out = (int16_t)std::max(-32768, std::min(32767, mixed));
                dp[i*2] = (uint8_t)(out & 0xff);
                dp[i*2+1] = (uint8_t)(((uint16_t)out >> 8) & 0xff);
            }
        } else {
            for (uint32_t i = 0; i < len; ++i) {
                int d = (int)dp[i] - 128;
                int sv = (int)sp[i] - 128;
                int mixed = d + (sv * volume) / 128;
                dp[i] = (uint8_t)std::max(0, std::min(255, mixed + 128));
            }
        }
        return 0u;
    });
    rt.registerHostcall("SDL_Delay", [](Runtime&r){ r.delayMilliseconds(r.r(0)); return 0u; });
    rt.registerHostcall("SDL_Flip", [](Runtime&r){
        pumpGuestAudioCallback(r);
        pumpMusicFinished(r);
        g_sw_video.present(r, r.r(0));
        r.presentFrame();
        return 0u;
    });
    rt.registerHostcall("SDL_UpdateRect", [](Runtime&r){
        pumpGuestAudioCallback(r);
        g_sw_video.present(r, r.r(0));
        r.presentFrame();
        return 0u;
    });
    rt.registerHostcall("SDL_UpdateRects", [](Runtime&r){
        pumpGuestAudioCallback(r);
        g_sw_video.present(r, r.r(0));
        r.presentFrame();
        return 0u;
    });
    rt.registerHostcall("SDL_PumpEvents", [](Runtime&r){ g_sw_video.pump(r); inputPump(r); return 0u; });
    rt.registerHostcall("SDL_PollEvent", [](Runtime&r){
        g_sw_video.pump(r);
        if (hostPollWindowSdl12Event(r, r.r(0))) return 1u;
        inputPump(r);
        if (scriptedTouchEvent(r, r.r(0))) return 1u;
        /* Match SDL 1.2 polling semantics: when the event queue is empty,
         * SDL_PollEvent() returns 0 and the guest leaves its event-drain loop.
         * A previous legacy OS_CreateWindow workaround returned a synthetic
         * SDL_ACTIVEEVENT forever while idle.  Titles such as Propis use the
         * standard `while (SDL_PollEvent(&ev)) { ... }` shape; an infinite
         * idle event stream traps the game inside input processing so rendering
         * advances only after a real mouse/touch event briefly forces a zero
         * return.  Window liveness is handled by Runtime::presentFrame() and
         * delay/event pumps instead of fake guest events. */
        return 0u;
    });
    rt.registerHostcall("SDL_GetTicks", [](Runtime&r){ return r.millisecondsSinceStart(); });
    rt.registerHostcall("SDL_SetVideoMode", [](Runtime&r){
        int w = (int)r.r(0), h = (int)r.r(1);
        int depth = (int)r.r(2);
        SurfaceFormatSpec fmt = default_surface_format(depth > 0 ? depth : 16);
        uint32_t surface = make_surface_with_format(r, w, h, fmt);
        g_current_video_format = r.mem().read32(surface + 4);
        std::cerr << "video: SDL_SetVideoMode " << w << "x" << h << "x" << fmt.bits
                  << " pitch=" << r.mem().read16(surface + 16) << " surface=0x"
                  << std::hex << surface << std::dec << "\n";
        // Return a guest SDL surface immediately.  In GLES mode, defer opening
        // the SDL2 software presenter until SDL_Flip()/SDL_UpdateRect() so GLES
        // titles that call SDL_SetVideoMode() during setup do not get a bogus
        // extra software window.  In software mode the ELF policy has already
        // suppressed the GLES backend, so opening the window here gives Qt users
        // immediate visible output while the title performs long asset loads.
        if (r.options().video_output == "software") g_sw_video.present(r, surface);
        return surface;
    });
    rt.registerHostcall("SDL_FreeSurface", [](Runtime&r){ free_surface(r, r.r(0)); return 0u; });
    rt.registerHostcall("SDL_LockSurface", [](Runtime&r){
        uint32_t surf = r.r(0);
        if (!surf || !r.mem().isMapped(surf, 64)) return (uint32_t)-1;
        uint32_t pixels = r.mem().read32(surf + 20);
        int h = (int32_t)r.mem().read32(surf + 12);
        uint16_t pitch = r.mem().read16(surf + 16);
        if (!pixels || h <= 0 || !pitch) return (uint32_t)-1;
        uint32_t need = (uint32_t)std::max(0, h - 1) * pitch + pitch;
        if (!r.mem().isMapped(pixels, need)) return (uint32_t)-1;
        /* SDL 1.2's software surfaces expose pixels directly.  Locking is a
         * success-only bookkeeping operation for this in-memory framebuffer,
         * but guest code can legally inspect surface->locked; keep that field
         * coherent instead of falling through to the generic unimplemented
         * hostcall logger.  SDL_Surface::locked is at offset 44 on the 32-bit
         * SDL 1.2 ABI used by Caanoo. */
        uint32_t locked = r.mem().read32(surf + 44);
        if (locked != 0xffffffffu) r.mem().write32(surf + 44, locked + 1u);
        return 0u;
    });
    rt.registerHostcall("SDL_UnlockSurface", [](Runtime&r){
        uint32_t surf = r.r(0);
        if (!surf || !r.mem().isMapped(surf, 64)) return 0u;
        uint32_t locked = r.mem().read32(surf + 44);
        if (locked) r.mem().write32(surf + 44, locked - 1u);
        return 0u;
    });
    rt.registerHostcall("SDL_CreateRGBSurface", [](Runtime&r){
        int w = (int32_t)r.r(1);
        int h = (int32_t)r.r(2);
        int depth = (int32_t)r.r(3);
        uint32_t rmask = r.stackArg(0);
        uint32_t gmask = r.stackArg(1);
        uint32_t bmask = r.stackArg(2);
        uint32_t amask = r.stackArg(3);
        return make_surface_with_format(r, w, h, default_surface_format(depth, rmask, gmask, bmask, amask));
    });
    rt.registerHostcall("SDL_FillRect", [](Runtime&r){ return fill_surface(r, r.r(0), r.r(1), r.r(2)); });
    rt.registerHostcall("SDL_MapRGB", [](Runtime&r){ return map_rgb(r, r.r(0), (uint8_t)r.r(1), (uint8_t)r.r(2), (uint8_t)r.r(3)); });
    rt.registerHostcall("SDL_DisplayFormat", [](Runtime&r){
        if (g_current_video_format && r.mem().isMapped(g_current_video_format, 40)) {
            SurfaceFormatSpec fmt;
            fmt.bits = r.mem().read8(g_current_video_format + 4);
            fmt.bytes = r.mem().read8(g_current_video_format + 5);
            fmt.indexed = fmt.bits <= 8;
            fmt.rloss = r.mem().read8(g_current_video_format + 6);
            fmt.gloss = r.mem().read8(g_current_video_format + 7);
            fmt.bloss = r.mem().read8(g_current_video_format + 8);
            fmt.aloss = r.mem().read8(g_current_video_format + 9);
            fmt.rshift = r.mem().read8(g_current_video_format + 10);
            fmt.gshift = r.mem().read8(g_current_video_format + 11);
            fmt.bshift = r.mem().read8(g_current_video_format + 12);
            fmt.ashift = r.mem().read8(g_current_video_format + 13);
            fmt.rmask = r.mem().read32(g_current_video_format + 16);
            fmt.gmask = r.mem().read32(g_current_video_format + 20);
            fmt.bmask = r.mem().read32(g_current_video_format + 24);
            fmt.amask = r.mem().read32(g_current_video_format + 28);
            uint32_t s = convert_surface_to_format(r, r.r(0), fmt);
            return s ? s : r.r(0);
        }
        uint32_t s = clone_surface(r, r.r(0)); return s ? s : r.r(0);
    });
    rt.registerHostcall("SDL_DisplayFormatAlpha", [](Runtime&r){ uint32_t s = convert_surface_to_format(r, r.r(0), default_surface_format(32)); return s ? s : r.r(0); });
    rt.registerHostcall("SDL_SetColors", [](Runtime&r){ return set_surface_palette(r, r.r(0), r.r(1), (int32_t)r.r(2), (int32_t)r.r(3)); });
    rt.registerHostcall("SDL_SetPalette", [](Runtime&r){ return set_surface_palette(r, r.r(0), r.r(2), (int32_t)r.r(3), (int32_t)r.stackArg(0)); });
    rt.registerHostcall("SDL_SetColorKey", [](Runtime&r){
        uint32_t surf = r.r(0);
        if (!surf || !r.mem().isMapped(surf, 8)) return (uint32_t)-1;
        uint32_t flags = r.r(1);
        uint32_t color = r.r(2);
        uint32_t fmt = r.mem().read32(surf + 4);
        uint32_t sflags = r.mem().read32(surf + 0);
        if (flags) sflags |= 0x00001000u; else sflags &= ~0x00001000u;
        r.mem().write32(surf + 0, sflags);
        if (fmt && r.mem().isMapped(fmt, 36)) r.mem().write32(fmt + 32, color);
        return 0u;
    });
    rt.registerHostcall("SDL_SetAlpha", [](Runtime&r){
        uint32_t surf = r.r(0);
        if (!surf || !r.mem().isMapped(surf, 8)) return (uint32_t)-1;
        uint32_t fmt = r.mem().read32(surf + 4);
        uint32_t sflags = r.mem().read32(surf + 0);
        uint32_t flags = r.r(1);
        if (flags) sflags |= flags; else sflags &= ~0x00010000u;
        r.mem().write32(surf + 0, sflags);
        if (fmt && r.mem().isMapped(fmt + 36, 1)) r.mem().write8(fmt + 36, (uint8_t)r.r(2));
        return 0u;
    });
    rt.registerHostcall("SDL_UpperBlit", [](Runtime&r){ return upper_blit(r, r.r(0), r.r(1), r.r(2), r.r(3)); });
    rt.registerHostcall("SDL_LowerBlit", [](Runtime&r){ return upper_blit(r, r.r(0), r.r(1), r.r(2), r.r(3)); });
    rt.registerHostcall("SDL_RWFromFile", [](Runtime&r){ std::string p=r.hostPathFromArm(r.r(0)), m=r.mem().readCString(r.r(1)); if (shouldHidePathForOfflineNetwork(r,p)) { errno=ENOENT; return 0u; } r.noteHostPathAccessed(p); FILE*f=std::fopen(p.c_str(),m.c_str()); return f?r.allocHandle(f,"FILE"):0; });
    rt.registerHostcall("SDL_LoadWAV_RW", [](Runtime&r){
        uint32_t src = r.r(0);
        uint32_t freesrc = r.r(1);
        uint32_t specp = r.r(2);
        uint32_t bufpp = r.r(3);
        uint32_t lenp = r.stackArg(0);
        HostAudioClip clip;
        if (!decodeWaveFromRwops(r, src, "SDL_LoadWAV_RW", clip)) {
            if (bufpp && r.mem().isMapped(bufpp, 4)) r.mem().write32(bufpp, 0);
            if (lenp && r.mem().isMapped(lenp, 4)) r.mem().write32(lenp, 0);
            std::cerr << "audio: SDL_LoadWAV_RW could not decode source 0x" << std::hex << src << std::dec << "\n";
            if (freesrc && src && r.mem().isMapped(src, 32)) r.mem().freeBlock(src);
            return 0u;
        }
        size_t bytes = clip.samples.size() * sizeof(int16_t);
        uint32_t audio = r.mem().alloc(std::max<size_t>(1, bytes), 4, "SDL_LoadWAV_RW audio");
        if (bytes) r.mem().writeBlock(audio, clip.samples.data(), bytes);
        if (specp && r.mem().isMapped(specp, 24)) {
            r.mem().write32(specp + 0, clip.rate ? clip.rate : 22050);
            r.mem().write16(specp + 4, 0x8010); // AUDIO_S16LSB
            r.mem().write8(specp + 6, (uint8_t)(clip.channels ? clip.channels : 2));
            r.mem().write8(specp + 7, 0);
            r.mem().write16(specp + 8, 512);
            r.mem().write16(specp + 10, 0);
            r.mem().write32(specp + 12, (uint32_t)std::min<size_t>(bytes, UINT32_MAX));
            r.mem().write32(specp + 16, 0);
            r.mem().write32(specp + 20, 0);
        }
        if (bufpp && r.mem().isMapped(bufpp, 4)) r.mem().write32(bufpp, audio);
        if (lenp && r.mem().isMapped(lenp, 4)) r.mem().write32(lenp, (uint32_t)std::min<size_t>(bytes, UINT32_MAX));
        if (freesrc && src && r.mem().isMapped(src, 32)) r.mem().freeBlock(src);
        return specp;
    });
    rt.registerHostcall("SDL_FreeWAV", [](Runtime&r){
        uint32_t p = r.r(0);
        if (p) r.mem().freeBlock(p);
        return 0u;
    });
    rt.registerHostcall("SDL_BuildAudioCVT", [](Runtime&r){
        uint32_t cvt = r.r(0);
        uint16_t src_format = (uint16_t)r.r(1);
        uint8_t src_channels = (uint8_t)r.r(2);
        int src_rate = (int32_t)r.r(3);
        uint16_t dst_format = (uint16_t)r.stackArg(0);
        uint8_t dst_channels = (uint8_t)r.stackArg(1);
        int dst_rate = (int32_t)r.stackArg(2);
        bool needed = src_format != dst_format || src_channels != dst_channels || src_rate != dst_rate;
        // Current SDL 1.2 compatibility audio is normalized to S16LE before this
        // path, so expose a valid no-op converter instead of letting games see
        // an unimplemented import.
        if (cvt && r.mem().isMapped(cvt, 84)) {
            r.mem().write32(cvt + 0, 0); // needed
            r.mem().write16(cvt + 4, src_format);
            r.mem().write16(cvt + 6, dst_format);
            double one = 1.0; uint64_t raw; std::memcpy(&raw, &one, sizeof(raw));
            r.mem().write32(cvt + 8, (uint32_t)raw);
            r.mem().write32(cvt + 12, (uint32_t)(raw >> 32));
            r.mem().write32(cvt + 24, r.mem().read32(cvt + 20)); // len_cvt = len when caller already filled len
            r.mem().write32(cvt + 28, 1); // len_mult
            r.mem().write32(cvt + 32, (uint32_t)raw);
            r.mem().write32(cvt + 36, (uint32_t)(raw >> 32));
            r.mem().write32(cvt + 80, 0); // filter_index
        }
        return needed ? 0u : 0u;
    });
    rt.registerHostcall("SDL_ConvertAudio", [](Runtime&r){
        uint32_t cvt = r.r(0);
        if (cvt && r.mem().isMapped(cvt, 28)) {
            uint32_t len = r.mem().read32(cvt + 20);
            r.mem().write32(cvt + 24, len);
        }
        return 0u;
    });
    rt.registerHostcall("SDL_LockAudio", [](Runtime&){ return 0u; });
    rt.registerHostcall("SDL_UnlockAudio", [](Runtime&){ return 0u; });

    // SDL 1.2 exposes SDL_RWops as a guest-side struct containing callback
    // function pointers.  Several non-GLES titles, including Deicide 3, call
    // SDL_RWFromMem() and then invoke rw->read/rw->seek directly.  Returning the
    // raw buffer pointer happens to work for SDL_image-only callers, but it
    // crashes as soon as a game dereferences the callback slots.
    rt.registerHostcall("__caanoo_sdl_rw_seek", [](Runtime&r){
        uint32_t ctx = r.r(0);
        if (!ctx || !r.mem().isMapped(ctx, 32)) return 0xffffffffu;
        uint32_t base = r.mem().read32(ctx + 20);
        uint32_t here = r.mem().read32(ctx + 24);
        uint32_t stop = r.mem().read32(ctx + 28);
        if (stop < base || here < base || here > stop) return 0xffffffffu;
        int32_t off = (int32_t)r.r(1);
        uint32_t origin = base;
        switch ((int32_t)r.r(2)) {
            case 0: origin = base; break;      // RW_SEEK_SET
            case 1: origin = here; break;      // RW_SEEK_CUR
            case 2: origin = stop; break;      // RW_SEEK_END
            default: return 0xffffffffu;
        }
        int64_t next = (int64_t)origin + (int64_t)off;
        if (next < (int64_t)base) next = base;
        if (next > (int64_t)stop) next = stop;
        r.mem().write32(ctx + 24, (uint32_t)next);
        return (uint32_t)((uint32_t)next - base);
    });
    rt.registerHostcall("__caanoo_sdl_rw_read", [](Runtime&r){
        uint32_t ctx = r.r(0);
        uint32_t dst = r.r(1);
        uint32_t size = r.r(2);
        uint32_t maxnum = r.r(3);
        if (!ctx || !r.mem().isMapped(ctx, 32) || !size || !maxnum) return 0u;
        uint32_t here = r.mem().read32(ctx + 24);
        uint32_t stop = r.mem().read32(ctx + 28);
        if (stop < here) return 0u;
        uint64_t want64 = (uint64_t)size * (uint64_t)maxnum;
        uint32_t avail = stop - here;
        uint32_t bytes = (uint32_t)std::min<uint64_t>(want64, avail);
        bytes -= bytes % size;
        if (bytes && dst && r.mem().isMapped(here, bytes) && r.mem().isMapped(dst, bytes)) {
            std::vector<uint8_t> tmp(bytes);
            r.mem().readBlock(here, tmp.data(), bytes);
            r.mem().writeBlock(dst, tmp.data(), bytes);
            r.mem().write32(ctx + 24, here + bytes);
        }
        return bytes / size;
    });
    rt.registerHostcall("__caanoo_sdl_rw_write", [](Runtime&r){
        uint32_t ctx = r.r(0);
        uint32_t src = r.r(1);
        uint32_t size = r.r(2);
        uint32_t num = r.r(3);
        if (!ctx || !r.mem().isMapped(ctx, 32) || !size || !num) return 0u;
        uint32_t here = r.mem().read32(ctx + 24);
        uint32_t stop = r.mem().read32(ctx + 28);
        if (stop < here) return 0u;
        uint64_t want64 = (uint64_t)size * (uint64_t)num;
        uint32_t avail = stop - here;
        uint32_t bytes = (uint32_t)std::min<uint64_t>(want64, avail);
        bytes -= bytes % size;
        if (bytes && src && r.mem().isMapped(src, bytes) && r.mem().isMapped(here, bytes)) {
            std::vector<uint8_t> tmp(bytes);
            r.mem().readBlock(src, tmp.data(), bytes);
            r.mem().writeBlock(here, tmp.data(), bytes);
            r.mem().write32(ctx + 24, here + bytes);
        }
        return bytes / size;
    });
    rt.registerHostcall("__caanoo_sdl_rw_close", [](Runtime&r){
        uint32_t ctx = r.r(0);
        if (ctx && r.mem().isMapped(ctx, 32)) r.mem().freeBlock(ctx);
        return 0u;
    });
    const uint32_t rw_seek = rt.resolveFunction("__caanoo_sdl_rw_seek");
    const uint32_t rw_read = rt.resolveFunction("__caanoo_sdl_rw_read");
    const uint32_t rw_write = rt.resolveFunction("__caanoo_sdl_rw_write");
    const uint32_t rw_close = rt.resolveFunction("__caanoo_sdl_rw_close");
    rt.registerHostcall("SDL_RWFromMem", [rw_seek,rw_read,rw_write,rw_close](Runtime&r){
        uint32_t base = r.r(0);
        uint32_t size = r.r(1);
        if (!base || !size || !r.mem().isMapped(base, size)) return 0u;
        uint32_t ctx = r.mem().alloc(32, 4, "SDL_RWops(mem)");
        r.mem().write32(ctx + 0, rw_seek);
        r.mem().write32(ctx + 4, rw_read);
        r.mem().write32(ctx + 8, rw_write);
        r.mem().write32(ctx + 12, rw_close);
        r.mem().write32(ctx + 16, 4); // SDL_RWOPS_MEMORY in SDL 1.2
        r.mem().write32(ctx + 20, base);
        r.mem().write32(ctx + 24, base);
        r.mem().write32(ctx + 28, base + size);
        return ctx;
    });
    rt.registerHostcall("IMG_Load", [](Runtime&r){
        std::string path = r.hostPathFromArm(r.r(0));
        std::vector<uint8_t> bytes;
        if (readWholeFile(path, bytes)) {
            if (bytesStartWithPng(bytes.data(), bytes.size())) {
                return make_png_surface_from_bytes(r, bytes.data(), bytes.size(), path);
            }
            if (uint32_t packed = makePackedTextureSurface(r, path)) return packed;
            // Some Caanoo titles ask SDL_image to probe non-image package/index
            // files during resource setup.  Returning an empty surface preserves
            // the old permissive behavior without logging a PNG decode error for
            // data that was never a PNG.
            if (r.options().trace_hostcalls) {
                std::cerr << "image: IMG_Load non-PNG source " << path << "; returning blank fallback\n";
            }
            return make_surface(r, 256, 256);
        }
        if (uint32_t packed = makePackedTextureSurface(r, path)) return packed;
        std::cerr << "image: IMG_Load failed for " << path << "; returning blank fallback\n";
        return make_surface(r, 256, 256);
    });
    rt.registerHostcall("IMG_Load_RW", [](Runtime&r){
        uint32_t src = r.r(0);
        if (FILE *f = (FILE*)r.handle(src, "FILE")) {
            long pos = std::ftell(f);
            std::fseek(f, 0, SEEK_END);
            long end = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            std::vector<uint8_t> bytes;
            if (end > 0 && end <= 32L * 1024L * 1024L) {
                bytes.resize((size_t)end);
                size_t got = std::fread(bytes.data(), 1, bytes.size(), f);
                bytes.resize(got);
            }
            if (pos >= 0) std::fseek(f, pos, SEEK_SET);
            if (!bytes.empty()) {
                if (bytesStartWithPng(bytes.data(), bytes.size())) {
                    return make_png_surface_from_bytes(r, bytes.data(), bytes.size(), "SDL_RWFromFile/PNG");
                }
                if (r.options().trace_hostcalls) {
                    std::cerr << "image: IMG_Load_RW non-PNG FILE source; returning blank fallback\n";
                }
                return make_surface(r, 256, 256);
            }
        }
        if (src && r.mem().isMapped(src, 32)) {
            uint32_t base = r.mem().read32(src + 20);
            uint32_t stop = r.mem().read32(src + 28);
            if (stop > base && stop - base <= 32u * 1024u * 1024u && r.mem().isMapped(base, stop - base)) {
                const uint8_t *bytes = r.mem().ptr(base, stop - base);
                if (bytesStartWithPng(bytes, stop - base)) {
                    return make_png_surface_from_bytes(r, bytes, stop - base, "SDL_RWFromMem/PNG");
                }
            }
        }
        return load_png_surface_from_arm_memory(r, src, "SDL_RWFromMem/PNG");
    });
    for (auto name: {"Mix_OpenAudio","Mix_CloseAudio","Mix_LoadMUS","Mix_LoadMUS_RW","Mix_LoadWAV_RW","Mix_FreeChunk","Mix_FreeMusic","Mix_PlayMusic","Mix_PlayChannelTimed","Mix_Pause","Mix_PauseMusic","Mix_ResumeMusic","Mix_RewindMusic","Mix_Volume","Mix_VolumeMusic","Mix_SetPanning","Mix_ChannelFinished","Mix_HookMusicFinished"}) rt.registerHostcall(name, [](Runtime&){ return 1u; });
    rt.registerHostcall("Mix_OpenAudio", [](Runtime&r){
        g_audio.rate = (int)r.r(0) ? (int)r.r(0) : 22050;
        g_audio.channels = (int)r.r(2) ? (int)r.r(2) : 2;
        g_audio.capture.clear();
        g_audio.capture_written = false;
        std::cerr << "audio: Mix_OpenAudio freq=" << g_audio.rate << " format=0x" << std::hex << r.r(1) << std::dec << " channels=" << g_audio.channels << " chunk=" << r.r(3) << "\n";
        return 0u;
    });
    rt.registerHostcall("Mix_CloseAudio", [](Runtime&r){ flushAudioCapture(r); stopSdl12Audio(); return 0u; });
    rt.registerHostcall("Mix_LoadWAV_RW", [](Runtime&r){
        HostAudioClip clip;
        if (!decodeWaveFromRwops(r, r.r(0), "SDL_RWFromMem/WAV", clip)) {
            std::cerr << "audio: Mix_LoadWAV_RW could not decode source 0x" << std::hex << r.r(0) << std::dec << "\n";
            return 0u;
        }
        uint32_t h = allocAudioHandle(r, std::move(clip), "Mix_Chunk");
        return h;
    });
    rt.registerHostcall("Mix_LoadMUS", [](Runtime&r){
        std::string path = r.hostPathFromArm(r.r(0));
        std::vector<uint8_t> bytes;
        HostAudioClip clip;
        if (!readWholeFile(path, bytes) || !decodePcmWave(bytes.data(), bytes.size(), path, clip)) {
            std::cerr << "audio: Mix_LoadMUS failed for " << path << "\n";
            return 0u;
        }
        uint32_t h = allocAudioHandle(r, std::move(clip), "Mix_Music");
        std::cerr << "audio: Mix_LoadMUS " << path << " -> 0x" << std::hex << h << std::dec << "\n";
        return h;
    });
    rt.registerHostcall("Mix_LoadMUS_RW", [](Runtime&r){
        HostAudioClip clip;
        if (!decodeWaveFromRwops(r, r.r(0), "SDL_RWFromMem/MUS", clip)) {
            std::cerr << "audio: Mix_LoadMUS_RW could not decode source 0x" << std::hex << r.r(0) << std::dec << "\n";
            return 0u;
        }
        uint32_t h = allocAudioHandle(r, std::move(clip), "Mix_Music");
        return h;
    });
    rt.registerHostcall("Mix_PlayMusic", [](Runtime&r){
        auto *clip = (HostAudioClip*)r.handle(r.r(0), "Mix_Music");
        if (!clip) clip = (HostAudioClip*)r.handle(r.r(0), "Mix_Chunk"); // some games use a WAV music loader path
        if (!clip) { std::cerr << "audio: Mix_PlayMusic invalid handle 0x" << std::hex << r.r(0) << std::dec << "\n"; return (uint32_t)-1; }
        queueAudioEvent(r, *clip, g_audio.music_volume, true, -1, true);
        int loops = (int32_t)r.r(1);
        playLiveMusic(r, *clip, g_audio.music_volume, loops < 0 ? -1 : loops);
        return 0u;
    });
    rt.registerHostcall("Mix_PlayChannelTimed", [](Runtime&r){
        auto *clip = (HostAudioClip*)r.handle(r.r(1), "Mix_Chunk");
        if (!clip) return (uint32_t)-1;
        if (r.options().input_trace) std::cerr << "audio: Mix_PlayChannelTimed channel=" << (int32_t)r.r(0) << " clip=" << clip->name << " frame=" << r.framesPresented() << "\n";
        // Do not append every menu SFX once music has filled the requested capture;
        // otherwise scripted validation produces multi-minute files from repeated UI beeps.
        queueAudioEvent(r, *clip, g_audio.chunk_volume, false, (int32_t)r.r(0), false);
        int channel = playLiveChunk(r, *clip, g_audio.chunk_volume, (int32_t)r.r(2), (int32_t)r.r(0), (int32_t)r.r(3));
        return channel < 0 ? (uint32_t)-1 : (uint32_t)channel;
    });
    rt.registerHostcall("Mix_VolumeMusic", [](Runtime&r){
        // SDL_mixer's Mix_VolumeMusic() sets the volume of the music that is
        // currently playing (and the default for the next track); -1 only queries.
        // The stored music_volume seeds the voice at Mix_PlayMusic() time, but the
        // live voice must also be updated so volume changes during playback take
        // effect.  Propis crossfades by starting a track at volume 0 and ramping
        // it up with Mix_VolumeMusic(); without applying to the live voice the new
        // track would stay silent at its 0 start volume.
        int old = g_audio.music_volume;
        if ((int32_t)r.r(0) >= 0) {
            int v = std::max(0, std::min(128, (int)r.r(0)));
            std::lock_guard<std::mutex> lock(g_audio.live_mutex);
            g_audio.music_volume = v;
            g_audio.music.volume = v;
        }
        return (uint32_t)old;
    });
    rt.registerHostcall("Mix_Volume", [](Runtime&r){
        // Mix_Volume(channel, volume): channel -1 sets the default for all
        // channels.  As with music, also apply to any live channel voices so an
        // in-flight sound responds to the volume change.
        int old = g_audio.chunk_volume;
        if ((int32_t)r.r(1) >= 0) {
            int v = std::max(0, std::min(128, (int)r.r(1)));
            int32_t ch = (int32_t)r.r(0);
            std::lock_guard<std::mutex> lock(g_audio.live_mutex);
            g_audio.chunk_volume = v;
            if (ch < 0) {
                for (auto &voice : g_audio.channel_voices) voice.volume = v;
            } else if (ch < (int)g_audio.channel_voices.size()) {
                old = g_audio.channel_voices[(size_t)ch].volume;
                g_audio.channel_voices[(size_t)ch].volume = v;
            }
        }
        return (uint32_t)old;
    });
    rt.registerHostcall("Mix_FreeChunk", [](Runtime&r){ r.releaseHandle(r.r(0)); return 0u; });
    rt.registerHostcall("Mix_FreeMusic", [](Runtime&r){ r.releaseHandle(r.r(0)); return 0u; });
    rt.registerHostcall("Mix_Pause", [](Runtime&r){ pauseLiveChannel((int32_t)r.r(0)); return 0u; });
    rt.registerHostcall("Mix_PauseMusic", [](Runtime&){ std::lock_guard<std::mutex> lock(g_audio.live_mutex); g_audio.music_paused = true; return 0u; });
    rt.registerHostcall("Mix_ResumeMusic", [](Runtime&){ std::lock_guard<std::mutex> lock(g_audio.live_mutex); g_audio.music_paused = false; return 0u; });
    rt.registerHostcall("Mix_RewindMusic", [](Runtime&){ std::lock_guard<std::mutex> lock(g_audio.live_mutex); g_audio.music.pos = 0.0; return 0u; });
    rt.registerHostcall("Mix_SetPanning", [](Runtime&){ return 1u; });
    rt.registerHostcall("Mix_ChannelFinished", [](Runtime&){ return 0u; });
    rt.registerHostcall("Mix_HookMusicFinished", [](Runtime&r){
        // Store the guest callback (Mix_HookMusicFinished(void (*)(void))).  A
        // null argument clears the hook.  The finished transition is detected in
        // the host mixer and dispatched from a runtime-thread pump point.
        std::lock_guard<std::mutex> lock(g_audio.live_mutex);
        g_audio.music_finished_cb = r.r(0);
        g_audio.music_finished_pending = false;
        return 0u;
    });
    for (auto name: {"mad_stream_init","mad_stream_finish","mad_stream_buffer","mad_frame_init","mad_frame_finish","mad_frame_decode","mad_synth_init","mad_synth_frame"}) rt.registerHostcall(name, [](Runtime&){ return 0u; });
    // Caanoo/Wiz firmware DRM/network-export compatibility.  The firmware
    // exposes two related init calls with different semantics.  ND_Initialize is
    // the base firmware gate and follows C-style zero-is-success return rules.
    // NED_Initialize is ambiguous across shipped titles: programs that import
    // external NED file-I/O stubs use a non-zero init token to enable that API,
    // while programs that link the NED file code internally and import only the
    // init symbol expect zero-is-success.  The --drm-init-success policy is
    // resolved from the ELF API surface in main.cpp and applies only to NED.
    auto logDrmInit = [](Runtime &r, const char *name, uint32_t value, const char *policy) {
        static bool logged_nd = false;
        static bool logged_ned = false;
        bool &logged = (name && std::strcmp(name, "ND_Initialize") == 0) ? logged_nd : logged_ned;
        if (!logged || r.options().trace_hostcalls) {
            std::cerr << "drm: " << name << " -> " << value << " (" << policy << ")\n";
            logged = true;
        }
    };
    auto nedInitValue = [](Runtime &r) -> uint32_t {
        return r.options().drm_init_success == "one" ? 1u : 0u;
    };
    rt.registerHostcall("ND_Initialize", [logDrmInit](Runtime&r){
        uint32_t v = 0;
        logDrmInit(r, "ND_Initialize", v, "firmware zero-is-success");
        return v;
    });
    rt.registerHostcall("ND_Terminate", [](Runtime&){ return 0u; });
    rt.registerHostcall("NED_Initialize", [logDrmInit, nedInitValue](Runtime&r){
        uint32_t v = nedInitValue(r);
        logDrmInit(r, "NED_Initialize", v, r.options().drm_init_success == "one" ? "NED one-result policy" : "NED zero-result policy");
        return v;
    });
    rt.registerHostcall("NED_fopen", [](Runtime&r){
        std::string p = r.hostPathFromArm(r.r(0));
        std::string m = r.r(1) ? r.mem().readCString(r.r(1)) : std::string("rb");
        if (shouldHidePathForOfflineNetwork(r, p)) { errno = ENOENT; if (r.options().trace_hostcalls) std::cerr << "NED_fopen offline-hidden: " << p << "\n"; return 0u; }
        r.noteHostPathAccessed(p);
        FILE *f = std::fopen(p.c_str(), m.c_str());
        if (!f) { std::cerr << "NED_fopen failed: " << p << " mode=" << m << " errno=" << errno << "\n"; return 0u; }
        return r.allocHandle(f, "FILE");
    });
    rt.registerHostcall("NED_fclose", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); int rc=f?std::fclose(f):-1; r.releaseHandle(r.r(0)); return set_errno_ret(r,rc); });
    rt.registerHostcall("NED_fread", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(3),"FILE"); size_t n=(size_t)r.r(1)*r.r(2); if(!f)return 0u; std::vector<uint8_t>b(n); size_t got=std::fread(b.data(),r.r(1),r.r(2),f); r.mem().writeBlock(r.r(0),b.data(),got*r.r(1)); return (uint32_t)got; });
    rt.registerHostcall("NED_fseek", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); return f? set_errno_ret(r,std::fseek(f,(long)(int32_t)r.r(1),(int)r.r(2))) : (uint32_t)-1; });
    rt.registerHostcall("NED_ftell", [](Runtime&r){ FILE*f=(FILE*)r.handle(r.r(0),"FILE"); return f? (uint32_t)std::ftell(f):(uint32_t)-1; });
    rt.registerHostcall("getcode", [](Runtime&r){
        static const char code[32] = {
            'C','A','A','N','O','O','-','L','A','Y','E','R','-','D','R','M',
            '-','C','O','M','P','A','T','-','0','0','0','0','0','0','0','1'
        };
        uint32_t dst = r.r(0);
        if (dst && r.mem().isMapped(dst, sizeof(code))) r.mem().writeBlock(dst, code, sizeof(code));
        return 0u;
    });
    rt.registerHostcall("getserial", [](Runtime&r){
        static const char serial[24] = {
            'C','A','A','N','O','O','-','C','O','M','P','A','T','-','S','E','R',
            'I','A','L','0','0','0','1'
        };
        uint32_t dst = r.r(0);
        if (dst && r.mem().isMapped(dst, sizeof(serial))) r.mem().writeBlock(dst, serial, sizeof(serial));
        return 0u;
    });
    rt.registerHostcall("getrandnum", [](Runtime&r){
        uint32_t dst = r.r(0);
        if (dst && r.mem().isMapped(dst, 4)) r.mem().write32(dst, 0x13572468u);
        return 0u;
    });
    rt.registerHostcall("com_drm_time", [](Runtime&r){
        static const char timestamp[8] = {'2','0','2','6','0','1','0','1'};
        uint32_t dst = r.r(0);
        if (dst && r.mem().isMapped(dst, sizeof(timestamp))) r.mem().writeBlock(dst, timestamp, sizeof(timestamp));
        return 0u;
    });
}


} // namespace caanoo

namespace caanoo {
void resetHostScratchAllocs() {}
void shutdownHostMedia() {
    stopSdl12Audio();
    g_sw_video.close();
    g_current_video_format = 0;
}
}
