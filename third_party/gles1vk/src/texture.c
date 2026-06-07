#include "gles1vk_internal.h"

#include <stdlib.h>
#include <string.h>

static size_t components_for_format(GLenum format);

static bool ensure_texture_capacity(G1VK_Context *ctx, GLuint name) {
    if (name < ctx->texture_capacity) {
        return true;
    }
    uint32_t new_cap = ctx->texture_capacity ? ctx->texture_capacity : 256u;
    while (name >= new_cap) {
        if (new_cap >= G1VK_MAX_TEXTURES / 2u) {
            new_cap = G1VK_MAX_TEXTURES;
            break;
        }
        new_cap *= 2u;
    }
    if (name >= new_cap) {
        return false;
    }
    G1VK_Texture **new_textures = (G1VK_Texture **)realloc(ctx->textures, new_cap * sizeof(new_textures[0]));
    if (!new_textures) {
        return false;
    }
    memset(new_textures + ctx->texture_capacity, 0, (new_cap - ctx->texture_capacity) * sizeof(new_textures[0]));
    ctx->textures = new_textures;
    ctx->texture_capacity = new_cap;
    return true;
}

static void texture_init_defaults(G1VK_Texture *tex) {
    tex->min_filter = GL_NEAREST_MIPMAP_LINEAR;
    tex->mag_filter = GL_LINEAR;
    tex->wrap_s = GL_REPEAT;
    tex->wrap_t = GL_REPEAT;
    tex->generate_mipmap = false;
    tex->crop_rect[0] = 0;
    tex->crop_rect[1] = 0;
    tex->crop_rect[2] = 0;
    tex->crop_rect[3] = 0;
    tex->gpu_dirty = true;
    tex->shadow_update_serial = 0u;
}

static void texture_note_shadow_write(G1VK_Context *ctx, G1VK_Texture *tex) {
    if (!ctx || !tex) {
        return;
    }
    tex->shadow_update_serial = ++ctx->texture_shadow_update_serial;
}

static void texture_level_mark_dirty_rect(G1VK_TextureLevel *lvl, GLsizei x0, GLsizei y0, GLsizei x1, GLsizei y1) {
    if (!lvl || !lvl->defined || lvl->width <= 0 || lvl->height <= 0) {
        return;
    }
    if (x0 < 0) { x0 = 0; }
    if (y0 < 0) { y0 = 0; }
    if (x1 > lvl->width) { x1 = lvl->width; }
    if (y1 > lvl->height) { y1 = lvl->height; }
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    if (!lvl->dirty_valid) {
        lvl->dirty_valid = true;
        lvl->dirty_x0 = x0; lvl->dirty_y0 = y0; lvl->dirty_x1 = x1; lvl->dirty_y1 = y1;
    } else {
        if (x0 < lvl->dirty_x0) { lvl->dirty_x0 = x0; }
        if (y0 < lvl->dirty_y0) { lvl->dirty_y0 = y0; }
        if (x1 > lvl->dirty_x1) { lvl->dirty_x1 = x1; }
        if (y1 > lvl->dirty_y1) { lvl->dirty_y1 = y1; }
    }
}

static void texture_level_mark_dirty_all(G1VK_TextureLevel *lvl) {
    if (!lvl || !lvl->defined) {
        return;
    }
    texture_level_mark_dirty_rect(lvl, 0, 0, lvl->width, lvl->height);
}

static void texture_level_reset_dirty(G1VK_TextureLevel *lvl) {
    if (!lvl) { return; }
    lvl->dirty_valid = false;
    lvl->dirty_x0 = lvl->dirty_y0 = lvl->dirty_x1 = lvl->dirty_y1 = 0;
}

G1VK_Texture *g1vk_texture_lookup(G1VK_Context *ctx, GLuint name) {
    if (!ctx || name == 0u || name >= ctx->texture_capacity) {
        return NULL;
    }
    return ctx->textures[name];
}

G1VK_Texture *g1vk_texture_lookup_live(G1VK_Context *ctx, GLuint name) {
    G1VK_Texture *tex = g1vk_texture_lookup(ctx, name);
    return (tex && tex->alive) ? tex : NULL;
}

static G1VK_Texture *create_texture_name(G1VK_Context *ctx, GLuint name) {
    if (!ensure_texture_capacity(ctx, name)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return NULL;
    }
    if (!ctx->textures[name]) {
        ctx->textures[name] = (G1VK_Texture *)calloc(1, sizeof(G1VK_Texture));
        if (!ctx->textures[name]) {
            g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
            return NULL;
        }
        ctx->textures[name]->name = name;
        texture_init_defaults(ctx->textures[name]);
    }
    ctx->textures[name]->alive = true;
    return ctx->textures[name];
}

G1VK_EXPORT G1VK_Texture *g1vk_texture_lookup_bound_2d(G1VK_Context *ctx, GLuint name) {
    if (!ctx) {
        return NULL;
    }
    /* GLES has a default texture object zero for each target. Several Caanoo
     * titles, and the Pollux GLES stack they were written against, bind/use
     * texture name 0 after glGenTextures while still expecting TexImage/Draw to
     * affect the current texture state. Mesa tolerates this path; treating zero
     * as "no texture" leaves the entire title path black under gles1vk. Keep
     * object 0 out of glGenTextures/glIsTexture/delete semantics, but make it a
     * real bound texture object for sampler and TexImage state.
     */
    if (name == 0u) {
        return create_texture_name(ctx, 0u);
    }
    return g1vk_texture_lookup_live(ctx, name);
}

G1VK_EXPORT G1VK_Texture *g1vk_bound_texture_2d(G1VK_Context *ctx) {
    if (!ctx) {
        return NULL;
    }
    return g1vk_texture_lookup_bound_2d(ctx, ctx->texture_units[ctx->active_texture].bound_texture_2d);
}

void g1vk_texture_mark_dirty(G1VK_Texture *tex) {
    if (tex) {
        tex->gpu_dirty = true;
    }
}

void g1vk_texture_mark_level_dirty_rect(G1VK_Texture *tex, GLint level, GLsizei x0, GLsizei y0, GLsizei x1, GLsizei y1) {
    if (!tex || level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS) {
        return;
    }
    texture_level_mark_dirty_rect(&tex->levels[level], x0, y0, x1, y1);
}

void g1vk_texture_destroy_contents(G1VK_Texture *tex) {
    if (!tex) {
        return;
    }
    for (uint32_t i = 0; i < G1VK_MAX_TEXTURE_LEVELS; ++i) {
        free(tex->levels[i].pixels);
        tex->levels[i].pixels = NULL;
        tex->levels[i].bytes = 0u;
        tex->levels[i].defined = false;
    }
    tex->gpu_dirty = true;
}

