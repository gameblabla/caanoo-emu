#include "gles1vk_internal.h"

#include <stdlib.h>
#include <string.h>

static uint8_t float_to_unorm8(GLfloat v) {
    if (v < 0.0f) {
        v = 0.0f;
    } else if (v > 1.0f) {
        v = 1.0f;
    }
    return (uint8_t)(v * 255.0f + 0.5f);
}

G1VK_EXPORT bool g1vk_framebuffer_alloc(G1VK_Framebuffer *fb, uint32_t width, uint32_t height) {
    if (!fb || width == 0u || height == 0u) {
        return false;
    }
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > (UINT64_MAX / 16u) || pixels > (uint64_t)SIZE_MAX / sizeof(GLfloat)) {
        return false;
    }

    memset(fb, 0, sizeof(*fb));
    fb->color_rgba8 = (uint8_t *)calloc((size_t)pixels, 4u);
    fb->depth = (GLfloat *)malloc((size_t)pixels * sizeof(GLfloat));
    fb->stencil = (uint8_t *)calloc((size_t)pixels, 1u);
    if (!fb->color_rgba8 || !fb->depth || !fb->stencil) {
        g1vk_framebuffer_free(fb);
        return false;
    }
    fb->width = width;
    fb->height = height;
    fb->owns_storage = true;
    for (uint64_t i = 0; i < pixels; ++i) {
        fb->depth[i] = 1.0f;
    }
    return true;
}

G1VK_EXPORT void g1vk_framebuffer_free(G1VK_Framebuffer *fb) {
    if (!fb) {
        return;
    }
    if (fb->owns_storage) {
        free(fb->color_rgba8);
        free(fb->depth);
        free(fb->stencil);
    }
    memset(fb, 0, sizeof(*fb));
}

G1VK_EXPORT void g1vk_framebuffer_mark_dirty_rect(G1VK_Framebuffer *fb, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    if (!fb || fb->width == 0u || fb->height == 0u) {
        return;
    }
    if (x0 > fb->width) { x0 = fb->width; }
    if (y0 > fb->height) { y0 = fb->height; }
    if (x1 > fb->width) { x1 = fb->width; }
    if (y1 > fb->height) { y1 = fb->height; }
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    if (!fb->dirty_valid) {
        fb->dirty_valid = true;
        fb->dirty_x0 = x0;
        fb->dirty_y0 = y0;
        fb->dirty_x1 = x1;
        fb->dirty_y1 = y1;
        return;
    }
    if (x0 < fb->dirty_x0) { fb->dirty_x0 = x0; }
    if (y0 < fb->dirty_y0) { fb->dirty_y0 = y0; }
    if (x1 > fb->dirty_x1) { fb->dirty_x1 = x1; }
    if (y1 > fb->dirty_y1) { fb->dirty_y1 = y1; }
}

G1VK_EXPORT void g1vk_framebuffer_mark_dirty_all(G1VK_Framebuffer *fb) {
    if (!fb || fb->width == 0u || fb->height == 0u) {
        return;
    }
    g1vk_framebuffer_mark_dirty_rect(fb, 0u, 0u, fb->width, fb->height);
}

G1VK_EXPORT void g1vk_framebuffer_reset_dirty(G1VK_Framebuffer *fb) {
    if (!fb) {
        return;
    }
    fb->dirty_valid = false;
    fb->dirty_x0 = 0u;
    fb->dirty_y0 = 0u;
    fb->dirty_x1 = 0u;
    fb->dirty_y1 = 0u;
}

static void fill_rgba_rows(uint8_t *base, uint32_t width, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, const uint8_t c[4]) {
    if (!base || x0 >= x1 || y0 >= y1) {
        return;
    }
    uint32_t packed = ((uint32_t)c[0]) | ((uint32_t)c[1] << 8) | ((uint32_t)c[2] << 16) | ((uint32_t)c[3] << 24);
    uint32_t span = x1 - x0;
    for (uint32_t y = y0; y < y1; ++y) {
        uint32_t *row = (uint32_t *)(void *)(base + (((size_t)y * width + x0) * 4u));
        for (uint32_t x = 0u; x < span; ++x) {
            row[x] = packed;
        }
    }
}