bool g1vk_texture_generate_mipmap(G1VK_Texture *tex) {
    if (!tex || !tex->levels[0].defined || !tex->levels[0].pixels || tex->levels[0].type != GL_UNSIGNED_BYTE) {
        return false;
    }
    G1VK_TextureLevel *base = &tex->levels[0];
    size_t comps = components_for_format(base->format);
    if (comps == 0u) {
        return false;
    }
    uint32_t prev_level = 0u;
    for (uint32_t level = 1u; level < G1VK_MAX_TEXTURE_LEVELS; ++level) {
        G1VK_TextureLevel *prev = &tex->levels[prev_level];
        if (prev->width <= 1 && prev->height <= 1) {
            for (uint32_t clear = level; clear < G1VK_MAX_TEXTURE_LEVELS; ++clear) {
                free(tex->levels[clear].pixels);
                memset(&tex->levels[clear], 0, sizeof(tex->levels[clear]));
            }
            break;
        }
        GLsizei w = prev->width > 1 ? prev->width / 2 : 1;
        GLsizei h = prev->height > 1 ? prev->height / 2 : 1;
        size_t bytes = (size_t)w * (size_t)h * comps;
        uint8_t *dst = (uint8_t *)malloc(bytes);
        if (!dst) {
            return false;
        }
        for (GLsizei y = 0; y < h; ++y) {
            for (GLsizei x = 0; x < w; ++x) {
                unsigned int acc[4] = {0u, 0u, 0u, 0u};
                unsigned int samples = 0u;
                for (GLsizei oy = 0; oy < 2; ++oy) {
                    GLsizei sy = y * 2 + oy;
                    if (sy >= prev->height) { continue; }
                    for (GLsizei ox = 0; ox < 2; ++ox) {
                        GLsizei sx = x * 2 + ox;
                        if (sx >= prev->width) { continue; }
                        const uint8_t *sp = prev->pixels + ((size_t)sy * (size_t)prev->width + (size_t)sx) * comps;
                        for (size_t c = 0u; c < comps; ++c) {
                            acc[c] += sp[c];
                        }
                        samples++;
                    }
                }
                uint8_t *dp = dst + ((size_t)y * (size_t)w + (size_t)x) * comps;
                for (size_t c = 0u; c < comps; ++c) {
                    dp[c] = samples ? (uint8_t)((acc[c] + samples / 2u) / samples) : 0u;
                }
            }
        }
        free(tex->levels[level].pixels);
        tex->levels[level].pixels = dst;
        tex->levels[level].bytes = bytes;
        tex->levels[level].width = w;
        tex->levels[level].height = h;
        tex->levels[level].internal_format = base->internal_format;
        tex->levels[level].format = base->format;
        tex->levels[level].type = base->type;
        tex->levels[level].defined = true;
        prev_level = level;
    }
    tex->gpu_dirty = true;
    return true;
}

static bool valid_filter(GLenum pname, GLint param) {
    if (pname == GL_TEXTURE_MAG_FILTER) {
        return param == GL_NEAREST || param == GL_LINEAR;
    }
    if (pname == GL_TEXTURE_MIN_FILTER) {
        return param == GL_NEAREST || param == GL_LINEAR ||
               param == GL_NEAREST_MIPMAP_NEAREST || param == GL_LINEAR_MIPMAP_NEAREST ||
               param == GL_NEAREST_MIPMAP_LINEAR || param == GL_LINEAR_MIPMAP_LINEAR;
    }
    return false;
}

static bool valid_wrap(GLint param) {
    return param == GL_REPEAT || param == GL_CLAMP_TO_EDGE;
}

static bool valid_bool_param(GLint param) {
    return param == GL_FALSE || param == GL_TRUE;
}

static bool valid_format(GLenum format) {
    switch (format) {
        case GL_ALPHA:
        case GL_RGB:
        case GL_RGBA:
        case GL_LUMINANCE:
        case GL_LUMINANCE_ALPHA:
            return true;
        default:
            return false;
    }
}

static size_t components_for_format(GLenum format) {
    switch (format) {
        case GL_ALPHA: return 1u;
        case GL_LUMINANCE: return 1u;
        case GL_LUMINANCE_ALPHA: return 2u;
        case GL_RGB: return 3u;
        case GL_RGBA: return 4u;
        default: return 0u;
    }
}
static bool valid_pixel_type_for_format(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_BYTE) {
        return true;
    }
    switch (type) {
        case GL_UNSIGNED_SHORT_5_6_5:
            return format == GL_RGB;
        case GL_UNSIGNED_SHORT_4_4_4_4:
        case GL_UNSIGNED_SHORT_5_5_5_1:
            return format == GL_RGBA;
        default:
            return false;
    }
}

static size_t bytes_per_pixel_for_format_type(GLenum format, GLenum type) {
    switch (type) {
        case GL_UNSIGNED_BYTE:
            return components_for_format(format);
        case GL_UNSIGNED_SHORT_5_6_5:
        case GL_UNSIGNED_SHORT_4_4_4_4:
        case GL_UNSIGNED_SHORT_5_5_5_1:
            return 2u;
        default:
            return 0u;
    }
}

static void unpack_format_type_to_rgba(const uint8_t *src, GLenum format, GLenum type, uint8_t rgba[4]) {
    if (type == GL_UNSIGNED_BYTE) {
        switch (format) {
            case GL_ALPHA:
                rgba[0] = 0u; rgba[1] = 0u; rgba[2] = 0u; rgba[3] = src[0];
                return;
            case GL_LUMINANCE:
                rgba[0] = src[0]; rgba[1] = src[0]; rgba[2] = src[0]; rgba[3] = 255u;
                return;
            case GL_LUMINANCE_ALPHA:
                rgba[0] = src[0]; rgba[1] = src[0]; rgba[2] = src[0]; rgba[3] = src[1];
                return;
            case GL_RGB:
                rgba[0] = src[0]; rgba[1] = src[1]; rgba[2] = src[2]; rgba[3] = 255u;
                return;
            case GL_RGBA:
            default:
                rgba[0] = src[0]; rgba[1] = src[1]; rgba[2] = src[2]; rgba[3] = src[3];
                return;
        }
    }
    GLushort p;
    memcpy(&p, src, sizeof(p));
    switch (type) {
        case GL_UNSIGNED_SHORT_5_6_5:
            rgba[0] = (uint8_t)(((p >> 11) & 0x1fu) * 255u / 31u);
            rgba[1] = (uint8_t)(((p >> 5) & 0x3fu) * 255u / 63u);
            rgba[2] = (uint8_t)((p & 0x1fu) * 255u / 31u);
            rgba[3] = 255u;
            break;
        case GL_UNSIGNED_SHORT_4_4_4_4:
            rgba[0] = (uint8_t)(((p >> 12) & 0x0fu) * 17u);
            rgba[1] = (uint8_t)(((p >> 8) & 0x0fu) * 17u);
            rgba[2] = (uint8_t)(((p >> 4) & 0x0fu) * 17u);
            rgba[3] = (uint8_t)((p & 0x0fu) * 17u);
            break;
        case GL_UNSIGNED_SHORT_5_5_5_1:
            rgba[0] = (uint8_t)(((p >> 11) & 0x1fu) * 255u / 31u);
            rgba[1] = (uint8_t)(((p >> 6) & 0x1fu) * 255u / 31u);
            rgba[2] = (uint8_t)(((p >> 1) & 0x1fu) * 255u / 31u);
            rgba[3] = (p & 1u) ? 255u : 0u;
            break;
        default:
            rgba[0] = rgba[1] = rgba[2] = 0u; rgba[3] = 255u;
            break;
    }
}