void g1vk_framebuffer_clear(G1VK_Context *ctx, G1VK_Framebuffer *fb, GLbitfield mask) {
    if (!ctx || !fb || fb->width == 0u || fb->height == 0u) {
        return;
    }
    uint32_t x0 = 0u;
    uint32_t y0 = 0u;
    uint32_t x1 = fb->width;
    uint32_t y1 = fb->height;
    /* GLES scissor affects clears. The stored box is lower-left origin; this CPU
     * fallback stores rows in the same logical lower-left order used by glReadPixels.
     */
    if (ctx->enabled_caps & G1VK_CAP_SCISSOR_TEST) {
        GLint sx = ctx->scissor[0];
        GLint sy = ctx->scissor[1];
        GLint sw = ctx->scissor[2];
        GLint sh = ctx->scissor[3];
        if (sw <= 0 || sh <= 0) {
            return;
        }
        if (sx > 0) {
            x0 = (uint32_t)sx;
        }
        if (sy > 0) {
            y0 = (uint32_t)sy;
        }
        uint64_t ex = sx < 0 ? (uint64_t)sw : (uint64_t)sx + (uint64_t)sw;
        uint64_t ey = sy < 0 ? (uint64_t)sh : (uint64_t)sy + (uint64_t)sh;
        if (ex < x1) {
            x1 = (uint32_t)ex;
        }
        if (ey < y1) {
            y1 = (uint32_t)ey;
        }
        if (x0 >= x1 || y0 >= y1) {
            return;
        }
    }

    uint8_t c[4] = {
        float_to_unorm8(ctx->clear_color[0]),
        float_to_unorm8(ctx->clear_color[1]),
        float_to_unorm8(ctx->clear_color[2]),
        float_to_unorm8(ctx->clear_color[3])
    };
    uint8_t stencil = (uint8_t)(ctx->clear_stencil & 0xff);
    uint32_t span = x1 - x0;

    if ((mask & GL_COLOR_BUFFER_BIT) && fb->color_rgba8 &&
        ctx->color_mask[0] && ctx->color_mask[1] && ctx->color_mask[2] && ctx->color_mask[3]) {
        fill_rgba_rows(fb->color_rgba8, fb->width, x0, y0, x1, y1, c);
        g1vk_framebuffer_mark_dirty_rect(fb, x0, y0, x1, y1);
        mask &= ~GL_COLOR_BUFFER_BIT;
    }

    if ((mask & GL_DEPTH_BUFFER_BIT) && fb->depth && ctx->depth_mask) {
        for (uint32_t y = y0; y < y1; ++y) {
            GLfloat *row = fb->depth + (size_t)y * fb->width + x0;
            for (uint32_t x = 0u; x < span; ++x) {
                row[x] = ctx->clear_depth;
            }
        }
        mask &= ~GL_DEPTH_BUFFER_BIT;
    }

    if ((mask & GL_STENCIL_BUFFER_BIT) && fb->stencil) {
        uint8_t smask = (uint8_t)(ctx->stencil_write_mask & 0xffu);
        if (smask == 0xffu) {
            for (uint32_t y = y0; y < y1; ++y) {
                memset(fb->stencil + (size_t)y * fb->width + x0, stencil, span);
            }
            mask &= ~GL_STENCIL_BUFFER_BIT;
        }
    }

    if ((mask & (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) == 0u) {
        return;
    }

    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            size_t pix = (size_t)y * fb->width + x;
            if ((mask & GL_COLOR_BUFFER_BIT) && fb->color_rgba8) {
                uint8_t *p = fb->color_rgba8 + pix * 4u;
                if (ctx->color_mask[0]) { p[0] = c[0]; }
                if (ctx->color_mask[1]) { p[1] = c[1]; }
                if (ctx->color_mask[2]) { p[2] = c[2]; }
                if (ctx->color_mask[3]) { p[3] = c[3]; }
            }
            if ((mask & GL_DEPTH_BUFFER_BIT) && fb->depth && ctx->depth_mask) {
                fb->depth[pix] = ctx->clear_depth;
            }
            if ((mask & GL_STENCIL_BUFFER_BIT) && fb->stencil) {
                uint8_t smask = (uint8_t)(ctx->stencil_write_mask & 0xffu);
                fb->stencil[pix] = (uint8_t)((fb->stencil[pix] & (uint8_t)~smask) | (stencil & smask));
            }
        }
    }
    if ((mask & GL_COLOR_BUFFER_BIT) && fb->color_rgba8 &&
        (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3])) {
        g1vk_framebuffer_mark_dirty_rect(fb, x0, y0, x1, y1);
    }
}