static void rgba_to_format_pixel(const uint8_t rgba[4], GLenum format, uint8_t *dst) {
    switch (format) {
        case GL_ALPHA:
            dst[0] = rgba[3];
            break;
        case GL_LUMINANCE: {
            unsigned int y = (unsigned int)rgba[0] * 77u + (unsigned int)rgba[1] * 150u + (unsigned int)rgba[2] * 29u + 128u;
            dst[0] = (uint8_t)(y >> 8);
            break;
        }
        case GL_LUMINANCE_ALPHA: {
            unsigned int y = (unsigned int)rgba[0] * 77u + (unsigned int)rgba[1] * 150u + (unsigned int)rgba[2] * 29u + 128u;
            dst[0] = (uint8_t)(y >> 8);
            dst[1] = rgba[3];
            break;
        }
        case GL_RGB:
            dst[0] = rgba[0];
            dst[1] = rgba[1];
            dst[2] = rgba[2];
            break;
        case GL_RGBA:
        default:
            dst[0] = rgba[0];
            dst[1] = rgba[1];
            dst[2] = rgba[2];
            dst[3] = rgba[3];
            break;
    }
}

static GLint canonical_internal_format(GLint internalformat, GLenum external_format) {
    if (internalformat == 3) {
        return GL_RGB;
    }
    if (internalformat == 4) {
        return GL_RGBA;
    }
    if (internalformat == 1) {
        return external_format == GL_ALPHA ? GL_ALPHA : GL_LUMINANCE;
    }
    if (internalformat == 2) {
        return GL_LUMINANCE_ALPHA;
    }
    return internalformat;
}

static bool valid_internal_format(GLint internalformat) {
    return internalformat == GL_ALPHA || internalformat == GL_RGB || internalformat == GL_RGBA ||
           internalformat == GL_LUMINANCE || internalformat == GL_LUMINANCE_ALPHA;
}

static size_t aligned_row_bytes(size_t raw_row, GLint alignment) {
    size_t a = (alignment > 0) ? (size_t)alignment : 1u;
    return (raw_row + (a - 1u)) & ~(a - 1u);
}

static bool copy_image_from_unpack(G1VK_Context *ctx, G1VK_TextureLevel *level, GLenum format, GLenum type, GLsizei width, GLsizei height, const GLvoid *pixels) {
    size_t stored_comps = components_for_format(format);
    size_t bytes_per_pixel = bytes_per_pixel_for_format_type(format, type);
    if (stored_comps == 0u || bytes_per_pixel == 0u || !valid_pixel_type_for_format(format, type) || width < 0 || height < 0) {
        return false;
    }
    size_t dst_row = (size_t)width * stored_comps;
    size_t tight_size = dst_row * (size_t)height;
    uint8_t *dst = NULL;
    if (tight_size > 0u) {
        dst = (uint8_t *)malloc(tight_size);
        if (!dst) {
            return false;
        }
    }
    if (pixels && tight_size > 0u) {
        size_t src_row = aligned_row_bytes((size_t)width * bytes_per_pixel, ctx->unpack_alignment);
        const uint8_t *src = (const uint8_t *)pixels;
        for (GLsizei y = 0; y < height; ++y) {
            for (GLsizei x = 0; x < width; ++x) {
                uint8_t rgba[4];
                unpack_format_type_to_rgba(src + (size_t)y * src_row + (size_t)x * bytes_per_pixel, format, type, rgba);
                rgba_to_format_pixel(rgba, format, dst + (size_t)y * dst_row + (size_t)x * stored_comps);
            }
        }
    } else if (dst) {
        memset(dst, 0, tight_size);
    }
    free(level->pixels);
    level->pixels = dst;
    level->bytes = tight_size;
    level->format = format;
    level->type = GL_UNSIGNED_BYTE;
    level->width = width;
    level->height = height;
    level->defined = true;
    return true;
}


static size_t etc1_image_size(GLsizei width, GLsizei height) {
    if (width < 0 || height < 0) {
        return 0u;
    }
    size_t bw = ((size_t)width + 3u) / 4u;
    size_t bh = ((size_t)height + 3u) / 4u;
    return bw * bh * 8u;
}

static uint8_t clamp_u8_int(int v) {
    if (v < 0) {
        return 0u;
    }
    if (v > 255) {
        return 255u;
    }
    return (uint8_t)v;
}

static int extend_3bit_signed(uint32_t v) {
    v &= 7u;
    return (v & 4u) ? (int)v - 8 : (int)v;
}

static uint8_t expand4(uint32_t v) {
    v &= 0x0fu;
    return (uint8_t)((v << 4u) | v);
}

static uint8_t expand5(uint32_t v) {
    v &= 0x1fu;
    return (uint8_t)((v << 3u) | (v >> 2u));
}

static uint64_t load_be64(const uint8_t *p) {
    uint64_t v = 0u;
    for (uint32_t i = 0u; i < 8u; ++i) {
        v = (v << 8u) | (uint64_t)p[i];
    }
    return v;
}

static void decode_etc1_block(const uint8_t block[8], uint8_t *dst_rgb, GLsizei dst_w, GLsizei dst_h, GLsizei bx, GLsizei by) {
    static const int modifier[8][4] = {
        {   2,   8,   -2,   -8 },
        {   5,  17,   -5,  -17 },
        {   9,  29,   -9,  -29 },
        {  13,  42,  -13,  -42 },
        {  18,  60,  -18,  -60 },
        {  24,  80,  -24,  -80 },
        {  33, 106,  -33, -106 },
        {  47, 183,  -47, -183 }
    };
    uint64_t bits = load_be64(block);
    bool diff = ((bits >> 33u) & 1u) != 0u;
    bool flip = ((bits >> 32u) & 1u) != 0u;
    uint8_t base[2][3];
    if (diff) {
        int r1 = (int)((bits >> 59u) & 0x1fu);
        int g1 = (int)((bits >> 51u) & 0x1fu);
        int b1 = (int)((bits >> 43u) & 0x1fu);
        int r2 = r1 + extend_3bit_signed((uint32_t)(bits >> 56u));
        int g2 = g1 + extend_3bit_signed((uint32_t)(bits >> 48u));
        int b2 = b1 + extend_3bit_signed((uint32_t)(bits >> 40u));
        if (r2 < 0) { r2 = 0; } else if (r2 > 31) { r2 = 31; }
        if (g2 < 0) { g2 = 0; } else if (g2 > 31) { g2 = 31; }
        if (b2 < 0) { b2 = 0; } else if (b2 > 31) { b2 = 31; }
        base[0][0] = expand5((uint32_t)r1);
        base[0][1] = expand5((uint32_t)g1);
        base[0][2] = expand5((uint32_t)b1);
        base[1][0] = expand5((uint32_t)r2);
        base[1][1] = expand5((uint32_t)g2);
        base[1][2] = expand5((uint32_t)b2);
    } else {
        base[0][0] = expand4((uint32_t)(bits >> 60u));
        base[1][0] = expand4((uint32_t)(bits >> 56u));
        base[0][1] = expand4((uint32_t)(bits >> 52u));
        base[1][1] = expand4((uint32_t)(bits >> 48u));
        base[0][2] = expand4((uint32_t)(bits >> 44u));
        base[1][2] = expand4((uint32_t)(bits >> 40u));
    }
    int table[2] = { (int)((bits >> 37u) & 7u), (int)((bits >> 34u) & 7u) };
    uint32_t low = (uint32_t)(bits & 0xffffffffu);
    for (GLsizei py = 0; py < 4; ++py) {
        for (GLsizei px = 0; px < 4; ++px) {
            GLsizei dx = bx * 4 + px;
            GLsizei dy = by * 4 + py;
            if (dx >= dst_w || dy >= dst_h) {
                continue;
            }
            uint32_t pix = (uint32_t)(px * 4 + py);
            uint32_t code = ((low >> (pix + 15u)) & 2u) | ((low >> pix) & 1u);
            uint32_t sub = flip ? (py >= 2 ? 1u : 0u) : (px >= 2 ? 1u : 0u);
            int mod = modifier[table[sub]][code & 3u];
            uint8_t *out = dst_rgb + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 3u;
            out[0] = clamp_u8_int((int)base[sub][0] + mod);
            out[1] = clamp_u8_int((int)base[sub][1] + mod);
            out[2] = clamp_u8_int((int)base[sub][2] + mod);
        }
    }
}

static bool decode_etc1_image(GLsizei width, GLsizei height, const GLvoid *data, GLsizei image_size, uint8_t **out_pixels) {
    if (!out_pixels) {
        return false;
    }
    *out_pixels = NULL;
    size_t expected = etc1_image_size(width, height);
    if (!data || image_size < 0 || (size_t)image_size != expected) {
        return false;
    }
    size_t bytes = (size_t)width * (size_t)height * 3u;
    uint8_t *dst = bytes ? (uint8_t *)calloc(1u, bytes) : NULL;
    if (bytes && !dst) {
        return false;
    }
    const uint8_t *src = (const uint8_t *)data;
    size_t bw = ((size_t)width + 3u) / 4u;
    size_t bh = ((size_t)height + 3u) / 4u;
    for (size_t by = 0u; by < bh; ++by) {
        for (size_t bx = 0u; bx < bw; ++bx) {
            decode_etc1_block(src + (by * bw + bx) * 8u, dst, width, height, (GLsizei)bx, (GLsizei)by);
        }
    }
    *out_pixels = dst;
    return true;
}

G1VK_EXPORT void glGenTextures(GLsizei n, GLuint *textures) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (n < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (n == 0) {
        return;
    }
    if (!textures) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = ctx->next_texture_name++;
        while (name == 0u || g1vk_texture_lookup_live(ctx, name)) {
            name = ctx->next_texture_name++;
            if (name == 0u || name >= G1VK_MAX_TEXTURES) {
                g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
                textures[i] = 0u;
                continue;
            }
        }
        if (!create_texture_name(ctx, name)) {
            textures[i] = 0u;
            continue;
        }
        textures[i] = name;
    }
}

G1VK_EXPORT void glDeleteTextures(GLsizei n, const GLuint *textures) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (n < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!textures) {
        return;
    }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = textures[i];
        G1VK_Texture *tex = g1vk_texture_lookup_live(ctx, name);
        if (!tex) {
            continue;
        }
        for (uint32_t unit = 0; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
            if (ctx->texture_units[unit].bound_texture_2d == name) {
                ctx->texture_units[unit].bound_texture_2d = 0u;
            }
        }
        g1vk_fbo_texture_deleted(ctx, name);
        g1vk_vk_texture_destroy(ctx, tex);
        g1vk_texture_destroy_contents(tex);
        texture_init_defaults(tex);
        tex->alive = false;
    }
}

G1VK_EXPORT void glBindTexture(GLenum target, GLuint texture) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (texture != 0u) {
        if (!create_texture_name(ctx, texture)) {
            return;
        }
    }
    ctx->texture_units[ctx->active_texture].bound_texture_2d = texture;
}

G1VK_EXPORT GLboolean glIsTexture(GLuint texture) {
    G1VK_Context *ctx = g1vk_get_context();
    return g1vk_texture_lookup_live(ctx, texture) ? GL_TRUE : GL_FALSE;
}

G1VK_EXPORT void glTexParameteri(GLenum target, GLenum pname, GLint param) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    switch (pname) {
        case GL_TEXTURE_MIN_FILTER:
        case GL_TEXTURE_MAG_FILTER:
            if (!valid_filter(pname, param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            if (pname == GL_TEXTURE_MIN_FILTER) {
                if (tex->min_filter != (GLenum)param) {
                    tex->min_filter = (GLenum)param;
                    g1vk_texture_mark_dirty(tex);
                }
            } else {
                if (tex->mag_filter != (GLenum)param) {
                    tex->mag_filter = (GLenum)param;
                    g1vk_texture_mark_dirty(tex);
                }
            }
            break;
        case GL_TEXTURE_WRAP_S:
        case GL_TEXTURE_WRAP_T:
            if (!valid_wrap(param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            if (pname == GL_TEXTURE_WRAP_S) {
                if (tex->wrap_s != (GLenum)param) {
                    tex->wrap_s = (GLenum)param;
                    g1vk_texture_mark_dirty(tex);
                }
            } else {
                if (tex->wrap_t != (GLenum)param) {
                    tex->wrap_t = (GLenum)param;
                    g1vk_texture_mark_dirty(tex);
                }
            }
            break;
        case GL_TEXTURE_CROP_RECT_OES:
            g1vk_set_error(ctx, GL_INVALID_VALUE);
            return;
        case GL_GENERATE_MIPMAP:
            if (!valid_bool_param(param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            bool new_generate = param == GL_TRUE;
            if (tex->generate_mipmap != new_generate) {
                tex->generate_mipmap = new_generate;
                g1vk_texture_mark_dirty(tex);
                if (tex->generate_mipmap && tex->levels[0].defined && !g1vk_texture_generate_mipmap(tex)) {
                    g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
                }
            }
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
    glTexParameteri(target, pname, (GLint)param);
}

G1VK_EXPORT void glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target == GL_TEXTURE_2D && pname == GL_TEXTURE_CROP_RECT_OES) {
        G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
        if (!tex) {
            g1vk_set_error(ctx, GL_INVALID_OPERATION);
            return;
        }
        for (uint32_t i = 0u; i < 4u; ++i) {
            tex->crop_rect[i] = (GLint)params[i];
        }
        return;
    }
    glTexParameterf(target, pname, params[0]);
}

G1VK_EXPORT void glTexParameteriv(GLenum target, GLenum pname, const GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target == GL_TEXTURE_2D && pname == GL_TEXTURE_CROP_RECT_OES) {
        G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
        if (!tex) {
            g1vk_set_error(ctx, GL_INVALID_OPERATION);
            return;
        }
        memcpy(tex->crop_rect, params, 4u * sizeof(GLint));
        return;
    }
    glTexParameteri(target, pname, params[0]);
}

G1VK_EXPORT void glGetTexParameteriv(GLenum target, GLenum pname, GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    switch (pname) {
        case GL_TEXTURE_MIN_FILTER: *params = (GLint)tex->min_filter; break;
        case GL_TEXTURE_MAG_FILTER: *params = (GLint)tex->mag_filter; break;
        case GL_TEXTURE_WRAP_S: *params = (GLint)tex->wrap_s; break;
        case GL_TEXTURE_WRAP_T: *params = (GLint)tex->wrap_t; break;
        case GL_GENERATE_MIPMAP: *params = tex->generate_mipmap ? GL_TRUE : GL_FALSE; break;
        case GL_TEXTURE_CROP_RECT_OES:
            memcpy(params, tex->crop_rect, 4u * sizeof(GLint));
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glGetTexParameterfv(GLenum target, GLenum pname, GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    switch (pname) {
        case GL_TEXTURE_MIN_FILTER: params[0] = (GLfloat)tex->min_filter; break;
        case GL_TEXTURE_MAG_FILTER: params[0] = (GLfloat)tex->mag_filter; break;
        case GL_TEXTURE_WRAP_S: params[0] = (GLfloat)tex->wrap_s; break;
        case GL_TEXTURE_WRAP_T: params[0] = (GLfloat)tex->wrap_t; break;
        case GL_GENERATE_MIPMAP: params[0] = tex->generate_mipmap ? (GLfloat)GL_TRUE : (GLfloat)GL_FALSE; break;
        case GL_TEXTURE_CROP_RECT_OES:
            for (uint32_t i = 0u; i < 4u; ++i) {
                params[i] = (GLfloat)tex->crop_rect[i];
            }
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid *pixels) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS || border != 0 || width < 0 || height < 0 ||
        width > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE || height > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLint effective_internalformat = canonical_internal_format(internalformat, format);
    if (!valid_internal_format(effective_internalformat) || !valid_format(format) || !valid_pixel_type_for_format(format, type)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    G1VK_TextureLevel *lvl = &tex->levels[level];
    uint64_t prof_begin = g1vk_profile_now_ns();
    if (!copy_image_from_unpack(ctx, lvl, format, type, width, height, pixels)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    {
        uint64_t prof_end = g1vk_profile_now_ns();
        g1vk_profile_note_texture_shadow_upload(ctx, lvl->bytes, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
    }
    lvl->internal_format = (GLenum)effective_internalformat;
    texture_level_mark_dirty_all(lvl);
    lvl->copy_cache_valid = false;
    texture_note_shadow_write(ctx, tex);
    g1vk_texture_mark_dirty(tex);
    if (level == 0 && tex->generate_mipmap && !g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
    g1vk_fbo_texture_changed(ctx, tex->name);
}

G1VK_EXPORT void glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid *pixels) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS || xoffset < 0 || yoffset < 0 || width < 0 || height < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!valid_format(format) || !valid_pixel_type_for_format(format, type)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    G1VK_TextureLevel *lvl = &tex->levels[level];
    if (!lvl->defined || !lvl->pixels) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (format != lvl->format || xoffset + width > lvl->width || yoffset + height > lvl->height) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!pixels || width == 0 || height == 0) {
        return;
    }
    size_t comps = components_for_format(format);
    size_t bytes_per_pixel = bytes_per_pixel_for_format_type(format, type);
    size_t dst_full_row = (size_t)lvl->width * comps;
    size_t src_row = aligned_row_bytes((size_t)width * bytes_per_pixel, ctx->unpack_alignment);
    const uint8_t *src = (const uint8_t *)pixels;
    uint64_t prof_begin = g1vk_profile_now_ns();
    for (GLsizei y = 0; y < height; ++y) {
        for (GLsizei x = 0; x < width; ++x) {
            uint8_t rgba[4];
            unpack_format_type_to_rgba(src + (size_t)y * src_row + (size_t)x * bytes_per_pixel, format, type, rgba);
            rgba_to_format_pixel(rgba, format,
                                 lvl->pixels + ((size_t)(yoffset + y) * dst_full_row) + (size_t)(xoffset + x) * comps);
        }
    }
    {
        uint64_t prof_end = g1vk_profile_now_ns();
        size_t touched = (size_t)width * (size_t)height * bytes_per_pixel;
        g1vk_profile_note_texture_shadow_upload(ctx, touched, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
    }
    texture_level_mark_dirty_rect(lvl, xoffset, yoffset, xoffset + width, yoffset + height);
    lvl->copy_cache_valid = false;
    texture_note_shadow_write(ctx, tex);
    g1vk_texture_mark_dirty(tex);
    if (level == 0 && tex->generate_mipmap && !g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
    g1vk_fbo_texture_changed(ctx, tex->name);
}


G1VK_EXPORT void glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid *data) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS || border != 0 || width < 0 || height < 0 ||
        width > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE || height > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE || imageSize < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (internalformat != GL_ETC1_RGB8_OES) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if ((size_t)imageSize != etc1_image_size(width, height)) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    uint8_t *decoded = NULL;
    if (!decode_etc1_image(width, height, data, imageSize, &decoded)) {
        g1vk_set_error(ctx, data ? GL_OUT_OF_MEMORY : GL_INVALID_VALUE);
        return;
    }
    G1VK_TextureLevel *lvl = &tex->levels[level];
    free(lvl->pixels);
    memset(lvl, 0, sizeof(*lvl));
    lvl->pixels = decoded;
    lvl->bytes = (size_t)width * (size_t)height * 3u;
    lvl->width = width;
    lvl->height = height;
    lvl->internal_format = GL_ETC1_RGB8_OES;
    lvl->format = GL_RGB;
    lvl->type = GL_UNSIGNED_BYTE;
    lvl->defined = true;
    texture_level_mark_dirty_all(lvl);
    lvl->copy_cache_valid = false;
    texture_note_shadow_write(ctx, tex);
    g1vk_texture_mark_dirty(tex);
    if (level == 0 && tex->generate_mipmap && !g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
    g1vk_fbo_texture_changed(ctx, tex->name);
}

G1VK_EXPORT void glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid *data) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS || xoffset < 0 || yoffset < 0 || width < 0 || height < 0 || imageSize < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (format != GL_ETC1_RGB8_OES) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if ((xoffset & 3) != 0 || (yoffset & 3) != 0 || (width & 3) != 0 || (height & 3) != 0) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    G1VK_TextureLevel *lvl = &tex->levels[level];
    if (!lvl->defined || !lvl->pixels || lvl->format != GL_RGB || lvl->type != GL_UNSIGNED_BYTE ||
        xoffset + width > lvl->width || yoffset + height > lvl->height) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if ((size_t)imageSize != etc1_image_size(width, height)) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    uint8_t *decoded = NULL;
    if (!decode_etc1_image(width, height, data, imageSize, &decoded)) {
        g1vk_set_error(ctx, data ? GL_OUT_OF_MEMORY : GL_INVALID_VALUE);
        return;
    }
    for (GLsizei row = 0; row < height; ++row) {
        uint8_t *dst = lvl->pixels + ((size_t)(yoffset + row) * (size_t)lvl->width + (size_t)xoffset) * 3u;
        const uint8_t *src = decoded + (size_t)row * (size_t)width * 3u;
        memcpy(dst, src, (size_t)width * 3u);
    }
    free(decoded);
    texture_level_mark_dirty_rect(lvl, xoffset, yoffset, xoffset + width, yoffset + height);
    lvl->copy_cache_valid = false;
    texture_note_shadow_write(ctx, tex);
    g1vk_texture_mark_dirty(tex);
    if (level == 0 && tex->generate_mipmap && !g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
    g1vk_fbo_texture_changed(ctx, tex->name);
}

static bool read_framebuffer_rgba(G1VK_Framebuffer *fb, GLint x, GLint y, uint8_t rgba[4]) {
    if (!fb || !fb->color_rgba8 || x < 0 || y < 0 || x >= (GLint)fb->width || y >= (GLint)fb->height) {
        rgba[0] = 0u;
        rgba[1] = 0u;
        rgba[2] = 0u;
        rgba[3] = 255u;
        return false;
    }
    const uint8_t *src = fb->color_rgba8 + ((size_t)y * (size_t)fb->width + (size_t)x) * 4u;
    rgba[0] = src[0];
    rgba[1] = src[1];
    rgba[2] = src[2];
    rgba[3] = src[3];
    return true;
}

static void default_format_pixel(GLenum format, uint8_t *dst) {
    switch (format) {
        case GL_ALPHA:
            dst[0] = 255u;
            break;
        case GL_LUMINANCE:
            dst[0] = 0u;
            break;
        case GL_LUMINANCE_ALPHA:
            dst[0] = 0u; dst[1] = 255u;
            break;
        case GL_RGB:
            dst[0] = 0u; dst[1] = 0u; dst[2] = 0u;
            break;
        case GL_RGBA:
        default:
            dst[0] = 0u; dst[1] = 0u; dst[2] = 0u; dst[3] = 255u;
            break;
    }
}

static void fill_default_format_span(GLenum format, uint8_t *dst, size_t count) {
    size_t comps = components_for_format(format);
    if (count == 0u || comps == 0u) { return; }
    if (format == GL_RGB) {
        memset(dst, 0, count * 3u);
        return;
    }
    if (format == GL_RGBA) {
        for (size_t i = 0u; i < count; ++i) {
            uint8_t *d = dst + i * 4u;
            d[0] = d[1] = d[2] = 0u; d[3] = 255u;
        }
        return;
    }
    for (size_t i = 0u; i < count; ++i) {
        default_format_pixel(format, dst + i * comps);
    }
}

static void copy_fb_rgba_row_to_format(GLenum format, const uint8_t *src, uint8_t *dst, size_t count) {
    if (count == 0u) { return; }
    if (format == GL_RGBA) {
        memcpy(dst, src, count * 4u);
        return;
    }
    if (format == GL_RGB) {
        for (size_t i = 0u; i < count; ++i) {
            const uint8_t *s = src + i * 4u;
            uint8_t *d = dst + i * 3u;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
        return;
    }
    size_t comps = components_for_format(format);
    for (size_t i = 0u; i < count; ++i) {
        uint8_t *d = dst + i * comps;
        const uint8_t *s = src + i * 4u;
        uint8_t rgba[4] = { s[0], s[1], s[2], s[3] };
        rgba_to_format_pixel(rgba, format, d);
    }
}

static void copy_framebuffer_region_to_texture_pixels(G1VK_Framebuffer *fb, GLint sx, GLint sy, GLsizei width, GLsizei height,
                                                       GLenum format, uint8_t *dst, GLsizei dst_width) {
    size_t comps = components_for_format(format);
    if (!dst || comps == 0u || width <= 0 || height <= 0) { return; }
    for (GLsizei row = 0; row < height; ++row) {
        GLint src_y = sy + row;
        uint8_t *dst_row = dst + (size_t)row * (size_t)dst_width * comps;
        if (!fb || !fb->color_rgba8 || src_y < 0 || src_y >= (GLint)fb->height) {
            fill_default_format_span(format, dst_row, (size_t)width);
            continue;
        }
        GLint src_x0 = sx;
        GLint src_x1 = sx + width;
        GLsizei left_default = 0;
        GLsizei right_default = 0;
        if (src_x0 < 0) { left_default = (GLsizei)(-src_x0); src_x0 = 0; }
        if (src_x1 > (GLint)fb->width) { right_default = (GLsizei)(src_x1 - (GLint)fb->width); src_x1 = (GLint)fb->width; }
        if (left_default > width) { left_default = width; }
        if (right_default > width - left_default) { right_default = width - left_default; }
        GLsizei copy_count = width - left_default - right_default;
        if (left_default > 0) {
            fill_default_format_span(format, dst_row, (size_t)left_default);
        }
        if (copy_count > 0) {
            const uint8_t *src = fb->color_rgba8 + ((size_t)src_y * (size_t)fb->width + (size_t)src_x0) * 4u;
            copy_fb_rgba_row_to_format(format, src, dst_row + (size_t)left_default * comps, (size_t)copy_count);
        }
        if (right_default > 0) {
            fill_default_format_span(format, dst_row + (size_t)(left_default + copy_count) * comps, (size_t)right_default);
        }
    }
}

static void mark_copytex_changed_rect(G1VK_TextureLevel *lvl, G1VK_Framebuffer *fb, GLint src_x, GLint src_y,
                                       GLsizei width, GLsizei height, bool same_copy_as_previous) {
    if (!lvl || !lvl->defined || width <= 0 || height <= 0) { return; }
    if (!same_copy_as_previous || !fb || !fb->color_rgba8) {
        texture_level_mark_dirty_all(lvl);
        return;
    }
    GLsizei tx0 = 0;
    GLsizei ty0 = 0;
    GLsizei tx1 = width;
    GLsizei ty1 = height;
    if (src_x < 0) { tx0 = (GLsizei)(-src_x); }
    if (src_y < 0) { ty0 = (GLsizei)(-src_y); }
    if (src_x + tx1 > (GLint)fb->width) { tx1 = (GLsizei)((GLint)fb->width - src_x); }
    if (src_y + ty1 > (GLint)fb->height) { ty1 = (GLsizei)((GLint)fb->height - src_y); }
    texture_level_mark_dirty_rect(lvl, tx0, ty0, tx1, ty1);
}

G1VK_EXPORT void glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat, GLint x, GLint y, GLsizei width, GLsizei height, GLint border) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS || border != 0 || width < 0 || height < 0 ||
        width > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE || height > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLenum effective_internalformat = (GLenum)canonical_internal_format((GLint)internalformat, internalformat);
    if (!valid_internal_format((GLint)effective_internalformat)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex || !ctx->read_framebuffer) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    size_t comps = components_for_format(effective_internalformat);
    size_t bytes = (size_t)width * (size_t)height * comps;
    G1VK_TextureLevel *lvl = &tex->levels[level];
    bool reusable_level = lvl->defined && lvl->pixels && lvl->width == width && lvl->height == height &&
                          lvl->format == effective_internalformat && lvl->type == GL_UNSIGNED_BYTE;
    bool same_copy_as_previous = reusable_level && lvl->copy_cache_valid && lvl->copy_x == x && lvl->copy_y == y &&
                                 lvl->copy_width == width && lvl->copy_height == height && lvl->copy_format == effective_internalformat;
    uint8_t *dst = reusable_level ? lvl->pixels : (bytes ? (uint8_t *)malloc(bytes) : NULL);
    if (bytes && !dst) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    uint64_t prof_begin = g1vk_profile_now_ns();
    copy_framebuffer_region_to_texture_pixels(ctx->read_framebuffer, x, y, width, height, effective_internalformat, dst, width);
    {
        uint64_t prof_end = g1vk_profile_now_ns();
        g1vk_profile_note_texture_shadow_upload(ctx, bytes, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
    }
    if (!reusable_level) {
        free(lvl->pixels);
        memset(lvl, 0, sizeof(*lvl));
        lvl->pixels = dst;
        lvl->bytes = bytes;
        lvl->width = width;
        lvl->height = height;
        lvl->internal_format = effective_internalformat;
        lvl->format = effective_internalformat;
        lvl->type = GL_UNSIGNED_BYTE;
        lvl->defined = true;
        texture_level_mark_dirty_all(lvl);
    } else {
        mark_copytex_changed_rect(lvl, ctx->read_framebuffer, x, y, width, height, same_copy_as_previous);
    }
    lvl->copy_cache_valid = true;
    lvl->copy_x = x;
    lvl->copy_y = y;
    lvl->copy_width = width;
    lvl->copy_height = height;
    lvl->copy_format = effective_internalformat;
    texture_note_shadow_write(ctx, tex);
    g1vk_texture_mark_dirty(tex);
    if (level == 0 && tex->generate_mipmap && !g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
    g1vk_fbo_texture_changed(ctx, tex->name);
}

G1VK_EXPORT void glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS || xoffset < 0 || yoffset < 0 || width < 0 || height < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex || !ctx->read_framebuffer) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    G1VK_TextureLevel *lvl = &tex->levels[level];
    if (!lvl->defined || !lvl->pixels || lvl->type != GL_UNSIGNED_BYTE ||
        xoffset + width > lvl->width || yoffset + height > lvl->height) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    size_t comps = components_for_format(lvl->format);
    if (comps == 0u) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    uint8_t *dst = lvl->pixels + ((size_t)yoffset * (size_t)lvl->width + (size_t)xoffset) * comps;
    uint64_t prof_begin = g1vk_profile_now_ns();
    copy_framebuffer_region_to_texture_pixels(ctx->read_framebuffer, x, y, width, height, lvl->format, dst, lvl->width);
    {
        uint64_t prof_end = g1vk_profile_now_ns();
        g1vk_profile_note_texture_shadow_upload(ctx, (size_t)width * (size_t)height * comps, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
    }
    texture_level_mark_dirty_rect(lvl, xoffset, yoffset, xoffset + width, yoffset + height);
    lvl->copy_cache_valid = false;
    texture_note_shadow_write(ctx, tex);
    g1vk_texture_mark_dirty(tex);
    if (level == 0 && tex->generate_mipmap && !g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
    g1vk_fbo_texture_changed(ctx, tex->name);
}

G1VK_EXPORT void glGenerateMipmapOES(GLenum target) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Texture *tex = g1vk_bound_texture_2d(ctx);
    if (!tex || !tex->levels[0].defined) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!g1vk_texture_generate_mipmap(tex)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
    }
}

static bool valid_env_mode(GLint mode) {
    return mode == GL_MODULATE || mode == GL_DECAL || mode == GL_BLEND || mode == GL_REPLACE || mode == GL_ADD || mode == GL_COMBINE;
}

static bool valid_combine_mode(GLint mode, bool rgb) {
    switch ((GLenum)mode) {
        case GL_REPLACE:
        case GL_MODULATE:
        case GL_ADD:
        case GL_ADD_SIGNED:
        case GL_INTERPOLATE:
        case GL_SUBTRACT:
            return true;
        case GL_DOT3_RGB:
        case GL_DOT3_RGBA:
            return rgb;
        default:
            return false;
    }
}

static bool valid_combine_source(GLint source) {
    return source == GL_TEXTURE || source == GL_CONSTANT || source == GL_PRIMARY_COLOR || source == GL_PREVIOUS;
}

static bool valid_rgb_operand(GLint operand) {
    return operand == GL_SRC_COLOR || operand == GL_ONE_MINUS_SRC_COLOR ||
           operand == GL_SRC_ALPHA || operand == GL_ONE_MINUS_SRC_ALPHA;
}

static bool valid_alpha_operand(GLint operand) {
    return operand == GL_SRC_ALPHA || operand == GL_ONE_MINUS_SRC_ALPHA;
}

static bool valid_scale_value(GLfloat scale) {
    return scale == 1.0f || scale == 2.0f || scale == 4.0f;
}

static int combine_index_for_pname(GLenum pname, bool *rgb, bool *alpha, bool *operand) {
    if (rgb) { *rgb = false; }
    if (alpha) { *alpha = false; }
    if (operand) { *operand = false; }
    switch (pname) {
        case GL_SOURCE0_RGB: if (rgb) { *rgb = true; } return 0;
        case GL_SOURCE1_RGB: if (rgb) { *rgb = true; } return 1;
        case GL_SOURCE2_RGB: if (rgb) { *rgb = true; } return 2;
        case GL_SOURCE0_ALPHA: if (alpha) { *alpha = true; } return 0;
        case GL_SOURCE1_ALPHA: if (alpha) { *alpha = true; } return 1;
        case GL_SOURCE2_ALPHA: if (alpha) { *alpha = true; } return 2;
        case GL_OPERAND0_RGB: if (rgb) { *rgb = true; } if (operand) { *operand = true; } return 0;
        case GL_OPERAND1_RGB: if (rgb) { *rgb = true; } if (operand) { *operand = true; } return 1;
        case GL_OPERAND2_RGB: if (rgb) { *rgb = true; } if (operand) { *operand = true; } return 2;
        case GL_OPERAND0_ALPHA: if (alpha) { *alpha = true; } if (operand) { *operand = true; } return 0;
        case GL_OPERAND1_ALPHA: if (alpha) { *alpha = true; } if (operand) { *operand = true; } return 1;
        case GL_OPERAND2_ALPHA: if (alpha) { *alpha = true; } if (operand) { *operand = true; } return 2;
        default: return -1;
    }
}

static GLfloat fixed_to_float(GLfixed v) {
    return (GLfloat)v / 65536.0f;
}

G1VK_EXPORT void glTexEnvi(GLenum target, GLenum pname, GLint param) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target == GL_POINT_SPRITE_OES) {
        if (pname != GL_COORD_REPLACE_OES || (param != GL_FALSE && param != GL_TRUE)) {
            g1vk_set_error(ctx, pname == GL_COORD_REPLACE_OES ? GL_INVALID_VALUE : GL_INVALID_ENUM);
            return;
        }
        ctx->texture_units[ctx->active_texture].coord_replace = param == GL_TRUE;
        return;
    }
    if (target != GL_TEXTURE_ENV) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_TextureUnit *unit = &ctx->texture_units[ctx->active_texture];
    bool rgb = false;
    bool alpha = false;
    bool operand = false;
    int index = combine_index_for_pname(pname, &rgb, &alpha, &operand);
    switch (pname) {
        case GL_TEXTURE_ENV_MODE:
            if (!valid_env_mode(param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            unit->env_mode = (GLenum)param;
            return;
        case GL_COMBINE_RGB:
            if (!valid_combine_mode(param, true)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            unit->combine_rgb = (GLenum)param;
            return;
        case GL_COMBINE_ALPHA:
            if (!valid_combine_mode(param, false)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            unit->combine_alpha = (GLenum)param;
            return;
        case GL_RGB_SCALE:
            if (!valid_scale_value((GLfloat)param)) {
                g1vk_set_error(ctx, GL_INVALID_VALUE);
                return;
            }
            unit->rgb_scale = (GLfloat)param;
            return;
        case GL_ALPHA_SCALE:
            if (!valid_scale_value((GLfloat)param)) {
                g1vk_set_error(ctx, GL_INVALID_VALUE);
                return;
            }
            unit->alpha_scale = (GLfloat)param;
            return;
        case GL_TEXTURE_ENV_COLOR:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            return;
        default:
            break;
    }
    if (index >= 0) {
        if (!operand) {
            if (!valid_combine_source(param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            if (rgb) { unit->source_rgb[index] = (GLenum)param; }
            if (alpha) { unit->source_alpha[index] = (GLenum)param; }
            return;
        }
        if (rgb) {
            if (!valid_rgb_operand(param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            unit->operand_rgb[index] = (GLenum)param;
            return;
        }
        if (alpha) {
            if (!valid_alpha_operand(param)) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            unit->operand_alpha[index] = (GLenum)param;
            return;
        }
    }
    g1vk_set_error(ctx, GL_INVALID_ENUM);
}

G1VK_EXPORT void glTexEnvf(GLenum target, GLenum pname, GLfloat param) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (pname == GL_RGB_SCALE || pname == GL_ALPHA_SCALE) {
        if (target != GL_TEXTURE_ENV) {
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            return;
        }
        if (!valid_scale_value(param)) {
            g1vk_set_error(ctx, GL_INVALID_VALUE);
            return;
        }
        G1VK_TextureUnit *unit = &ctx->texture_units[ctx->active_texture];
        if (pname == GL_RGB_SCALE) { unit->rgb_scale = param; }
        else { unit->alpha_scale = param; }
        return;
    }
    glTexEnvi(target, pname, (GLint)param);
}

G1VK_EXPORT void glTexEnvfv(GLenum target, GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target == GL_POINT_SPRITE_OES) {
        glTexEnvi(target, pname, (GLint)params[0]);
        return;
    }
    if (target != GL_TEXTURE_ENV) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    switch (pname) {
        case GL_TEXTURE_ENV_COLOR:
            for (uint32_t i = 0u; i < 4u; ++i) {
                GLfloat v = params[i];
                if (v < 0.0f) { v = 0.0f; }
                if (v > 1.0f) { v = 1.0f; }
                ctx->texture_units[ctx->active_texture].env_color[i] = v;
            }
            return;
        case GL_RGB_SCALE:
        case GL_ALPHA_SCALE:
            glTexEnvf(target, pname, params[0]);
            return;
        default:
            glTexEnvi(target, pname, (GLint)params[0]);
            return;
    }
}

G1VK_EXPORT void glTexEnvxv(GLenum target, GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    if (pname == GL_TEXTURE_ENV_COLOR) {
        for (uint32_t i = 0u; i < 4u; ++i) {
            f[i] = fixed_to_float(params[i]);
        }
        glTexEnvfv(target, pname, f);
        return;
    }
    if (pname == GL_RGB_SCALE || pname == GL_ALPHA_SCALE) {
        glTexEnvf(target, pname, fixed_to_float(params[0]));
        return;
    }
    glTexEnvi(target, pname, (GLint)params[0]);
}

G1VK_EXPORT void glTexEnviv(GLenum target, GLenum pname, const GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (pname == GL_TEXTURE_ENV_COLOR) {
        GLfloat f[4];
        for (uint32_t i = 0u; i < 4u; ++i) {
            f[i] = (GLfloat)params[i];
        }
        glTexEnvfv(target, pname, f);
        return;
    }
    glTexEnvi(target, pname, params[0]);
}

G1VK_EXPORT void glGetTexEnvfv(GLenum target, GLenum pname, GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target == GL_POINT_SPRITE_OES) {
        if (pname != GL_COORD_REPLACE_OES) {
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            return;
        }
        params[0] = ctx->texture_units[ctx->active_texture].coord_replace ? (GLfloat)GL_TRUE : (GLfloat)GL_FALSE;
        return;
    }
    if (target != GL_TEXTURE_ENV) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_TextureUnit *unit = &ctx->texture_units[ctx->active_texture];
    bool rgb = false;
    bool alpha = false;
    bool operand = false;
    int index = combine_index_for_pname(pname, &rgb, &alpha, &operand);
    switch (pname) {
        case GL_TEXTURE_ENV_MODE:
            params[0] = (GLfloat)unit->env_mode;
            return;
        case GL_TEXTURE_ENV_COLOR:
            memcpy(params, unit->env_color, 4u * sizeof(GLfloat));
            return;
        case GL_COMBINE_RGB:
            params[0] = (GLfloat)unit->combine_rgb;
            return;
        case GL_COMBINE_ALPHA:
            params[0] = (GLfloat)unit->combine_alpha;
            return;
        case GL_RGB_SCALE:
            params[0] = unit->rgb_scale;
            return;
        case GL_ALPHA_SCALE:
            params[0] = unit->alpha_scale;
            return;
        default:
            break;
    }
    if (index >= 0) {
        if (!operand) {
            if (rgb) { params[0] = (GLfloat)unit->source_rgb[index]; return; }
            if (alpha) { params[0] = (GLfloat)unit->source_alpha[index]; return; }
        } else {
            if (rgb) { params[0] = (GLfloat)unit->operand_rgb[index]; return; }
            if (alpha) { params[0] = (GLfloat)unit->operand_alpha[index]; return; }
        }
    }
    g1vk_set_error(ctx, GL_INVALID_ENUM);
}

G1VK_EXPORT void glGetTexEnviv(GLenum target, GLenum pname, GLint *params) {
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target == GL_POINT_SPRITE_OES) {
        if (pname != GL_COORD_REPLACE_OES) {
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            return;
        }
        params[0] = ctx->texture_units[ctx->active_texture].coord_replace ? GL_TRUE : GL_FALSE;
        return;
    }
    if (target != GL_TEXTURE_ENV) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (pname == GL_TEXTURE_ENV_COLOR) {
        glGetTexEnvfv(target, pname, f);
        for (uint32_t i = 0u; i < 4u; ++i) {
            params[i] = (GLint)f[i];
        }
        return;
    }
    glGetTexEnvfv(target, pname, f);
    if (g1vk_peek_context() == ctx) {
        params[0] = (GLint)f[0];
    }
}

G1VK_EXPORT void glGetTexEnvxv(GLenum target, GLenum pname, GLfixed *params) {
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target == GL_POINT_SPRITE_OES) {
        if (pname != GL_COORD_REPLACE_OES) {
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            return;
        }
        params[0] = ctx->texture_units[ctx->active_texture].coord_replace ? 65536 : 0;
        return;
    }
    if (target != GL_TEXTURE_ENV) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (pname != GL_TEXTURE_ENV_COLOR) {
        glGetTexEnvfv(target, pname, f);
        params[0] = (GLfixed)f[0];
        return;
    }
    glGetTexEnvfv(target, pname, f);
    for (uint32_t i = 0u; i < 4u; ++i) {
        params[i] = (GLfixed)(f[i] * 65536.0f);
    }
}
